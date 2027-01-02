#include "core/rpc_server.h"

#include "core/editor.h"
#include "lua/api/api.h"
#include "ui/ui.h"
#include "ui/xterm_palette.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <uv.h>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/resource.h>
#include <unistd.h>
#else
#include <io.h>
#endif

namespace
{
  using jot_msgpack::DecodeStatus;
  using jot_msgpack::Value;

  struct WriteReq
  {
    uv_write_t req{};
    std::vector<uint8_t> data;
    uv_buf_t buf{};
  };

  void on_write_done(uv_write_t *req, int /*status*/)
  {
    auto *wr = reinterpret_cast<WriteReq *>(req->data);
    delete wr;
  }

  void on_close_free_handle(uv_handle_t *h)
  {
    delete h;
  }

  void alloc_read_buf(uv_handle_t * /*h*/, size_t suggested, uv_buf_t *buf)
  {
    const size_t n = suggested > 0 ? suggested : 4096;
    buf->base = new char[n];
    buf->len = static_cast<decltype(buf->len)>(n);
  }

  // Resolve a cell color index/24-bit rgb to an int64 RGB (0xRRGGBB) or -1 (transparent/default).
  int64_t cell_color_rgb(int idx, std::uint32_t rgb)
  {
    if (rgb != kNoRgb)
    {
      return static_cast<int64_t>(rgb & 0xFFFFFFu);
    }
    if (idx < 0)
    {
      return -1;
    }
    unsigned char r = 0, g = 0, b = 0;
    jot_ui::palette_rgb(idx, r, g, b);
    return (static_cast<int64_t>(r) << 16) | (static_cast<int64_t>(g) << 8)
           | static_cast<int64_t>(b);
  }

  uint8_t cell_attrs(const UICell &c)
  {
    uint8_t a = 0;
    if (c.bold)
      a |= 1u;
    if (c.italic)
      a |= 2u;
    if (c.underline != 0)
      a |= 4u;
    if (c.dim)
      a |= 8u;
    if (c.reverse)
      a |= 16u;
    return a;
  }

  const char *cursor_shape_name(UICursorShape shape)
  {
    switch (shape)
    {
    case UICursorShape::Bar:
      return "bar";
    case UICursorShape::Underline:
      return "underline";
    case UICursorShape::Block:
    default:
      return "block";
    }
  }

  struct RpcCellSnapshot
  {
    std::string ch;
    int64_t fg = -1;
    int64_t bg = -1;
    uint8_t attrs = 0;
    bool operator==(const RpcCellSnapshot &o) const
    {
      return fg == o.fg && bg == o.bg && attrs == o.attrs && ch == o.ch;
    }
  };

  bool parse_tcp_endpoint(const std::string &addr, std::string &host, int &port)
  {
    if (addr.empty() || addr[0] == '/' || addr[0] == '.' || addr.rfind("\\\\.\\", 0) == 0)
    {
      return false;
    }
    const size_t colon = addr.rfind(':');
    if (colon == std::string::npos || colon + 1 >= addr.size())
    {
      return false;
    }
    const std::string port_str = addr.substr(colon + 1);
    for (char ch : port_str)
    {
      if (!std::isdigit(static_cast<unsigned char>(ch)))
      {
        return false;
      }
    }
    const long p = std::strtol(port_str.c_str(), nullptr, 10);
    if (p < 0 || p > 65535)
    {
      return false;
    }
    host = addr.substr(0, colon);
    if (host.empty())
    {
      host = "127.0.0.1";
    }
    if (host.size() >= 2 && host.front() == '[' && host.back() == ']')
    {
      host = host.substr(1, host.size() - 2);
    }
    port = static_cast<int>(p);
    return true;
  }

