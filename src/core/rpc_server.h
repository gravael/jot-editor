#ifndef JOT_CORE_RPC_SERVER_H
#define JOT_CORE_RPC_SERVER_H

#include "base/msgpack.h"

#include <cstdint>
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
  explicit RpcServer(Editor &editor);
  ~RpcServer();

  RpcServer(const RpcServer &) = delete;
  RpcServer &operator=(const RpcServer &) = delete;

  bool start_stdio();
  bool start_listen(const std::string &address);
  void shutdown();

  // Pushes cell-diffed `redraw` notifications to every attached UI client.
  void notify_frame_rendered();

  // Broadcasts a MessagePack-RPC notification `[2, method, params]` to all clients.
  void broadcast_notification(const std::string &method,
                              const std::vector<jot_msgpack::Value> &params);

  const std::string &address() const { return address_; }
  size_t client_count() const;
  bool has_ui_clients() const;
  bool active() const { return active_; }

private:
  struct Client;
  struct Impl;

  void accept_stream_client(void *stream_ptr, bool is_stdio);
  void on_client_bytes(Client *client, const uint8_t *data, size_t len);
  void close_client(Client *client);
  void handle_frame(Client *client, const jot_msgpack::Value &frame);
  jot_msgpack::Value dispatch_method(Client *client,
                                     const std::string &method,
                                     const std::vector<jot_msgpack::Value> &params,
                                     std::string &error_out);
  void send_value(Client *client, const jot_msgpack::Value &value);
  void push_ui_redraw(Client *client, bool force_full);

  Editor &editor_;
  std::unique_ptr<Impl> impl_;
  std::string address_;
  std::string unix_socket_path_;
  bool active_ = false;
  bool shutting_down_ = false;
};

#endif
