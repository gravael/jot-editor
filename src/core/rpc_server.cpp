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
#include <unordered_map>
#include <unordered_set>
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

  int mode_index(EditorMode m)
  {
    switch (m)
    {
    case EditorMode::Insert:
      return 1;
    case EditorMode::Visual:
      return 2;
    case EditorMode::VisualLine:
      return 3;
    case EditorMode::Normal:
    default:
      return 0;
    }
  }

  struct HlKey
  {
    int64_t fg = -1;
    int64_t bg = -1;
    uint8_t attrs = 0;
    bool operator==(const HlKey &o) const
    {
      return fg == o.fg && bg == o.bg && attrs == o.attrs;
    }
  };

  struct HlKeyHash
  {
    size_t operator()(const HlKey &k) const
    {
      size_t h = static_cast<size_t>(k.fg + 2);
      h ^= static_cast<size_t>(k.bg + 2) * 2654435761u;
      h ^= static_cast<size_t>(k.attrs) * 40503u;
      return h;
    }
  };

  struct RpcCellSnapshot
  {
    std::string ch;
    int64_t fg = -1;
    int64_t bg = -1;
    uint8_t attrs = 0;
    uint32_t hl_id = 0;
    bool operator==(const RpcCellSnapshot &o) const
    {
      return fg == o.fg && bg == o.bg && attrs == o.attrs && ch == o.ch;
    }
  };

  struct FloatRectSnapshot
  {
    int handle = 0;
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
    std::string surface;
    bool operator==(const FloatRectSnapshot &o) const
    {
      return handle == o.handle && x == o.x && y == o.y && w == o.w && h == o.h
             && surface == o.surface;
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
            code = 1011;
          else if (lower == "right")
            code = 1010;
          else if (lower == "home")
            code = 1012;
          else if (lower == "end")
            code = 1013;
          else if (lower == "del" || lower == "delete")
            code = 1014;
          else if (lower == "pageup" || lower == "pgup")
            code = 1015;
          else if (lower == "pagedown" || lower == "pgdn")
            code = 1016;
          else if (lower == "s-tab" || lower == "backtab")
            code = 1017;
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

  Value hl_attrs_map(const HlKey &k)
  {
    Value m = Value::object();
    if (k.fg >= 0)
      m.map_set("foreground", Value::integer(k.fg));
    if (k.bg >= 0)
      m.map_set("background", Value::integer(k.bg));
    if (k.attrs & 1u)
      m.map_set("bold", Value::boolean(true));
    if (k.attrs & 2u)
      m.map_set("italic", Value::boolean(true));
    if (k.attrs & 4u)
      m.map_set("underline", Value::boolean(true));
    if (k.attrs & 8u)
      m.map_set("dim", Value::boolean(true));
    if (k.attrs & 16u)
      m.map_set("reverse", Value::boolean(true));
    return m;
  }
} // namespace

struct RpcServer::Client
{
  uint64_t id = 0;
  std::string stream_kind = "socket";
  RpcServer *owner = nullptr;
  uv_stream_t *read_stream = nullptr;
  uv_stream_t *write_stream = nullptr;
  bool is_stdio = false;
  bool closed = false;
  std::vector<uint8_t> rx_buf;

  // Client metadata & pub/sub.
  Value client_info = Value::object();
  std::unordered_set<std::string> subscriptions;
  std::unordered_set<int> attached_bufs;

  // Bidirectional server -> client pending requests.
  uint64_t next_req_id = 1;
  std::unordered_map<uint64_t, RpcServer::ResponseCallback> pending_requests;

  // UI frontend attachment state (jot_ui_attach / nvim_ui_attach).
  bool ui_attached = false;
  bool ext_hlstate = false;
  bool ext_multigrid = true;
  bool ext_cmdline = false;
  bool ext_popupmenu = false;
  bool ext_messages = false;
  bool ext_tabline = false;
  bool mode_info_sent = false;
  int last_w = 0;
  int last_h = 0;
  int64_t last_def_fg = -2;
  int64_t last_def_bg = -2;
  int last_cx = -1;
  int last_cy = -1;
  bool last_cvis = false;
  UICursorShape last_cshape = UICursorShape::Block;
  int last_mode_idx = -1;
  std::string last_title;
  bool last_busy = false;
  int last_scroll_buf = -1;
  int last_scroll_offset = -1;
  bool last_cmdline_visible = false;
  std::string last_cmdline_query;
  bool last_pum_visible = false;
  int last_pum_selected = -1;
  size_t last_pum_count = 0;
  std::string last_pum_first;
  uint64_t last_msg_gen = 0;
  int last_tab_cur = -1;
  std::vector<std::string> last_tab_names;
  uint32_t next_hl_id = 1;
  std::unordered_map<HlKey, uint32_t, HlKeyHash> hl_table;
  std::vector<std::vector<RpcCellSnapshot>> last_rows;
  std::vector<FloatRectSnapshot> last_floats;
};

struct RpcServer::Impl
{
  uv_stream_t *listener = nullptr;
  bool listener_is_tcp = false;
  uint64_t next_chan_id = 1;
  std::unordered_map<int, uint64_t> buf_ticks;
  std::unordered_map<int, std::vector<std::string>> buf_snapshots;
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

Value RpcServer::channel_info_value(const Client &c) const
{
  Value out = Value::object();
  out.map_set("id", Value::uinteger(c.id));
  out.map_set("stream", Value::str(c.stream_kind));
  out.map_set("ui_attached", Value::boolean(c.ui_attached));
  Value subs = Value::array();
  for (const auto &s : c.subscriptions)
  {
    subs.arr.push_back(Value::str(s));
  }
  out.map_set("subscriptions", std::move(subs));
  out.map_set("client", c.client_info);
  return out;
}

Value RpcServer::list_channels_value() const
{
  Value out = Value::array();
  if (!impl_)
    return out;
  for (const auto &c : impl_->clients)
  {
    if (c && !c->closed)
    {
      out.arr.push_back(channel_info_value(*c));
    }
  }
  return out;
}

bool RpcServer::start_stdio()
{
  uv_loop_t *loop = editor_.event_loop_.raw_loop();
  if (!loop)
    return false;

  int in_fd = 0;
  int out_fd = 1;
#ifndef _WIN32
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
  client->id = impl_->next_chan_id++;
  client->stream_kind = "stdio";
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
            self->accept_stream_client(client_tcp, "tcp", false);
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
          self->accept_stream_client(client_pipe, "socket", false);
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

void RpcServer::accept_stream_client(void *stream_ptr,
                                     const std::string &stream_kind,
                                     bool is_stdio)
{
  auto *stream = static_cast<uv_stream_t *>(stream_ptr);
  auto client = std::make_unique<Client>();
  client->id = impl_->next_chan_id++;
  client->stream_kind = stream_kind;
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

  // Fail any pending bidirectional requests cleanly.
  auto pending = std::move(client->pending_requests);
  client->pending_requests.clear();
  for (auto &kv : pending)
  {
    if (kv.second)
    {
      kv.second(Value::str("client disconnected"), Value::nil());
    }
  }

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

void RpcServer::broadcast_notification(const std::string &method, const std::vector<Value> &params)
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

void RpcServer::publish_event(const std::string &event, const std::vector<Value> &params)
{
  if (!impl_ || impl_->clients.empty())
    return;
  Value msg = Value::array({Value::uinteger(2), Value::str(event), Value::array(params)});
  for (const auto &c : impl_->clients)
  {
    if (c && !c->closed && c->subscriptions.count(event) > 0)
    {
      send_value(c.get(), msg);
    }
  }
}

bool RpcServer::request_client(uint64_t chan_id,
                               const std::string &method,
                               const std::vector<Value> &params,
                               ResponseCallback cb)
{
  if (!impl_)
    return false;
  Client *target = nullptr;
  for (const auto &c : impl_->clients)
  {
    if (c && !c->closed && c->id == chan_id)
    {
      target = c.get();
      break;
    }
  }
  if (!target)
    return false;
  const uint64_t mid = target->next_req_id++;
  target->pending_requests[mid] = std::move(cb);
  Value req = Value::array(
      {Value::uinteger(0), Value::uinteger(mid), Value::str(method), Value::array(params)});
  send_value(target, req);
  return true;
}

void RpcServer::notify_buf_changed(int buf_idx)
{
  if (!impl_ || shutting_down_ || buf_idx < 0 || buf_idx >= (int)editor_.buffers.size())
    return;
  const uint64_t tick = ++impl_->buf_ticks[buf_idx];
  const int buf_id = buf_idx + 1;

  bool any_attached = false;
  for (const auto &c : impl_->clients)
  {
    if (c && !c->closed && c->attached_bufs.count(buf_id) > 0)
    {
      any_attached = true;
      break;
    }
  }
  if (!any_attached)
    return;

  const FileBuffer &b = editor_.buffers[(size_t)buf_idx];
  std::vector<std::string> cur;
  cur.reserve(b.line_count());
  for (size_t i = 0; i < b.line_count(); i++)
  {
    cur.push_back(b.line((int)i));
  }

  int64_t firstline = 0;
  int64_t lastline = -1;
  Value lines = Value::array();

  auto snap_it = impl_->buf_snapshots.find(buf_idx);
  if (snap_it != impl_->buf_snapshots.end())
  {
    const auto &old = snap_it->second;
    const size_t old_n = old.size();
    const size_t new_n = cur.size();
    size_t first = 0;
    while (first < old_n && first < new_n && old[first] == cur[first])
      first++;
    size_t old_end = old_n;
    size_t new_end = new_n;
    while (old_end > first && new_end > first && old[old_end - 1] == cur[new_end - 1])
    {
      old_end--;
      new_end--;
    }
    if (first == old_n && first == new_n)
    {
      return;
    }
    firstline = static_cast<int64_t>(first);
    lastline = static_cast<int64_t>(old_end);
    lines.arr.reserve(new_end - first);
    for (size_t i = first; i < new_end; i++)
    {
      lines.arr.push_back(Value::str(cur[i]));
    }
    snap_it->second = std::move(cur);
  }
  else
  {
    lines.arr.reserve(cur.size());
    for (const auto &s : cur)
    {
      lines.arr.push_back(Value::str(s));
    }
    impl_->buf_snapshots[buf_idx] = std::move(cur);
  }

  Value msg = Value::array({
      Value::uinteger(2),
      Value::str("jot_buf_lines_event"),
      Value::array({
          Value::integer(buf_id),
          Value::uinteger(tick),
          Value::integer(firstline),
          Value::integer(lastline),
          std::move(lines),
          Value::boolean(false),
      }),
  });
  for (const auto &c : impl_->clients)
  {
    if (c && !c->closed && c->attached_bufs.count(buf_id) > 0)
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
  else if (msg_type == 1)
  {
    // Response from client to a bidirectional server -> client request: [1, msgid, err, res]
    if (frame.arr.size() < 4 || !client)
      return;
    const uint64_t msgid = frame.arr[1].as_uint(0);
    auto it = client->pending_requests.find(msgid);
    if (it != client->pending_requests.end())
    {
      ResponseCallback cb = std::move(it->second);
      client->pending_requests.erase(it);
      if (cb)
      {
        cb(frame.arr[2], frame.arr[3]);
      }
    }
  }
  else if (msg_type == 2)
  {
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

  auto resolve_win = [&](int64_t win_id) -> int
  {
    if (win_id <= 0)
    {
      return editor_.current_pane;
    }
    const int idx = static_cast<int>(win_id - 1);
    if (idx < 0 || idx >= static_cast<int>(editor_.panes.size()))
    {
      return -1;
    }
    return idx;
  };

  // Neovim `nvim_*` RPC compatibility shim so stock Neovide / Neovim msgpack-rpc
  // clients can connect directly without a Jot-specific adapter.
  if (method.rfind("nvim_", 0) == 0)
  {
    if (method == "nvim_get_api_info")
    {
      Value jot_meta = dispatch_method(client, "jot_get_api_info", {}, error_out);
      Value ver = Value::object();
      ver.map_set("major", Value::integer(0));
      ver.map_set("minor", Value::integer(10));
      ver.map_set("patch", Value::integer(0));
      ver.map_set("api_level", Value::integer(12));
      ver.map_set("api_compatible", Value::integer(0));
      ver.map_set("api_prerelease", Value::boolean(false));
      Value meta = Value::object();
      meta.map_set("version", std::move(ver));
      meta.map_set("jot_version", Value::str("1.2.0"));
      meta.map_set("protocol", Value::str("msgpack-rpc"));
      meta.map_set("ui_options",
                   Value::array({
                       Value::str("rgb"),
                       Value::str("ext_linegrid"),
                       Value::str("ext_hlstate"),
                       Value::str("ext_multigrid"),
                       Value::str("ext_cmdline"),
                       Value::str("ext_popupmenu"),
                       Value::str("ext_messages"),
                       Value::str("ext_tabline"),
                   }));
      if (const Value *ue = jot_meta.map_get("ui_events"))
        meta.map_set("ui_events", *ue);
      if (const Value *ms = jot_meta.map_get("methods"))
        meta.map_set("functions", *ms);
      return Value::array({Value::uinteger(client ? client->id : 0), std::move(meta)});
    }
    if (method == "nvim_exec_lua" || method == "nvim_eval")
    {
      std::vector<Value> fwd;
      if (!params.empty())
        fwd.push_back(params[0]);
      return dispatch_method(client, "jot_eval_lua", fwd, error_out);
    }
    if (method == "nvim_feedkeys")
    {
      std::vector<Value> fwd;
      if (!params.empty())
        fwd.push_back(params[0]);
      return dispatch_method(client, "jot_input", fwd, error_out);
    }
    if (method == "nvim_win_get_cursor")
    {
      const int widx = resolve_win(params.empty() ? 0 : params[0].as_int(0));
      if (widx < 0)
      {
        error_out = "invalid window id";
        return Value::nil();
      }
      const int bidx = editor_.panes[(size_t)widx].buffer_id;
      if (bidx < 0 || bidx >= (int)editor_.buffers.size())
      {
        error_out = "invalid window buffer";
        return Value::nil();
      }
      const Cursor c = editor_.buffers[(size_t)bidx].cursor;
      return Value::array({Value::integer(c.y + 1), Value::integer(c.x)});
    }
    if (method == "nvim_win_set_cursor")
    {
      if (params.size() < 2 || !params[1].is_array() || params[1].arr.size() < 2)
      {
        error_out = "nvim_win_set_cursor(win, [row, col]) requires 2 args";
        return Value::nil();
      }
      const int widx = resolve_win(params[0].as_int(0));
      if (widx < 0)
      {
        error_out = "invalid window id";
        return Value::nil();
      }
      const int bidx = editor_.panes[(size_t)widx].buffer_id;
      if (bidx < 0 || bidx >= (int)editor_.buffers.size())
      {
        error_out = "invalid window buffer";
        return Value::nil();
      }
      FileBuffer &b = editor_.buffers[(size_t)bidx];
      const int row = std::clamp<int>(
          static_cast<int>(params[1].arr[0].as_int(1)) - 1, 0, std::max(0, (int)b.line_count() - 1));
      const int col = std::clamp<int>(
          static_cast<int>(params[1].arr[1].as_int(0)), 0, (int)b.line(row).size());
      b.cursor = {col, row};
      b.preferred_x = col;
      editor_.needs_redraw = true;
      return Value::nil();
    }
    if (method == "nvim_get_option_value" || method == "nvim_get_option")
    {
      std::vector<Value> fwd;
      if (!params.empty())
        fwd.push_back(params[0]);
      return dispatch_method(client, "jot_get_option", fwd, error_out);
    }
    if (method == "nvim_set_option_value" || method == "nvim_set_option")
    {
      std::vector<Value> fwd;
      if (params.size() >= 2)
      {
        fwd.push_back(params[0]);
        fwd.push_back(params[1]);
      }
      return dispatch_method(client, "jot_set_option", fwd, error_out);
    }
    if (method == "nvim_out_write" || method == "nvim_err_writeln")
    {
      if (!params.empty() && params[0].is_str())
      {
        editor_.set_message(params[0].s);
        editor_.needs_redraw = true;
        editor_.render_frame();
      }
      return Value::nil();
    }
    if (method == "nvim_get_var")
    {
      if (params.empty() || !params[0].is_str())
      {
        error_out = "nvim_get_var requires variable name";
        return Value::nil();
      }
      Value res;
      if (!editor_.lua_api || !editor_.lua_api->get_global_msgpack(params[0].s, res))
      {
        error_out = "Lua runtime unavailable";
        return Value::nil();
      }
      return res;
    }
    if (method == "nvim_set_var")
    {
      if (params.size() < 2 || !params[0].is_str())
      {
        error_out = "nvim_set_var requires name and value";
        return Value::nil();
      }
      if (!editor_.lua_api || !editor_.lua_api->set_global_msgpack(params[0].s, params[1]))
      {
        error_out = "Lua runtime unavailable";
        return Value::nil();
      }
      return Value::nil();
    }
    return dispatch_method(client, "jot_" + method.substr(5), params, error_out);
  }

  if (method == "jot_ping")
  {
    return Value::str("pong");
  }

  if (method == "jot_get_api_info")
  {
    Value info = Value::object();
    info.map_set("version", Value::str("1.2.0"));
    info.map_set("protocol", Value::str("msgpack-rpc"));
    info.map_set("nvim_compat", Value::boolean(true));
    info.map_set("address", Value::str(address_));
    if (client)
      info.map_set("channel_id", Value::uinteger(client->id));
#ifndef _WIN32
    info.map_set("pid", Value::integer(static_cast<int64_t>(getpid())));
#endif
    info.map_set("methods",
                 Value::array({
                     Value::str("jot_ping"),
                     Value::str("jot_get_api_info"),
                     Value::str("jot_get_mode"),
                     Value::str("jot_call_atomic"),
                     Value::str("jot_get_chan_info"),
                     Value::str("jot_list_chans"),
                     Value::str("jot_set_client_info"),
                     Value::str("jot_subscribe"),
                     Value::str("jot_unsubscribe"),
                     Value::str("jot_command"),
                     Value::str("jot_input"),
                     Value::str("jot_input_mouse"),
                     Value::str("jot_eval_lua"),
                     Value::str("jot_list_bufs"),
                     Value::str("jot_get_current_buf"),
                     Value::str("jot_set_current_buf"),
                     Value::str("jot_create_buf"),
                     Value::str("jot_buf_delete"),
                     Value::str("jot_buf_get_lines"),
                     Value::str("jot_buf_set_lines"),
                     Value::str("jot_buf_get_name"),
                     Value::str("jot_buf_line_count"),
                     Value::str("jot_buf_get_changedtick"),
                     Value::str("jot_buf_get_option"),
                     Value::str("jot_buf_set_option"),
                     Value::str("jot_buf_attach"),
                     Value::str("jot_buf_detach"),
                     Value::str("jot_list_wins"),
                     Value::str("jot_get_current_win"),
                     Value::str("jot_set_current_win"),
                     Value::str("jot_win_get_buf"),
                     Value::str("jot_win_get_config"),
                     Value::str("jot_win_close"),
                     Value::str("jot_get_cursor"),
                     Value::str("jot_set_cursor"),
                     Value::str("jot_get_option"),
                     Value::str("jot_set_option"),
                     Value::str("jot_get_diagnostics"),
                     Value::str("jot_list_lsp_clients"),
                     Value::str("jot_get_stats"),
                     Value::str("jot_ui_attach"),
                     Value::str("jot_ui_try_resize"),
                     Value::str("jot_ui_set_option"),
                     Value::str("jot_ui_detach"),
                     Value::str("jot_ui_get_grid"),
                     Value::str("jot_quit"),
                 }));
    info.map_set("ui_events",
                 Value::array({
                     Value::str("grid_resize"),
                     Value::str("default_colors_set"),
                     Value::str("hl_attr_define"),
                     Value::str("mode_info_set"),
                     Value::str("mode_change"),
                     Value::str("set_title"),
                     Value::str("mouse_on"),
                     Value::str("grid_scroll"),
                     Value::str("grid_line"),
                     Value::str("win_float_pos"),
                     Value::str("cmdline_show"),
                     Value::str("cmdline_hide"),
                     Value::str("popupmenu_show"),
                     Value::str("popupmenu_select"),
                     Value::str("popupmenu_hide"),
                     Value::str("msg_show"),
                     Value::str("msg_clear"),
                     Value::str("tabline_update"),
                     Value::str("busy_start"),
                     Value::str("busy_stop"),
                     Value::str("grid_cursor_goto"),
                     Value::str("flush"),
                 }));
    return info;
  }

  if (method == "jot_call_atomic")
  {
    if (params.empty() || !params[0].is_array())
    {
      error_out = "jot_call_atomic requires an array of [method, args] calls";
      return Value::nil();
    }
    Value results = Value::array();
    Value err_tuple = Value::nil();
    const auto &calls = params[0].arr;
    for (size_t i = 0; i < calls.size(); i++)
    {
      if (!calls[i].is_array() || calls[i].arr.empty() || !calls[i].arr[0].is_str())
      {
        err_tuple = Value::array(
            {Value::integer(static_cast<int64_t>(i)), Value::str("malformed atomic call entry")});
        break;
      }
      const std::string sub_method = calls[i].arr[0].s;
      if (sub_method == "jot_call_atomic" || sub_method == "nvim_call_atomic")
      {
        err_tuple = Value::array(
            {Value::integer(static_cast<int64_t>(i)), Value::str("nested jot_call_atomic forbidden")});
        break;
      }
      const std::vector<Value> sub_params =
          (calls[i].arr.size() >= 2 && calls[i].arr[1].is_array()) ? calls[i].arr[1].arr
                                                                   : std::vector<Value>{};
      std::string sub_err;
      Value sub_res = dispatch_method(client, sub_method, sub_params, sub_err);
      if (!sub_err.empty())
      {
        err_tuple =
            Value::array({Value::integer(static_cast<int64_t>(i)), Value::str(sub_err)});
        break;
      }
      results.arr.push_back(std::move(sub_res));
    }
    return Value::array({std::move(results), std::move(err_tuple)});
  }

  if (method == "jot_get_chan_info")
  {
    const uint64_t want =
        (!params.empty() && params[0].as_uint(0) > 0) ? params[0].as_uint(0)
                                                      : (client ? client->id : 0);
    for (const auto &c : impl_->clients)
    {
      if (c && !c->closed && c->id == want)
      {
        return channel_info_value(*c);
      }
    }
    error_out = "unknown channel id";
    return Value::nil();
  }

  if (method == "jot_list_chans")
  {
    return list_channels_value();
  }

  if (method == "jot_set_client_info")
  {
    if (!client || params.empty() || !params[0].is_str())
    {
      error_out = "jot_set_client_info(name, [version, type, methods, attrs]) requires name";
      return Value::nil();
    }
    Value info = Value::object();
    info.map_set("name", params[0]);
    if (params.size() >= 2)
      info.map_set("version", params[1]);
    if (params.size() >= 3)
      info.map_set("type", params[2]);
    if (params.size() >= 4)
      info.map_set("methods", params[3]);
    if (params.size() >= 5)
      info.map_set("attributes", params[4]);
    client->client_info = std::move(info);
    return Value::boolean(true);
  }

  if (method == "jot_subscribe")
  {
    if (!client || params.empty() || !params[0].is_str())
    {
      error_out = "jot_subscribe requires an event name string";
      return Value::nil();
    }
    client->subscriptions.insert(params[0].s);
    return Value::boolean(true);
  }

  if (method == "jot_unsubscribe")
  {
    if (!client || params.empty() || !params[0].is_str())
    {
      error_out = "jot_unsubscribe requires an event name string";
      return Value::nil();
    }
    client->subscriptions.erase(params[0].s);
    return Value::boolean(true);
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

  if (method == "jot_create_buf")
  {
    FileBuffer fb;
    fb.lines.push_back("");
    fb.cursor = {0, 0};
    fb.preferred_x = 0;
    fb.selection = {{0, 0}, {0, 0}, false};
    fb.modified = false;
    editor_.buffers.push_back(std::move(fb));
    const int new_id = static_cast<int>(editor_.buffers.size());
    editor_.needs_redraw = true;
    return Value::integer(new_id);
  }

  if (method == "jot_buf_delete")
  {
    const int idx = resolve_buf(params.empty() ? 0 : params[0].as_int(0));
    if (idx < 0)
    {
      error_out = "invalid buffer id";
      return Value::nil();
    }
    if (editor_.buffers.size() <= 1)
    {
      error_out = "cannot delete last buffer";
      return Value::nil();
    }
    const int prev = editor_.current_buffer;
    editor_.current_buffer = idx;
    editor_.close_buffer();
    if (editor_.current_buffer >= static_cast<int>(editor_.buffers.size()))
    {
      editor_.current_buffer = std::max(0, static_cast<int>(editor_.buffers.size()) - 1);
    }
    (void)prev;
    editor_.needs_redraw = true;
    editor_.render_frame();
    return Value::boolean(true);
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
    notify_buf_changed(idx);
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

  if (method == "jot_buf_get_changedtick")
  {
    const int idx = resolve_buf(params.empty() ? 0 : params[0].as_int(0));
    if (idx < 0)
    {
      error_out = "invalid buffer id";
      return Value::nil();
    }
    return Value::uinteger(impl_->buf_ticks[idx]);
  }

  if (method == "jot_buf_get_option")
  {
    if (params.size() < 2 || !params[1].is_str())
    {
      error_out = "jot_buf_get_option(buf_id, key) requires 2 args";
      return Value::nil();
    }
    const int idx = resolve_buf(params[0].as_int(0));
    if (idx < 0)
    {
      error_out = "invalid buffer id";
      return Value::nil();
    }
    const auto &opts = editor_.buffers[(size_t)idx].options;
    auto it = opts.find(params[1].s);
    if (it != opts.end())
      return Value::str(it->second);
    return Value::str(editor_.config.get(params[1].s, ""));
  }

  if (method == "jot_buf_set_option")
  {
    if (params.size() < 3 || !params[1].is_str())
    {
      error_out = "jot_buf_set_option(buf_id, key, value) requires 3 args";
      return Value::nil();
    }
    const int idx = resolve_buf(params[0].as_int(0));
    if (idx < 0)
    {
      error_out = "invalid buffer id";
      return Value::nil();
    }
    std::string val;
    if (params[2].is_bool())
      val = params[2].b ? "true" : "false";
    else if (params[2].is_int())
      val = std::to_string(params[2].as_int());
    else
      val = params[2].as_str();
    editor_.buffers[(size_t)idx].options[params[1].s] = val;
    editor_.needs_redraw = true;
    editor_.render_frame();
    return Value::boolean(true);
  }

  if (method == "jot_buf_attach")
  {
    const int idx = resolve_buf(params.empty() ? 0 : params[0].as_int(0));
    if (idx < 0 || !client)
    {
      error_out = "invalid buffer id";
      return Value::nil();
    }
    const bool send_buf = params.size() >= 2 && params[1].as_bool(false);
    const int buf_id = idx + 1;
    client->attached_bufs.insert(buf_id);
    const FileBuffer &b = editor_.buffers[(size_t)idx];
    std::vector<std::string> snap;
    snap.reserve(b.line_count());
    for (size_t i = 0; i < b.line_count(); i++)
    {
      snap.push_back(b.line((int)i));
    }
    impl_->buf_snapshots[idx] = snap;
    if (send_buf)
    {
      Value lines = Value::array();
      lines.arr.reserve(snap.size());
      for (const auto &s : snap)
      {
        lines.arr.push_back(Value::str(s));
      }
      const uint64_t tick = impl_->buf_ticks[idx];
      editor_.event_loop_.post(
          [this, client, buf_id, tick, lines = std::move(lines)]() mutable
          {
            if (!client || client->closed || client->attached_bufs.count(buf_id) == 0)
              return;
            Value msg = Value::array({
                Value::uinteger(2),
                Value::str("jot_buf_lines_event"),
                Value::array({
                    Value::integer(buf_id),
                    Value::uinteger(tick),
                    Value::integer(0),
                    Value::integer(-1),
                    std::move(lines),
                    Value::boolean(false),
                }),
            });
            send_value(client, msg);
          });
    }
    return Value::boolean(true);
  }

  if (method == "jot_buf_detach")
  {
    const int idx = resolve_buf(params.empty() ? 0 : params[0].as_int(0));
    if (idx < 0 || !client)
    {
      error_out = "invalid buffer id";
      return Value::nil();
    }
    const int buf_id = idx + 1;
    client->attached_bufs.erase(buf_id);
    bool still_attached = false;
    for (const auto &c : impl_->clients)
    {
      if (c && !c->closed && c->attached_bufs.count(buf_id) > 0)
      {
        still_attached = true;
        break;
      }
    }
    if (!still_attached)
    {
      impl_->buf_snapshots.erase(idx);
    }
    return Value::boolean(true);
  }

  if (method == "jot_list_wins")
  {
    Value list = Value::array();
    for (size_t i = 0; i < editor_.panes.size(); i++)
    {
      const SplitPane &p = editor_.panes[i];
      Value item = Value::object();
      item.map_set("id", Value::integer(static_cast<int64_t>(i + 1)));
      item.map_set("buffer_id", Value::integer(static_cast<int64_t>(p.buffer_id + 1)));
      item.map_set("x", Value::integer(p.x));
      item.map_set("y", Value::integer(p.y));
      item.map_set("width", Value::integer(p.w));
      item.map_set("height", Value::integer(p.h));
      item.map_set("active", Value::boolean(static_cast<int>(i) == editor_.current_pane));
      list.arr.push_back(std::move(item));
    }
    return list;
  }

  if (method == "jot_get_current_win")
  {
    return Value::integer(static_cast<int64_t>(editor_.current_pane + 1));
  }

  if (method == "jot_set_current_win")
  {
    if (params.empty() || !params[0].is_int())
    {
      error_out = "jot_set_current_win requires a 1-based window id";
      return Value::nil();
    }
    const int idx = resolve_win(params[0].as_int());
    if (idx < 0)
    {
      error_out = "invalid window id";
      return Value::nil();
    }
    editor_.current_pane = idx;
    for (size_t i = 0; i < editor_.panes.size(); i++)
    {
      editor_.panes[i].active = (static_cast<int>(i) == idx);
    }
    if (editor_.panes[(size_t)idx].buffer_id >= 0
        && editor_.panes[(size_t)idx].buffer_id < static_cast<int>(editor_.buffers.size()))
    {
      editor_.current_buffer = editor_.panes[(size_t)idx].buffer_id;
    }
    editor_.needs_redraw = true;
    editor_.render_frame();
    return Value::boolean(true);
  }

  if (method == "jot_win_get_buf")
  {
    const int idx = resolve_win(params.empty() ? 0 : params[0].as_int(0));
    if (idx < 0)
    {
      error_out = "invalid window id";
      return Value::nil();
    }
    return Value::integer(static_cast<int64_t>(editor_.panes[(size_t)idx].buffer_id + 1));
  }

  if (method == "jot_win_get_config")
  {
    const int idx = resolve_win(params.empty() ? 0 : params[0].as_int(0));
    if (idx < 0)
    {
      error_out = "invalid window id";
      return Value::nil();
    }
    const SplitPane &p = editor_.panes[(size_t)idx];
    Value cfg = Value::object();
    cfg.map_set("id", Value::integer(idx + 1));
    cfg.map_set("buffer_id", Value::integer(p.buffer_id + 1));
    cfg.map_set("col", Value::integer(p.x));
    cfg.map_set("row", Value::integer(p.y));
    cfg.map_set("width", Value::integer(p.w));
    cfg.map_set("height", Value::integer(p.h));
    cfg.map_set("active", Value::boolean(idx == editor_.current_pane));
    return cfg;
  }

  if (method == "jot_win_close")
  {
    const int idx = resolve_win(params.empty() ? 0 : params[0].as_int(0));
    if (idx < 0)
    {
      error_out = "invalid window id";
      return Value::nil();
    }
    if (editor_.panes.size() <= 1)
    {
      error_out = "cannot close last window";
      return Value::nil();
    }
    editor_.current_pane = idx;
    editor_.execute_command(":close");
    editor_.needs_redraw = true;
    editor_.render_frame();
    return Value::boolean(true);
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

  if (method == "jot_get_diagnostics")
  {
    std::string filter_path;
    if (!params.empty() && params[0].is_int())
    {
      const int idx = resolve_buf(params[0].as_int(0));
      if (idx < 0)
      {
        error_out = "invalid buffer id";
        return Value::nil();
      }
      filter_path = editor_.buffers[(size_t)idx].filepath;
    }
    Value out = Value::array();
    for (const auto &cli : editor_.lsp_clients)
    {
      if (!cli)
        continue;
      for (const auto &entry : cli->last_diagnostics())
      {
        if (!filter_path.empty() && entry.first != filter_path)
          continue;
        for (const Diagnostic &d : entry.second)
        {
          Value row = Value::object();
          row.map_set("path", Value::str(entry.first));
          row.map_set("line", Value::integer(d.line + 1));
          row.map_set("col", Value::integer(d.col + 1));
          row.map_set("end_line", Value::integer(d.end_line + 1));
          row.map_set("end_col", Value::integer(d.end_col + 1));
          row.map_set("severity", Value::integer(d.severity));
          row.map_set("message", Value::str(d.message));
          row.map_set("source", Value::str(cli->get_language()));
          out.arr.push_back(std::move(row));
        }
      }
    }
    return out;
  }

  if (method == "jot_list_lsp_clients")
  {
    Value out = Value::array();
    for (const auto &cli : editor_.lsp_clients)
    {
      if (!cli)
        continue;
      Value item = Value::object();
      item.map_set("language", Value::str(cli->get_language()));
      item.map_set("root", Value::str(cli->get_root_path()));
      item.map_set("running", Value::boolean(cli->is_running()));
      out.arr.push_back(std::move(item));
    }
    return out;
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
    const int w =
        params.size() >= 1 ? std::clamp<int>(static_cast<int>(params[0].as_int(80)), 10, 500) : 80;
    const int h =
        params.size() >= 2 ? std::clamp<int>(static_cast<int>(params[1].as_int(24)), 5, 200) : 24;
    if (client)
    {
      client->ui_attached = true;
      client->ext_hlstate = false;
      client->ext_multigrid = true;
      client->ext_cmdline = false;
      client->ext_popupmenu = false;
      client->ext_messages = false;
      client->ext_tabline = false;
      if (params.size() >= 3 && params[2].is_map())
      {
        if (const Value *v = params[2].map_get("ext_hlstate"))
          client->ext_hlstate = v->as_bool(false);
        if (const Value *v = params[2].map_get("ext_multigrid"))
          client->ext_multigrid = v->as_bool(true);
        if (const Value *v = params[2].map_get("ext_cmdline"))
          client->ext_cmdline = v->as_bool(false);
        if (const Value *v = params[2].map_get("ext_popupmenu"))
          client->ext_popupmenu = v->as_bool(false);
        if (const Value *v = params[2].map_get("ext_messages"))
          client->ext_messages = v->as_bool(false);
        if (const Value *v = params[2].map_get("ext_tabline"))
          client->ext_tabline = v->as_bool(false);
      }
      client->mode_info_sent = false;
      client->last_w = 0;
      client->last_h = 0;
      client->last_mode_idx = -1;
      client->last_title.clear();
      client->last_scroll_buf = -1;
      client->last_scroll_offset = -1;
      client->last_cmdline_visible = false;
      client->last_cmdline_query.clear();
      client->last_pum_visible = false;
      client->last_pum_selected = -1;
      client->last_pum_count = 0;
      client->last_pum_first.clear();
      client->last_msg_gen = editor_.message_generation;
      client->last_tab_cur = -1;
      client->last_tab_names.clear();
      client->hl_table.clear();
      client->next_hl_id = 1;
      client->last_rows.clear();
      client->last_floats.clear();
    }
    editor_.apply_resize(w, h);
    editor_.needs_redraw = true;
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

  if (method == "jot_ui_set_option")
  {
    if (!client || params.size() < 2 || !params[0].is_str())
    {
      error_out = "jot_ui_set_option(name, value) requires 2 args";
      return Value::nil();
    }
    const std::string &opt = params[0].s;
    const bool on = params[1].as_bool(false);
    if (opt == "ext_hlstate")
      client->ext_hlstate = on;
    else if (opt == "ext_multigrid")
      client->ext_multigrid = on;
    else if (opt == "ext_cmdline")
      client->ext_cmdline = on;
    else if (opt == "ext_popupmenu")
      client->ext_popupmenu = on;
    else if (opt == "ext_messages")
      client->ext_messages = on;
    else if (opt == "ext_tabline")
      client->ext_tabline = on;
    else if (opt == "rgb" || opt == "ext_linegrid")
    {
      // Always truecolor linegrid; accepted for Neovim client compatibility.
    }
    else
    {
      error_out = "unknown UI option: " + opt;
      return Value::nil();
    }
    editor_.needs_redraw = true;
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
      client->last_floats.clear();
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

  if (!client->mode_info_sent)
  {
    client->mode_info_sent = true;
    events.push_back(Value::array({
        Value::str("mode_info_set"),
        Value::array({
            Value::boolean(true),
            Value::array({
                Value::array({Value::str("normal"), Value::str("block")}),
                Value::array({Value::str("insert"), Value::str("bar")}),
                Value::array({Value::str("visual"), Value::str("underline")}),
                Value::array({Value::str("visual_line"), Value::str("underline")}),
            }),
        }),
    }));
    events.push_back(Value::array({Value::str("mouse_on"), Value::array()}));
  }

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

  // Title change notification.
  std::string title = "jot";
  if (editor_.current_buffer >= 0 && editor_.current_buffer < (int)editor_.buffers.size())
  {
    const std::string &fp = editor_.buffers[(size_t)editor_.current_buffer].filepath;
    if (!fp.empty())
    {
      title = std::filesystem::path(fp).filename().string() + " - jot";
    }
  }
  if (resized || title != client->last_title)
  {
    events.push_back(Value::array({Value::str("set_title"), Value::array({Value::str(title)})}));
    client->last_title = title;
  }

  // Mode change notification.
  const int cur_mode = mode_index(editor_.mode);
  if (resized || cur_mode != client->last_mode_idx)
  {
    events.push_back(Value::array({
        Value::str("mode_change"),
        Value::array({Value::str(editor_mode_name(editor_.mode)), Value::integer(cur_mode)}),
    }));
    client->last_mode_idx = cur_mode;
  }

  // Busy state transitions.
  const bool cur_busy = editor_.compile.running;
  if (cur_busy != client->last_busy)
  {
    events.push_back(
        Value::array({Value::str(cur_busy ? "busy_start" : "busy_stop"), Value::array()}));
    client->last_busy = cur_busy;
  }

  // Vertical scroll delta hint for smooth-scrolling external GUIs.
  if (!resized && editor_.current_pane >= 0 && editor_.current_pane < (int)editor_.panes.size()
      && editor_.current_buffer >= 0 && editor_.current_buffer < (int)editor_.buffers.size())
  {
    const SplitPane &pane = editor_.panes[(size_t)editor_.current_pane];
    const int cur_scroll = editor_.buffers[(size_t)editor_.current_buffer].scroll_offset;
    if (client->last_scroll_buf == editor_.current_buffer && client->last_scroll_offset >= 0
        && cur_scroll != client->last_scroll_offset)
    {
      const int delta = cur_scroll - client->last_scroll_offset;
      events.push_back(Value::array({
          Value::str("grid_scroll"),
          Value::array({
              Value::integer(pane.y),
              Value::integer(pane.y + pane.h),
              Value::integer(pane.x),
              Value::integer(pane.x + pane.w),
              Value::integer(delta),
          }),
      }));
    }
    client->last_scroll_buf = editor_.current_buffer;
    client->last_scroll_offset = cur_scroll;
  }

  // Collect newly introduced highlight attributes before emitting grid_line.
  std::vector<std::pair<uint32_t, HlKey>> new_hls;
  auto resolve_hl = [&](int64_t fg, int64_t bg, uint8_t attrs) -> uint32_t
  {
    if (fg == def_fg && bg == def_bg && attrs == 0)
      return 0;
    const HlKey key{fg, bg, attrs};
    auto it = client->hl_table.find(key);
    if (it != client->hl_table.end())
      return it->second;
    const uint32_t id = client->next_hl_id++;
    client->hl_table.emplace(key, id);
    new_hls.emplace_back(id, key);
    return id;
  };

  std::vector<Value> line_events;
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
        dst = {" ", def_fg, def_bg, 0, 0};
      }
      dst.hl_id = resolve_hl(dst.fg, dst.bg, dst.attrs);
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
      if (client->ext_hlstate)
      {
        if (repeat > 1)
        {
          cells.arr.push_back(Value::array({
              Value::str(run.ch),
              Value::uinteger(run.hl_id),
              Value::integer(repeat),
          }));
        }
        else
        {
          cells.arr.push_back(Value::array({
              Value::str(run.ch),
              Value::uinteger(run.hl_id),
          }));
        }
      }
      else
      {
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
      }
      x += repeat;
    }
    line_events.push_back(Value::array({
        Value::str("grid_line"),
        Value::array({Value::integer(y), Value::integer(0), std::move(cells)}),
    }));
    client->last_rows[(size_t)y] = cur_row;
  }

  for (const auto &nh : new_hls)
  {
    events.push_back(Value::array({
        Value::str("hl_attr_define"),
        Value::array({Value::uinteger(nh.first), hl_attrs_map(nh.second)}),
    }));
  }
  for (auto &le : line_events)
  {
    events.push_back(std::move(le));
  }

  // Float overlay rects (ext_multigrid) so external GUIs can render shadows/layers.
  if (client->ext_multigrid)
  {
    std::vector<FloatRectSnapshot> cur_floats;
    cur_floats.reserve(u.float_overlays.size());
    for (const auto &ov : u.float_overlays)
    {
      cur_floats.push_back({ov.handle, ov.x, ov.y, ov.w, ov.h, ov.surface});
    }
    if (resized || cur_floats != client->last_floats)
    {
      Value flist = Value::array();
      for (const auto &f : cur_floats)
      {
        Value fm = Value::object();
        fm.map_set("handle", Value::integer(f.handle));
        fm.map_set("col", Value::integer(f.x));
        fm.map_set("row", Value::integer(f.y));
        fm.map_set("width", Value::integer(f.w));
        fm.map_set("height", Value::integer(f.h));
        fm.map_set("surface", Value::str(f.surface));
        flist.arr.push_back(std::move(fm));
      }
      events.push_back(
          Value::array({Value::str("win_float_pos"), Value::array({std::move(flist)})}));
      client->last_floats = std::move(cur_floats);
    }
  }

  // Externalized command-line UI (ext_cmdline).
  if (client->ext_cmdline)
  {
    const bool open = editor_.show_command_palette;
    const std::string &query = editor_.command_palette_query;
    if (open && (!client->last_cmdline_visible || query != client->last_cmdline_query))
    {
      Value content = Value::array({Value::array({Value::integer(0), Value::str(query)})});
      events.push_back(Value::array({
          Value::str("cmdline_show"),
          Value::array({
              std::move(content),
              Value::integer(static_cast<int64_t>(query.size())),
              Value::str(":"),
              Value::str(""),
              Value::integer(0),
              Value::integer(1),
          }),
      }));
      client->last_cmdline_visible = true;
      client->last_cmdline_query = query;
    }
    else if (!open && client->last_cmdline_visible)
    {
      events.push_back(Value::array({Value::str("cmdline_hide"), Value::array({Value::integer(1)})}));
      client->last_cmdline_visible = false;
      client->last_cmdline_query.clear();
    }
  }

  // Externalized completion popupmenu (ext_popupmenu).
  if (client->ext_popupmenu)
  {
    const bool pum_vis = editor_.lsp_completion_visible && !editor_.lsp_completion_items.empty();
    if (pum_vis)
    {
      const size_t cnt = editor_.lsp_completion_items.size();
      const std::string &first_lbl = editor_.lsp_completion_items.front().label;
      const int sel = editor_.lsp_completion_selected;
      if (!client->last_pum_visible || cnt != client->last_pum_count
          || first_lbl != client->last_pum_first)
      {
        Value items = Value::array();
        items.arr.reserve(cnt);
        for (const auto &it : editor_.lsp_completion_items)
        {
          items.arr.push_back(Value::array({
              Value::str(it.label),
              Value::str(std::to_string(it.kind)),
              Value::str(it.detail),
              Value::str(""),
          }));
        }
        events.push_back(Value::array({
            Value::str("popupmenu_show"),
            Value::array({
                std::move(items),
                Value::integer(sel),
                Value::integer(std::max(0, editor_.lsp_completion_box_y)),
                Value::integer(std::max(0, editor_.lsp_completion_box_x)),
                Value::integer(1),
            }),
        }));
      }
      else if (sel != client->last_pum_selected)
      {
        events.push_back(
            Value::array({Value::str("popupmenu_select"), Value::array({Value::integer(sel)})}));
      }
      client->last_pum_visible = true;
      client->last_pum_selected = sel;
      client->last_pum_count = cnt;
      client->last_pum_first = first_lbl;
    }
    else if (client->last_pum_visible)
    {
      events.push_back(Value::array({Value::str("popupmenu_hide"), Value::array()}));
      client->last_pum_visible = false;
      client->last_pum_selected = -1;
      client->last_pum_count = 0;
      client->last_pum_first.clear();
    }
  }

  // Externalized message stream (ext_messages).
  if (client->ext_messages && editor_.message_generation != client->last_msg_gen)
  {
    client->last_msg_gen = editor_.message_generation;
    if (!editor_.last_message.empty())
    {
      Value chunks =
          Value::array({Value::array({Value::integer(0), Value::str(editor_.last_message)})});
      events.push_back(Value::array({
          Value::str("msg_show"),
          Value::array({Value::str(""), std::move(chunks), Value::boolean(false)}),
      }));
    }
    else
    {
      events.push_back(Value::array({Value::str("msg_clear"), Value::array()}));
    }
  }

  // Externalized tabline / open buffer strip (ext_tabline).
  if (client->ext_tabline)
  {
    std::vector<std::string> cur_names;
    cur_names.reserve(editor_.buffers.size());
    for (const auto &b : editor_.buffers)
    {
      cur_names.push_back(
          b.filepath.empty() ? "[No Name]" : std::filesystem::path(b.filepath).filename().string());
    }
    const int cur_buf_id = editor_.current_buffer + 1;
    if (resized || cur_buf_id != client->last_tab_cur || cur_names != client->last_tab_names)
    {
      Value tabs = Value::array();
      Value tab0 = Value::object();
      tab0.map_set("tab", Value::integer(1));
      tab0.map_set("name", Value::str(client->last_title.empty() ? "jot" : client->last_title));
      tabs.arr.push_back(std::move(tab0));

      Value bufs = Value::array();
      for (size_t i = 0; i < cur_names.size(); i++)
      {
        Value bm = Value::object();
        bm.map_set("buffer", Value::integer(static_cast<int64_t>(i + 1)));
        bm.map_set("name", Value::str(cur_names[i]));
        bufs.arr.push_back(std::move(bm));
      }
      events.push_back(Value::array({
          Value::str("tabline_update"),
          Value::array({
              Value::integer(1),
              std::move(tabs),
              Value::integer(cur_buf_id),
              std::move(bufs),
          }),
      }));
      client->last_tab_cur = cur_buf_id;
      client->last_tab_names = std::move(cur_names);
    }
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

// ---------------------------------------------------------------------------
// RpcOutboundClient: async MessagePack-RPC client on Editor::event_loop_
// ---------------------------------------------------------------------------

struct RpcOutboundClient::Impl
{
  uv_stream_t *stream = nullptr;
  uv_connect_t *connect_req = nullptr;
  bool connected = false;
  bool closed = false;
  uint64_t next_id = 1;
  std::vector<uint8_t> rx_buf;
  std::vector<Value> queued_out;
  std::unordered_map<uint64_t, RpcOutboundClient::ResponseCallback> pending;
  RpcOutboundClient::NotificationCallback on_notification;
};

RpcOutboundClient::RpcOutboundClient(Editor &editor)
    : editor_(editor), impl_(std::make_unique<Impl>())
{
}

RpcOutboundClient::~RpcOutboundClient()
{
  close();
}

bool RpcOutboundClient::is_connected() const
{
  return impl_ && impl_->connected && !impl_->closed;
}

void RpcOutboundClient::set_notification_handler(NotificationCallback cb)
{
  if (impl_)
  {
    impl_->on_notification = std::move(cb);
  }
}

bool RpcOutboundClient::connect(const std::string &address)
{
  if (!impl_ || impl_->closed || address.empty())
    return false;
  uv_loop_t *loop = editor_.event_loop_.raw_loop();
  if (!loop)
    return false;
  address_ = address;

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
    tcp->data = this;
    impl_->stream = reinterpret_cast<uv_stream_t *>(tcp);
    impl_->connect_req = new uv_connect_t{};
    impl_->connect_req->data = this;
    const int rc = uv_tcp_connect(
        impl_->connect_req,
        tcp,
        reinterpret_cast<const struct sockaddr *>(&addr4),
        [](uv_connect_t *req, int status)
        {
          auto *self = static_cast<RpcOutboundClient *>(req->data);
          delete req;
          if (self && self->impl_)
          {
            self->impl_->connect_req = nullptr;
            self->on_connected(status);
          }
        });
    if (rc != 0)
    {
      delete impl_->connect_req;
      impl_->connect_req = nullptr;
      close();
      return false;
    }
    return true;
  }

  auto *pipe = new uv_pipe_t{};
  if (uv_pipe_init(loop, pipe, 0) != 0)
  {
    delete pipe;
    return false;
  }
  pipe->data = this;
  impl_->stream = reinterpret_cast<uv_stream_t *>(pipe);
  impl_->connect_req = new uv_connect_t{};
  impl_->connect_req->data = this;
  uv_pipe_connect(
      impl_->connect_req,
      pipe,
      address.c_str(),
      [](uv_connect_t *req, int status)
      {
        auto *self = static_cast<RpcOutboundClient *>(req->data);
        delete req;
        if (self && self->impl_)
        {
          self->impl_->connect_req = nullptr;
          self->on_connected(status);
        }
      });
  return true;
}

void RpcOutboundClient::on_connected(int status)
{
  if (!impl_ || impl_->closed)
    return;
  if (status < 0)
  {
    close();
    return;
  }
  impl_->connected = true;
  uv_read_start(
      impl_->stream,
      alloc_read_buf,
      [](uv_stream_t *s, ssize_t nread, const uv_buf_t *buf)
      {
        auto *self = static_cast<RpcOutboundClient *>(s->data);
        if (nread > 0 && self && self->impl_ && !self->impl_->closed)
        {
          self->on_bytes(reinterpret_cast<const uint8_t *>(buf->base), static_cast<size_t>(nread));
        }
        delete[] buf->base;
        if (nread < 0 && self)
        {
          self->close();
        }
      });
  flush_queued();
}

void RpcOutboundClient::send_raw(const Value &value)
{
  if (!impl_ || impl_->closed || !impl_->stream)
    return;
  if (!impl_->connected)
  {
    impl_->queued_out.push_back(value);
    return;
  }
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
  if (uv_write(&wr->req, impl_->stream, &wr->buf, 1, on_write_done) != 0)
  {
    delete wr;
  }
}

void RpcOutboundClient::flush_queued()
{
  if (!impl_ || !impl_->connected)
    return;
  auto q = std::move(impl_->queued_out);
  impl_->queued_out.clear();
  for (const auto &v : q)
  {
    send_raw(v);
  }
}

bool RpcOutboundClient::request(const std::string &method,
                                const std::vector<Value> &params,
                                ResponseCallback cb)
{
  if (!impl_ || impl_->closed || !impl_->stream)
    return false;
  const uint64_t mid = impl_->next_id++;
  impl_->pending[mid] = std::move(cb);
  send_raw(Value::array(
      {Value::uinteger(0), Value::uinteger(mid), Value::str(method), Value::array(params)}));
  return true;
}

bool RpcOutboundClient::notify(const std::string &method, const std::vector<Value> &params)
{
  if (!impl_ || impl_->closed || !impl_->stream)
    return false;
  send_raw(Value::array({Value::uinteger(2), Value::str(method), Value::array(params)}));
  return true;
}

void RpcOutboundClient::on_bytes(const uint8_t *data, size_t len)
{
  if (!impl_ || impl_->closed)
    return;
  impl_->rx_buf.insert(impl_->rx_buf.end(), data, data + len);
  while (impl_ && !impl_->closed && !impl_->rx_buf.empty())
  {
    size_t consumed = 0;
    Value frame;
    const DecodeStatus st =
        jot_msgpack::decode_one(impl_->rx_buf.data(), impl_->rx_buf.size(), consumed, frame);
    if (st == DecodeStatus::Incomplete)
      break;
    if (st == DecodeStatus::Error)
    {
      close();
      return;
    }
    impl_->rx_buf.erase(impl_->rx_buf.begin(), impl_->rx_buf.begin() + (ptrdiff_t)consumed);
    if (!frame.is_array() || frame.arr.size() < 3)
      continue;
    const int64_t t = frame.arr[0].as_int(-1);
    if (t == 1 && frame.arr.size() >= 4)
    {
      const uint64_t mid = frame.arr[1].as_uint(0);
      auto it = impl_->pending.find(mid);
      if (it != impl_->pending.end())
      {
        auto cb = std::move(it->second);
        impl_->pending.erase(it);
        if (cb)
          cb(frame.arr[2], frame.arr[3]);
      }
    }
    else if (t == 2 && impl_->on_notification)
    {
      const std::string method = frame.arr[1].as_str();
      const std::vector<Value> params =
          frame.arr[2].is_array() ? frame.arr[2].arr : std::vector<Value>{};
      impl_->on_notification(method, params);
    }
  }
}

void RpcOutboundClient::close()
{
  if (!impl_ || impl_->closed)
    return;
  impl_->closed = true;
  impl_->connected = false;
  if (impl_->connect_req)
  {
    impl_->connect_req->data = nullptr;
    impl_->connect_req = nullptr;
  }
  auto pending = std::move(impl_->pending);
  impl_->pending.clear();
  for (auto &kv : pending)
  {
    if (kv.second)
      kv.second(Value::str("connection closed"), Value::nil());
  }
  if (impl_->stream)
  {
    uv_read_stop(impl_->stream);
    impl_->stream->data = nullptr;
    if (!uv_is_closing(reinterpret_cast<uv_handle_t *>(impl_->stream)))
    {
      uv_close(reinterpret_cast<uv_handle_t *>(impl_->stream), on_close_free_handle);
    }
    impl_->stream = nullptr;
  }
}