  // Parses Neovim-style key notation (<Esc>, <CR>, <C-c>, <M-x>, plain UTF-8) into Events.
  std::vector<Event> parse_input_keys(const std::string &keys)
  {
    std::vector<Event> out;
    size_t i = 0;
    while (i < keys.size())
    {
      Event ev{};
      ev.type = EVENT_KEY;
      ev.key = {0, false, false, false};

      if (keys[i] == '<')
      {
        const size_t close = keys.find('>', i + 1);
        if (close != std::string::npos && close > i + 1 && close - i <= 24)
        {
          std::string tok = keys.substr(i + 1, close - i - 1);
          bool ctrl = false;
          bool alt = false;
          bool shift = false;
          while (tok.size() >= 2 && tok[1] == '-')
          {
            const char m = static_cast<char>(std::toupper(static_cast<unsigned char>(tok[0])));
            if (m == 'C')
              ctrl = true;
            else if (m == 'M' || m == 'A')
              alt = true;
            else if (m == 'S')
              shift = true;
            else
              break;
            tok.erase(0, 2);
          }
          std::string lower = tok;
          for (char &c : lower)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

          int code = -1;
          if (lower == "esc")
            code = 27;
          else if (lower == "cr" || lower == "enter" || lower == "return")
            code = '\r';
          else if (lower == "bs" || lower == "backspace")
            code = 127;
          else if (lower == "tab")
            code = '\t';
          else if (lower == "space")
            code = ' ';
          else if (lower == "lt")
            code = '<';
          else if (lower == "up")
            code = 1008;
          else if (lower == "down")
            code = 1009;
          else if (lower == "left")
            code = 1010;
          else if (lower == "right")
            code = 1011;
          else if (lower == "home")
            code = 1012;
          else if (lower == "end")
            code = 1013;
          else if (lower == "pageup" || lower == "pgup")
            code = 1014;
          else if (lower == "pagedown" || lower == "pgdn")
            code = 1015;
          else if (lower == "del" || lower == "delete")
            code = 1016;
          else if (tok.size() == 1)
          {
            unsigned char c = static_cast<unsigned char>(tok[0]);
            if (ctrl && c >= 'a' && c <= 'z')
              code = c - 'a' + 1;
            else if (ctrl && c >= 'A' && c <= 'Z')
              code = c - 'A' + 1;
            else
              code = c;
          }
          if (code >= 0)
          {
            ev.key = {code, ctrl, shift, alt};
            out.push_back(ev);
            i = close + 1;
            continue;
          }
        }
      }

      // Decode one UTF-8 codepoint.
      const unsigned char b0 = static_cast<unsigned char>(keys[i]);
      int cp = b0;
      size_t step = 1;
      if ((b0 & 0x80u) == 0)
      {
        cp = b0;
        step = 1;
      }
      else if ((b0 & 0xE0u) == 0xC0u && i + 1 < keys.size())
      {
        cp = ((b0 & 0x1Fu) << 6) | (static_cast<unsigned char>(keys[i + 1]) & 0x3Fu);
        step = 2;
      }
      else if ((b0 & 0xF0u) == 0xE0u && i + 2 < keys.size())
      {
        cp = ((b0 & 0x0Fu) << 12) | ((static_cast<unsigned char>(keys[i + 1]) & 0x3Fu) << 6)
             | (static_cast<unsigned char>(keys[i + 2]) & 0x3Fu);
        step = 3;
      }
      else if ((b0 & 0xF8u) == 0xF0u && i + 3 < keys.size())
      {
        cp = ((b0 & 0x07u) << 18) | ((static_cast<unsigned char>(keys[i + 1]) & 0x3Fu) << 12)
             | ((static_cast<unsigned char>(keys[i + 2]) & 0x3Fu) << 6)
             | (static_cast<unsigned char>(keys[i + 3]) & 0x3Fu);
        step = 4;
      }
      const bool is_ctrl = (cp >= 1 && cp <= 26 && cp != '\t' && cp != '\n' && cp != '\r');
      ev.key = {cp, is_ctrl, false, false};
      out.push_back(ev);
      i += step;
    }
    return out;
  }
} // namespace

struct RpcServer::Client
{
  RpcServer *owner = nullptr;
  uv_stream_t *read_stream = nullptr;
  uv_stream_t *write_stream = nullptr;
  bool is_stdio = false;
  bool closed = false;
  std::vector<uint8_t> rx_buf;

  // UI frontend attachment state (jot_ui_attach).
  bool ui_attached = false;
  int last_w = 0;
  int last_h = 0;
  int64_t last_def_fg = -2;
  int64_t last_def_bg = -2;
  int last_cx = -1;
  int last_cy = -1;
  bool last_cvis = false;
  UICursorShape last_cshape = UICursorShape::Block;
  std::vector<std::vector<RpcCellSnapshot>> last_rows;
};

struct RpcServer::Impl
{
  uv_stream_t *listener = nullptr;
  bool listener_is_tcp = false;
  std::vector<std::unique_ptr<Client>> clients;
};

RpcServer::RpcServer(Editor &editor) : editor_(editor), impl_(std::make_unique<Impl>())
{
}

RpcServer::~RpcServer()
{
  shutdown();
}

size_t RpcServer::client_count() const
{
  return impl_ ? impl_->clients.size() : 0;
}

bool RpcServer::has_ui_clients() const
{
  if (!impl_)
    return false;
  for (const auto &c : impl_->clients)
  {
    if (c && !c->closed && c->ui_attached)
      return true;
  }
  return false;
}

bool RpcServer::start_stdio()
{
  uv_loop_t *loop = editor_.event_loop_.raw_loop();
  if (!loop)
    return false;

  int in_fd = 0;
  int out_fd = 1;
#ifndef _WIN32
  // Duplicate stdin/stdout and park fd 1 on /dev/null so no stray library
  // stdout writes can ever corrupt the binary MessagePack-RPC stream.
  in_fd = ::dup(STDIN_FILENO);
  out_fd = ::dup(STDOUT_FILENO);
  if (in_fd < 0 || out_fd < 0)
  {
    if (in_fd >= 0)
      ::close(in_fd);
    if (out_fd >= 0)
      ::close(out_fd);
    return false;
  }
  const int devnull = ::open("/dev/null", O_WRONLY);
  if (devnull >= 0)
  {
    ::dup2(devnull, STDOUT_FILENO);
    ::close(devnull);
  }
#endif

  auto *in_pipe = new uv_pipe_t{};
  auto *out_pipe = new uv_pipe_t{};
  if (uv_pipe_init(loop, in_pipe, 0) != 0 || uv_pipe_init(loop, out_pipe, 0) != 0)
  {
    delete in_pipe;
    delete out_pipe;
    return false;
  }
  if (uv_pipe_open(in_pipe, in_fd) != 0 || uv_pipe_open(out_pipe, out_fd) != 0)
  {
    uv_close(reinterpret_cast<uv_handle_t *>(in_pipe), on_close_free_handle);
    uv_close(reinterpret_cast<uv_handle_t *>(out_pipe), on_close_free_handle);
    return false;
  }

  auto client = std::make_unique<Client>();
  client->owner = this;
  client->read_stream = reinterpret_cast<uv_stream_t *>(in_pipe);
  client->write_stream = reinterpret_cast<uv_stream_t *>(out_pipe);
  client->is_stdio = true;
  in_pipe->data = client.get();
  out_pipe->data = client.get();

  Client *raw = client.get();
  impl_->clients.push_back(std::move(client));

  const int rc = uv_read_start(
      raw->read_stream,
      alloc_read_buf,
      [](uv_stream_t *stream, ssize_t nread, const uv_buf_t *buf)
      {
        auto *cl = static_cast<Client *>(stream->data);
        if (nread > 0 && cl && cl->owner && !cl->closed)
        {
          cl->owner->on_client_bytes(
              cl, reinterpret_cast<const uint8_t *>(buf->base), static_cast<size_t>(nread));
        }
        delete[] buf->base;
        if (nread < 0 && cl && cl->owner && !cl->closed)
        {
          cl->owner->close_client(cl);
        }
      });
  if (rc != 0)
  {
    close_client(raw);
    return false;
  }

  if (address_.empty())
  {
    address_ = "stdio";
  }
  active_ = true;
  return true;
}

