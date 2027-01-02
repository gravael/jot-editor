#ifndef JOT_CORE_RPC_SERVER_H
#define JOT_CORE_RPC_SERVER_H

#include "base/msgpack.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

class Editor;

// MessagePack-RPC server (Neovim-style wire protocol):
//   Request:      [0, msgid, method, params]
//   Response:     [1, msgid, error, result]
//   Notification: [2, method, params]
//
// Runs directly on Editor::event_loop_ (libuv) with zero extra threads:
//   - start_stdio()         for `jot --embed` (stdin/stdout pipes)
//   - start_listen(addr)    for `jot --listen <unix-path | host:port>`
class RpcServer
{
public:
  using ResponseCallback =
      std::function<void(const jot_msgpack::Value &error, const jot_msgpack::Value &result)>;

  explicit RpcServer(Editor &editor);
  ~RpcServer();

  RpcServer(const RpcServer &) = delete;
  RpcServer &operator=(const RpcServer &) = delete;

  bool start_stdio();
  bool start_listen(const std::string &address);
  void shutdown();

  // Pushes cell-diffed `redraw` notifications to every attached UI client.
  void notify_frame_rendered();

  // Bumps buffer changedtick and pushes `jot_buf_lines_event` to attached clients.
  void notify_buf_changed(int buf_idx);

  // Broadcasts `[2, method, params]` to all connected clients.
  void broadcast_notification(const std::string &method,
                              const std::vector<jot_msgpack::Value> &params);

  // Publishes `[2, event, params]` only to clients subscribed via `jot_subscribe(event)`.
  void publish_event(const std::string &event,
                     const std::vector<jot_msgpack::Value> &params);

  // Bidirectional server -> client RPC request `[0, msgid, method, params]`.
  bool request_client(uint64_t chan_id,
                      const std::string &method,
                      const std::vector<jot_msgpack::Value> &params,
                      ResponseCallback cb);

  jot_msgpack::Value list_channels_value() const;

  const std::string &address() const { return address_; }
  size_t client_count() const;
  bool has_ui_clients() const;
  bool active() const { return active_; }

private:
  struct Client;
  struct Impl;

  void accept_stream_client(void *stream_ptr, const std::string &stream_kind, bool is_stdio);
  void on_client_bytes(Client *client, const uint8_t *data, size_t len);
  void close_client(Client *client);
  void handle_frame(Client *client, const jot_msgpack::Value &frame);
  jot_msgpack::Value dispatch_method(Client *client,
                                     const std::string &method,
                                     const std::vector<jot_msgpack::Value> &params,
                                     std::string &error_out);
  void send_value(Client *client, const jot_msgpack::Value &value);
  void push_ui_redraw(Client *client, bool force_full);
  jot_msgpack::Value channel_info_value(const Client &client) const;

  Editor &editor_;
  std::unique_ptr<Impl> impl_;
  std::string address_;
  std::string unix_socket_path_;
  bool active_ = false;
  bool shutting_down_ = false;
};

// Outbound MessagePack-RPC client on Editor::event_loop_ (backs `jot.rpc.connect`).
class RpcOutboundClient
{
public:
  using ResponseCallback =
      std::function<void(const jot_msgpack::Value &error, const jot_msgpack::Value &result)>;
  using NotificationCallback =
      std::function<void(const std::string &method, const std::vector<jot_msgpack::Value> &params)>;

  explicit RpcOutboundClient(Editor &editor);
  ~RpcOutboundClient();

  RpcOutboundClient(const RpcOutboundClient &) = delete;
  RpcOutboundClient &operator=(const RpcOutboundClient &) = delete;

  bool connect(const std::string &address);
  void close();
  bool is_connected() const;
  const std::string &address() const { return address_; }

  bool request(const std::string &method,
               const std::vector<jot_msgpack::Value> &params,
               ResponseCallback cb);
  bool notify(const std::string &method, const std::vector<jot_msgpack::Value> &params);
  void set_notification_handler(NotificationCallback cb);

private:
  struct Impl;
  void on_connected(int status);
  void on_bytes(const uint8_t *data, size_t len);
  void send_raw(const jot_msgpack::Value &value);
  void flush_queued();

  Editor &editor_;
  std::unique_ptr<Impl> impl_;
  std::string address_;
};

#endif