bool RpcServer::start_listen(const std::string &address)
{
  if (address.empty())
    return false;
  uv_loop_t *loop = editor_.event_loop_.raw_loop();
  if (!loop)
    return false;

  std::string host;
  int port = 0;
  if (parse_tcp_endpoint(address, host, port))
  {
    auto *tcp = new uv_tcp_t{};
    if (uv_tcp_init(loop, tcp) != 0)
    {
      delete tcp;
      return false;
    }
    struct sockaddr_in addr4{};
    if (uv_ip4_addr(host.c_str(), port, &addr4) != 0)
    {
      uv_close(reinterpret_cast<uv_handle_t *>(tcp), on_close_free_handle);
      return false;
    }
    if (uv_tcp_bind(tcp, reinterpret_cast<const struct sockaddr *>(&addr4), 0) != 0)
    {
      uv_close(reinterpret_cast<uv_handle_t *>(tcp), on_close_free_handle);
      return false;
    }
    tcp->data = this;
    const int lrc = uv_listen(
        reinterpret_cast<uv_stream_t *>(tcp),
        16,
        [](uv_stream_t *server, int status)
        {
          if (status < 0)
            return;
          auto *self = static_cast<RpcServer *>(server->data);
          if (!self || self->shutting_down_)
            return;
          auto *client_tcp = new uv_tcp_t{};
          uv_tcp_init(server->loop, client_tcp);
          if (uv_accept(server, reinterpret_cast<uv_stream_t *>(client_tcp)) == 0)
          {
            uv_tcp_nodelay(client_tcp, 1);
            self->accept_stream_client(client_tcp, false);
          }
          else
          {
            uv_close(reinterpret_cast<uv_handle_t *>(client_tcp), on_close_free_handle);
          }
        });
    if (lrc != 0)
    {
      uv_close(reinterpret_cast<uv_handle_t *>(tcp), on_close_free_handle);
      return false;
    }
    // Resolve actual bound port (supports port 0 for ephemeral test sockets).
    struct sockaddr_storage bound{};
    int namelen = sizeof(bound);
    if (uv_tcp_getsockname(tcp, reinterpret_cast<struct sockaddr *>(&bound), &namelen) == 0
        && bound.ss_family == AF_INET)
    {
      char ip[64]{};
      const auto *s4 = reinterpret_cast<const struct sockaddr_in *>(&bound);
      uv_ip4_name(s4, ip, sizeof(ip));
      address_ = std::string(ip) + ":" + std::to_string(ntohs(s4->sin_port));
    }
    else
    {
      address_ = address;
    }
    impl_->listener = reinterpret_cast<uv_stream_t *>(tcp);
    impl_->listener_is_tcp = true;
    active_ = true;
    return true;
  }

  // Unix domain socket (POSIX) or Windows named pipe.
#ifndef _WIN32
  {
    std::error_code ec;
    const std::filesystem::path sock_path(address);
    if (sock_path.has_parent_path())
    {
      std::filesystem::create_directories(sock_path.parent_path(), ec);
    }
    std::filesystem::remove(sock_path, ec);
  }
#endif
  auto *pipe = new uv_pipe_t{};
  if (uv_pipe_init(loop, pipe, 0) != 0)
  {
    delete pipe;
    return false;
  }
  if (uv_pipe_bind(pipe, address.c_str()) != 0)
  {
    uv_close(reinterpret_cast<uv_handle_t *>(pipe), on_close_free_handle);
    return false;
  }
  pipe->data = this;
  const int lrc = uv_listen(
      reinterpret_cast<uv_stream_t *>(pipe),
      16,
      [](uv_stream_t *server, int status)
      {
        if (status < 0)
          return;
        auto *self = static_cast<RpcServer *>(server->data);
        if (!self || self->shutting_down_)
          return;
        auto *client_pipe = new uv_pipe_t{};
        uv_pipe_init(server->loop, client_pipe, 0);
        if (uv_accept(server, reinterpret_cast<uv_stream_t *>(client_pipe)) == 0)
        {
          self->accept_stream_client(client_pipe, false);
        }
        else
        {
          uv_close(reinterpret_cast<uv_handle_t *>(client_pipe), on_close_free_handle);
        }
      });
  if (lrc != 0)
  {
    uv_close(reinterpret_cast<uv_handle_t *>(pipe), on_close_free_handle);
    return false;
  }
  impl_->listener = reinterpret_cast<uv_stream_t *>(pipe);
  impl_->listener_is_tcp = false;
  address_ = address;
  unix_socket_path_ = address;
  active_ = true;
  return true;
}

void RpcServer::accept_stream_client(void *stream_ptr, bool is_stdio)
{
  auto *stream = static_cast<uv_stream_t *>(stream_ptr);
  auto client = std::make_unique<Client>();
  client->owner = this;
  client->read_stream = stream;
  client->write_stream = stream;
  client->is_stdio = is_stdio;
  stream->data = client.get();

  Client *raw = client.get();
  impl_->clients.push_back(std::move(client));

  const int rc = uv_read_start(
      stream,
      alloc_read_buf,
      [](uv_stream_t *s, ssize_t nread, const uv_buf_t *buf)
      {
        auto *cl = static_cast<Client *>(s->data);
        if (nread > 0 && cl && cl->owner && !cl->closed)
        {
          cl->owner->on_client_bytes(
              cl, reinterpret_cast<const uint8_t *>(buf->base), static_cast<size_t>(nread));
        }
        delete[] buf->base;
        if (nread < 0 && cl && cl->owner && !cl->closed)
        {
          cl->owner->close_client(cl);
        }
      });
  if (rc != 0)
  {
    close_client(raw);
  }
}

void RpcServer::close_client(Client *client)
{
  if (!client || client->closed)
    return;
  client->closed = true;
  client->ui_attached = false;
  const bool was_stdio = client->is_stdio;

  if (client->read_stream)
  {
    uv_read_stop(client->read_stream);
    client->read_stream->data = nullptr;
    if (!uv_is_closing(reinterpret_cast<uv_handle_t *>(client->read_stream)))
    {
      uv_close(reinterpret_cast<uv_handle_t *>(client->read_stream), on_close_free_handle);
    }
  }
  if (client->write_stream && client->write_stream != client->read_stream)
  {
    client->write_stream->data = nullptr;
    if (!uv_is_closing(reinterpret_cast<uv_handle_t *>(client->write_stream)))
    {
      uv_close(reinterpret_cast<uv_handle_t *>(client->write_stream), on_close_free_handle);
    }
  }
  client->read_stream = nullptr;
  client->write_stream = nullptr;

  if (impl_)
  {
    impl_->clients.erase(
        std::remove_if(impl_->clients.begin(),
                       impl_->clients.end(),
                       [client](const std::unique_ptr<Client> &c) { return c.get() == client; }),
        impl_->clients.end());
  }

  // Embedded stdio client disconnected: exit the editor cleanly like `nvim --embed`.
  if (was_stdio && !shutting_down_)
  {
    editor_.running = false;
    editor_.event_loop_.stop();
  }
}

void RpcServer::shutdown()
{
  if (shutting_down_)
    return;
  shutting_down_ = true;
  active_ = false;

  if (impl_)
  {
    while (!impl_->clients.empty())
    {
      close_client(impl_->clients.back().get());
    }
    if (impl_->listener)
    {
      impl_->listener->data = nullptr;
      if (!uv_is_closing(reinterpret_cast<uv_handle_t *>(impl_->listener)))
      {
        uv_close(reinterpret_cast<uv_handle_t *>(impl_->listener), on_close_free_handle);
      }
      impl_->listener = nullptr;
    }
  }

#ifndef _WIN32
  if (!unix_socket_path_.empty())
  {
    std::error_code ec;
    std::filesystem::remove(unix_socket_path_, ec);
    unix_socket_path_.clear();
  }
#endif
}

void RpcServer::send_value(Client *client, const Value &value)
{
  if (!client || client->closed || !client->write_stream)
    return;
  auto *wr = new WriteReq{};
  jot_msgpack::encode(value, wr->data);
  if (wr->data.empty())
  {
    delete wr;
    return;
  }
  wr->buf = uv_buf_init(reinterpret_cast<char *>(wr->data.data()),
                        static_cast<unsigned int>(wr->data.size()));
  wr->req.data = wr;
  if (uv_write(&wr->req, client->write_stream, &wr->buf, 1, on_write_done) != 0)
  {
    delete wr;
  }
}

void RpcServer::broadcast_notification(const std::string &method,
                                       const std::vector<Value> &params)
{
  if (!impl_ || impl_->clients.empty())
    return;
  Value msg = Value::array({Value::uinteger(2), Value::str(method), Value::array(params)});
  for (const auto &c : impl_->clients)
  {
    if (c && !c->closed)
    {
      send_value(c.get(), msg);
    }
  }
}

void RpcServer::on_client_bytes(Client *client, const uint8_t *data, size_t len)
{
  if (!client || client->closed)
    return;
  client->rx_buf.insert(client->rx_buf.end(), data, data + len);

  while (!client->closed && !client->rx_buf.empty())
  {
    size_t consumed = 0;
    Value frame;
    const DecodeStatus st =
        jot_msgpack::decode_one(client->rx_buf.data(), client->rx_buf.size(), consumed, frame);
    if (st == DecodeStatus::Incomplete)
    {
      break;
    }
    if (st == DecodeStatus::Error)
    {
      close_client(client);
      return;
    }
    client->rx_buf.erase(client->rx_buf.begin(), client->rx_buf.begin() + (ptrdiff_t)consumed);
    handle_frame(client, frame);
  }
}

void RpcServer::handle_frame(Client *client, const Value &frame)
{
  if (!frame.is_array() || frame.arr.size() < 3)
  {
    return;
  }
  const int64_t msg_type = frame.arr[0].as_int(-1);

  if (msg_type == 0)
  {
    // Request: [0, msgid, method, params]
    if (frame.arr.size() < 4)
      return;
    const Value &msgid = frame.arr[1];
    const std::string method = frame.arr[2].as_str();
    const std::vector<Value> params =
        frame.arr[3].is_array() ? frame.arr[3].arr : std::vector<Value>{};

    std::string err;
    Value result = dispatch_method(client, method, params, err);

    Value resp = Value::array({
        Value::uinteger(1),
        msgid,
        err.empty() ? Value::nil() : Value::str(err),
        err.empty() ? std::move(result) : Value::nil(),
    });
    send_value(client, resp);
  }
  else if (msg_type == 2)
  {
    // Notification: [2, method, params]
    const std::string method = frame.arr[1].as_str();
    const std::vector<Value> params =
        frame.arr[2].is_array() ? frame.arr[2].arr : std::vector<Value>{};
    std::string ignored_err;
    (void)dispatch_method(client, method, params, ignored_err);
  }
}

Value RpcServer::dispatch_method(Client *client,
                                 const std::string &method,
                                 const std::vector<Value> &params,
                                 std::string &error_out)
{
  auto resolve_buf = [&](int64_t buf_id) -> int
  {
    if (buf_id <= 0)
    {
      return editor_.current_buffer;
    }
    const int idx = static_cast<int>(buf_id - 1);
    if (idx < 0 || idx >= static_cast<int>(editor_.buffers.size()))
    {
      return -1;
    }
    return idx;
  };

  if (method == "jot_ping")
  {
    return Value::str("pong");
  }

  if (method == "jot_get_api_info")
  {
    Value info = Value::object();
    info.map_set("version", Value::str("1.0.0"));
    info.map_set("protocol", Value::str("msgpack-rpc"));
    info.map_set("address", Value::str(address_));
#ifndef _WIN32
    info.map_set("pid", Value::integer(static_cast<int64_t>(getpid())));
#endif
    info.map_set("methods",
                 Value::array({
                     Value::str("jot_ping"),
                     Value::str("jot_get_api_info"),
                     Value::str("jot_get_mode"),
                     Value::str("jot_command"),
                     Value::str("jot_input"),
                     Value::str("jot_input_mouse"),
                     Value::str("jot_eval_lua"),
                     Value::str("jot_list_bufs"),
                     Value::str("jot_get_current_buf"),
                     Value::str("jot_set_current_buf"),
                     Value::str("jot_buf_get_lines"),
                     Value::str("jot_buf_set_lines"),
                     Value::str("jot_buf_get_name"),
                     Value::str("jot_buf_line_count"),
                     Value::str("jot_get_cursor"),
                     Value::str("jot_set_cursor"),
                     Value::str("jot_get_option"),
                     Value::str("jot_set_option"),
                     Value::str("jot_get_stats"),
                     Value::str("jot_ui_attach"),
                     Value::str("jot_ui_try_resize"),
                     Value::str("jot_ui_detach"),
                     Value::str("jot_ui_get_grid"),
                     Value::str("jot_quit"),
                 }));
    info.map_set("ui_events",
                 Value::array({
                     Value::str("grid_resize"),
                     Value::str("default_colors_set"),
                     Value::str("grid_line"),
                     Value::str("grid_cursor_goto"),
                     Value::str("flush"),
                 }));
    return info;
  }

  if (method == "jot_get_mode")
  {
    Value out = Value::object();
    out.map_set("mode", Value::str(editor_mode_short(editor_.mode)));
    out.map_set("name", Value::str(editor_mode_name(editor_.mode)));
    return out;
  }

  if (method == "jot_command")
  {
    if (params.empty() || !params[0].is_str())
    {
      error_out = "jot_command requires a string command";
      return Value::nil();
    }
    editor_.execute_command(params[0].s);
    editor_.needs_redraw = true;
    editor_.render_frame();
    return Value::boolean(true);
  }

  if (method == "jot_input")
  {
    if (params.empty() || !params[0].is_str())
    {
      error_out = "jot_input requires a string of keys";
      return Value::nil();
    }
    const auto events = parse_input_keys(params[0].s);
    for (const Event &ev : events)
    {
      editor_.handle_terminal_event(ev);
    }
    editor_.needs_redraw = true;
    editor_.render_frame();
    return Value::integer(static_cast<int64_t>(events.size()));
  }

  if (method == "jot_input_mouse")
  {
    if (params.size() < 5)
    {
      error_out = "jot_input_mouse(button, action, mods, row, col) requires 5 args";
      return Value::nil();
    }
    const std::string btn = params[0].as_str("left");
    const std::string act = params[1].as_str("press");
    const std::string mods = params[2].as_str("");
    const int row = static_cast<int>(params[3].as_int(0));
    const int col = static_cast<int>(params[4].as_int(0));

    Event ev{};
    ev.type = EVENT_MOUSE;
    ev.mouse = {};
    ev.mouse.x = col;
    ev.mouse.y = row;
    ev.mouse.ctrl = mods.find('C') != std::string::npos || mods.find('c') != std::string::npos;
    ev.mouse.shift = mods.find('S') != std::string::npos || mods.find('s') != std::string::npos;
    ev.mouse.alt = mods.find('A') != std::string::npos || mods.find('M') != std::string::npos;

    int bcode = MouseCode::Primary;
    if (btn == "middle")
      bcode = MouseCode::Middle;
    else if (btn == "right")
      bcode = MouseCode::Secondary;
    else if (btn == "wheel")
      bcode = (act == "up") ? MouseCode::WheelUp : MouseCode::WheelDown;

    if (act == "drag" || act == "move")
      bcode |= MouseCode::Motion;
    ev.mouse.button = bcode;
    ev.mouse.pressed = (act == "press" || act == "drag" || act == "up" || act == "down");
    ev.mouse.released = (act == "release");

    editor_.handle_terminal_event(ev);
    editor_.needs_redraw = true;
    editor_.render_frame();
    return Value::boolean(true);
  }

  if (method == "jot_eval_lua")
  {
    if (params.empty() || !params[0].is_str())
    {
      error_out = "jot_eval_lua requires a Lua code string";
      return Value::nil();
    }
    if (!editor_.lua_api)
    {
      error_out = "Lua runtime unavailable";
      return Value::nil();
    }
    Value res;
    if (!editor_.lua_api->eval_msgpack(params[0].s, res, error_out))
    {
      return Value::nil();
    }
    editor_.needs_redraw = true;
    editor_.render_frame();
    return res;
  }

  if (method == "jot_list_bufs")
  {
    Value list = Value::array();
    for (size_t i = 0; i < editor_.buffers.size(); i++)
    {
      const FileBuffer &b = editor_.buffers[i];
      Value item = Value::object();
      item.map_set("id", Value::integer(static_cast<int64_t>(i + 1)));
      item.map_set("path", Value::str(b.filepath));
      const std::string name =
          b.filepath.empty() ? "[No Name]" : std::filesystem::path(b.filepath).filename().string();
      item.map_set("name", Value::str(name));
      item.map_set("modified", Value::boolean(b.modified));
      item.map_set("active", Value::boolean(static_cast<int>(i) == editor_.current_buffer));
      item.map_set("line_count", Value::integer(static_cast<int64_t>(b.line_count())));
      list.arr.push_back(std::move(item));
    }
    return list;
  }

  if (method == "jot_get_current_buf")
  {
    return Value::integer(static_cast<int64_t>(editor_.current_buffer + 1));
  }

  if (method == "jot_set_current_buf")
  {
    if (params.empty() || !params[0].is_int())
    {
      error_out = "jot_set_current_buf requires a 1-based buffer id";
      return Value::nil();
    }
    const int idx = resolve_buf(params[0].as_int());
    if (idx < 0)
    {
      error_out = "invalid buffer id";
      return Value::nil();
    }
    const bool ok = editor_.host().core.switch_buffer(idx);
    editor_.needs_redraw = true;
    editor_.render_frame();
    return Value::boolean(ok);
  }

  if (method == "jot_buf_get_lines")
  {
    const int64_t bid = params.size() >= 1 ? params[0].as_int(0) : 0;
    const int idx = resolve_buf(bid);
    if (idx < 0)
    {
      error_out = "invalid buffer id";
      return Value::nil();
    }
    const FileBuffer &b = editor_.buffers[(size_t)idx];
    const int total = static_cast<int>(b.line_count());
    int start = params.size() >= 2 ? static_cast<int>(params[1].as_int(0)) : 0;
    int end = params.size() >= 3 ? static_cast<int>(params[2].as_int(-1)) : -1;
    if (start < 0)
      start = std::max(0, total + start + 1);
    if (end < 0)
      end = total + end + 1;
    start = std::clamp(start, 0, total);
    end = std::clamp(end, start, total);
    Value out = Value::array();
    out.arr.reserve(static_cast<size_t>(end - start));
    for (int i = start; i < end; i++)
    {
      out.arr.push_back(Value::str(b.line(i)));
    }
    return out;
  }

  if (method == "jot_buf_set_lines")
  {
    if (params.size() < 4 || !params[3].is_array())
    {
      error_out = "jot_buf_set_lines(buf_id, start, end, lines) requires 4 args";
      return Value::nil();
    }
    const int idx = resolve_buf(params[0].as_int(0));
    if (idx < 0)
    {
      error_out = "invalid buffer id";
      return Value::nil();
    }
    FileBuffer &b = editor_.buffers[(size_t)idx];
    const int total = static_cast<int>(b.line_count());
    int start = static_cast<int>(params[1].as_int(0));
    int end = static_cast<int>(params[2].as_int(-1));
    if (start < 0)
      start = std::max(0, total + start + 1);
    if (end < 0)
      end = total + end + 1;
    start = std::clamp(start, 0, total);
    end = std::clamp(end, start, total);

    std::vector<std::string> replacement;
    replacement.reserve(params[3].arr.size());
    for (const auto &v : params[3].arr)
    {
      replacement.push_back(v.as_str());
    }
    b.lines.erase(b.lines.begin() + start, b.lines.begin() + end);
    b.lines.insert(b.lines.begin() + start, replacement.begin(), replacement.end());
    if (b.lines.empty())
    {
      b.lines.push_back("");
    }
    b.modified = true;
    editor_.clamp_cursor(idx);
    editor_.needs_redraw = true;
    editor_.render_frame();
    return Value::boolean(true);
  }

  if (method == "jot_buf_get_name")
  {
    const int idx = resolve_buf(params.empty() ? 0 : params[0].as_int(0));
    if (idx < 0)
    {
      error_out = "invalid buffer id";
      return Value::nil();
    }
    return Value::str(editor_.buffers[(size_t)idx].filepath);
  }

  if (method == "jot_buf_line_count")
  {
    const int idx = resolve_buf(params.empty() ? 0 : params[0].as_int(0));
    if (idx < 0)
    {
      error_out = "invalid buffer id";
      return Value::nil();
    }
    return Value::integer(static_cast<int64_t>(editor_.buffers[(size_t)idx].line_count()));
  }

  if (method == "jot_get_cursor")
  {
    const auto &b = editor_.get_buffer();
    return Value::array({Value::integer(b.cursor.y + 1), Value::integer(b.cursor.x)});
  }

  if (method == "jot_set_cursor")
  {
    if (params.size() < 2)
    {
      error_out = "jot_set_cursor(row, col) requires 2 args";
      return Value::nil();
    }
    auto &b = editor_.get_buffer();
    const int max_y = std::max(0, static_cast<int>(b.line_count()) - 1);
    b.cursor.y = std::clamp(static_cast<int>(params[0].as_int(1)) - 1, 0, max_y);
    const int max_x = static_cast<int>(b.line(b.cursor.y).size());
    b.cursor.x = std::clamp(static_cast<int>(params[1].as_int(0)), 0, max_x);
    b.preferred_x = b.cursor.x;
    editor_.ensure_cursor_visible();
    editor_.needs_redraw = true;
    editor_.render_frame();
    return Value::boolean(true);
  }

  if (method == "jot_get_option")
  {
    if (params.empty() || !params[0].is_str())
    {
      error_out = "jot_get_option requires a key string";
      return Value::nil();
    }
    return Value::str(editor_.config.get(params[0].s, ""));
  }

  if (method == "jot_set_option")
  {
    if (params.size() < 2 || !params[0].is_str())
    {
      error_out = "jot_set_option(key, value) requires 2 args";
      return Value::nil();
    }
    std::string val;
    if (params[1].is_bool())
      val = params[1].b ? "true" : "false";
    else if (params[1].is_int())
      val = std::to_string(params[1].as_int());
    else
      val = params[1].as_str();
    editor_.config.set(params[0].s, val);
    editor_.apply_config_live();
    editor_.config.save();
    editor_.needs_redraw = true;
    editor_.render_frame();
    return Value::boolean(true);
  }

  if (method == "jot_get_stats")
  {
    Value out = Value::object();
#ifndef _WIN32
    out.map_set("pid", Value::integer(static_cast<int64_t>(getpid())));
#endif
    const auto &fp = editor_.frame_perf;
    const auto now = std::chrono::steady_clock::now();
    const int64_t up =
        std::chrono::duration_cast<std::chrono::milliseconds>(now - fp.started_at).count();
    out.map_set("uptime_ms", Value::integer(std::max<int64_t>(0, up)));
    if (editor_.lua_api)
    {
      const long long rss = editor_.lua_api->process_memory_bytes();
      if (rss >= 0)
        out.map_set("rss_bytes", Value::integer(rss));
    }
    out.map_set("frame_count", Value::integer(static_cast<int64_t>(fp.total_frames)));
    out.map_set("frame_last_ms", Value::floating(static_cast<double>(fp.last_frame_us) / 1000.0));
    out.map_set("fps", Value::floating(fp.last_fps));
    out.map_set("buffers", Value::integer(static_cast<int64_t>(editor_.buffers.size())));
    out.map_set("panes", Value::integer(static_cast<int64_t>(editor_.panes.size())));
    out.map_set("lsp_clients", Value::integer(static_cast<int64_t>(editor_.lsp_clients.size())));
    out.map_set("rpc_clients", Value::integer(static_cast<int64_t>(client_count())));
    return out;
  }

  if (method == "jot_ui_attach")
  {
    const int w = params.size() >= 1 ? std::clamp<int>(static_cast<int>(params[0].as_int(80)), 10, 500) : 80;
    const int h = params.size() >= 2 ? std::clamp<int>(static_cast<int>(params[1].as_int(24)), 5, 200) : 24;
    if (client)
    {
      client->ui_attached = true;
      client->last_w = 0;
      client->last_h = 0;
      client->last_rows.clear();
    }
    editor_.apply_resize(w, h);
    editor_.needs_redraw = true;
    // Render after returning so the response lands cleanly before or with the initial redraw.
    editor_.event_loop_.post(
        [this, client]()
        {
          editor_.render_frame();
          if (client && !client->closed && client->ui_attached && client->last_w == 0)
          {
            push_ui_redraw(client, true);
          }
        });
    return Value::boolean(true);
  }

  if (method == "jot_ui_try_resize")
  {
    if (params.size() < 2)
    {
      error_out = "jot_ui_try_resize(width, height) requires 2 args";
      return Value::nil();
    }
    const int w = std::clamp<int>(static_cast<int>(params[0].as_int(80)), 10, 500);
    const int h = std::clamp<int>(static_cast<int>(params[1].as_int(24)), 5, 200);
    editor_.apply_resize(w, h);
    editor_.needs_redraw = true;
    editor_.render_frame();
    return Value::boolean(true);
  }

  if (method == "jot_ui_detach")
  {
    if (client)
    {
      client->ui_attached = false;
      client->last_rows.clear();
    }
    return Value::boolean(true);
  }

  if (method == "jot_ui_get_grid")
  {
    if (!editor_.ui)
    {
      error_out = "UI grid unavailable";
      return Value::nil();
    }
    editor_.needs_redraw = true;
    editor_.render_frame();
    const UI &u = *editor_.ui;
    const int w = u.get_width();
    const int h = u.get_height();
    Value out = Value::object();
    out.map_set("width", Value::integer(w));
    out.map_set("height", Value::integer(h));
    int cx = 0, cy = 0;
    u.cursor_park_cell(cx, cy);
    out.map_set("cursor_x", Value::integer(cx));
    out.map_set("cursor_y", Value::integer(cy));
    out.map_set("cursor_visible", Value::boolean(u.cursor_shown()));
    out.map_set("cursor_shape", Value::str(cursor_shape_name(u.get_cursor_shape())));
    out.map_set("default_fg", Value::integer(cell_color_rgb(u.get_default_fg(), kNoRgb)));
    out.map_set("default_bg", Value::integer(cell_color_rgb(u.get_default_bg(), kNoRgb)));
    Value rows = Value::array();
    rows.arr.reserve(static_cast<size_t>(h));
    for (int y = 0; y < h; y++)
    {
      std::string line;
      line.reserve(static_cast<size_t>(w));
      for (int x = 0; x < w; x++)
      {
        const UICell *c = u.cell_at(x, y);
        if (!c || c->ch.empty())
          continue;
        line += c->ch;
      }
      rows.arr.push_back(Value::str(std::move(line)));
    }
    out.map_set("lines", std::move(rows));
    return out;
  }

  if (method == "jot_quit")
  {
    editor_.running = false;
    editor_.event_loop_.post([this]() { editor_.event_loop_.stop(); });
    return Value::boolean(true);
  }

  error_out = "unknown method: " + method;
  return Value::nil();
}

void RpcServer::notify_frame_rendered()
{
  if (!impl_ || shutting_down_)
    return;
  for (const auto &c : impl_->clients)
  {
    if (c && !c->closed && c->ui_attached)
    {
      push_ui_redraw(c.get(), false);
    }
  }
}

void RpcServer::push_ui_redraw(Client *client, bool force_full)
{
  if (!client || client->closed || !client->ui_attached || !editor_.ui)
    return;
  const UI &u = *editor_.ui;
  const int w = u.get_width();
  const int h = u.get_height();
  if (w <= 0 || h <= 0)
    return;

  std::vector<Value> events;

  const bool resized = force_full || (w != client->last_w) || (h != client->last_h);
  if (resized)
  {
    events.push_back(Value::array(
        {Value::str("grid_resize"), Value::array({Value::integer(w), Value::integer(h)})}));
    client->last_w = w;
    client->last_h = h;
    client->last_rows.assign(static_cast<size_t>(h), std::vector<RpcCellSnapshot>());
  }

  const int64_t def_fg = cell_color_rgb(u.get_default_fg(), kNoRgb);
  const int64_t def_bg = cell_color_rgb(u.get_default_bg(), kNoRgb);
  if (resized || def_fg != client->last_def_fg || def_bg != client->last_def_bg)
  {
    events.push_back(Value::array(
        {Value::str("default_colors_set"),
         Value::array({Value::integer(def_fg), Value::integer(def_bg)})}));
    client->last_def_fg = def_fg;
    client->last_def_bg = def_bg;
  }

  // Row-level cell diff with run-length repeat compression for identical adjacent cells.
  std::vector<RpcCellSnapshot> cur_row(static_cast<size_t>(w));
  for (int y = 0; y < h; y++)
  {
    for (int x = 0; x < w; x++)
    {
      const UICell *c = u.cell_at(x, y);
      RpcCellSnapshot &dst = cur_row[(size_t)x];
      if (c)
      {
        dst.ch = c->ch;
        dst.fg = cell_color_rgb(c->fg, c->fg_rgb);
        dst.bg = cell_color_rgb(c->bg, c->bg_rgb);
        dst.attrs = cell_attrs(*c);
      }
      else
      {
        dst = {" ", def_fg, def_bg, 0};
      }
    }
    if (!resized && client->last_rows[(size_t)y] == cur_row)
    {
      continue;
    }

    Value cells = Value::array();
    int x = 0;
    while (x < w)
    {
      const RpcCellSnapshot &run = cur_row[(size_t)x];
      int repeat = 1;
      while (x + repeat < w && cur_row[(size_t)(x + repeat)] == run)
      {
        repeat++;
      }
      if (repeat > 1)
      {
        cells.arr.push_back(Value::array({
            Value::str(run.ch),
            Value::integer(run.fg),
            Value::integer(run.bg),
            Value::uinteger(run.attrs),
            Value::integer(repeat),
        }));
      }
      else
      {
        cells.arr.push_back(Value::array({
            Value::str(run.ch),
            Value::integer(run.fg),
            Value::integer(run.bg),
            Value::uinteger(run.attrs),
        }));
      }
      x += repeat;
    }
    events.push_back(Value::array({
        Value::str("grid_line"),
        Value::array({Value::integer(y), Value::integer(0), std::move(cells)}),
    }));
    client->last_rows[(size_t)y] = cur_row;
  }

  int cx = 0, cy = 0;
  u.cursor_park_cell(cx, cy);
  const bool cvis = u.cursor_shown();
  const UICursorShape cshape = u.get_cursor_shape();
  if (resized || !events.empty() || cx != client->last_cx || cy != client->last_cy
      || cvis != client->last_cvis || cshape != client->last_cshape)
  {
    events.push_back(Value::array({
        Value::str("grid_cursor_goto"),
        Value::array({
            Value::integer(cy),
            Value::integer(cx),
            Value::boolean(cvis),
            Value::str(cursor_shape_name(cshape)),
        }),
    }));
    client->last_cx = cx;
    client->last_cy = cy;
    client->last_cvis = cvis;
    client->last_cshape = cshape;
  }

  if (events.empty())
    return;

  events.push_back(Value::array({Value::str("flush"), Value::array()}));
  Value notif = Value::array({
      Value::uinteger(2),
      Value::str("redraw"),
      Value::array(std::move(events)),
  });
  send_value(client, notif);
}
