#ifndef JOT_STATE_ENGINE_STATE_H
#define JOT_STATE_ENGINE_STATE_H

#include "base/event_loop.h"       // EventLoop
#include "base/task_queue.h"       // TaskQueue
#include "config.h"                // Config
#include "dap/debugger.h" // DebuggerSessionState, DebuggerBreakpoint, DebuggerSessionConfig
#include "core/tasks.h"    // TerminalTask
#include "imageviewer.h"           // ImageViewer
#include "syntax/manager.h"        // TreeSitterManager
#include "syntax_highlighter.h"    // SyntaxHighlighter
#include "terminal.h"              // Terminal
#include "terminal/integrated.h"   // IntegratedTerminal
#include "ui.h"                    // UI

#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

// Rolling render timing ring buffer for jot.process.stats().
struct FramePerfTracker
{
  static constexpr size_t kHistory = 64;
  std::chrono::steady_clock::time_point started_at = std::chrono::steady_clock::now();
  uint32_t frame_us[kHistory]{};
  size_t frame_cursor = 0;
  size_t frame_samples = 0;
  uint64_t total_frames = 0;
  uint32_t last_frame_us = 0;
  int64_t fps_window_start_ms = 0;
  uint32_t fps_window_frames = 0;
  double last_fps = 0.0;
};

class DebuggerClient;
class EditorHostAPI;
class LuaAPI;
class RpcServer;

// The long-lived subsystem objects the editor drives: the syntax highlighter,
// the config overlay, the image viewer, the integrated terminals and their
// task list, the debugger sessions and their breakpoints, the tree-sitter
// manager, the event loop and its task queue, the UI backend (terminal or GUI)
// and the Lua host. Also the flag that says the main loop is running.
//
// Split out of editor_state.h (which is now the umbrella over src/core/);
// the members and their comments moved verbatim.
struct EngineState
{
  bool running = false;

  SyntaxHighlighter highlighter;
  Config config;
  ImageViewer image_viewer;

  Terminal terminal;
  std::vector<std::unique_ptr<IntegratedTerminal>> integrated_terminals;
  int current_integrated_terminal = 0;
  // The floating terminal (Alt+Shift+T, :termfloat): its own shell, shown as a
  // box over the pane area instead of in the bottom dock. Null until opened;
  // hiding it (Esc) keeps the process alive for the next toggle.
  std::unique_ptr<IntegratedTerminal> floating_terminal;
  std::vector<TerminalTask> terminal_tasks;
  std::string last_terminal_task_name;

  std::vector<std::unique_ptr<DebuggerClient>> debugger_sessions;
  int current_debugger_session = 0;
  std::vector<DebuggerSessionState> debugger_session_state;
  std::map<std::string, std::vector<DebuggerBreakpoint>> debugger_breakpoints;
  std::vector<DebuggerSessionConfig> debugger_configs;
  bool debugger_breakpoint_hover_visible = false;
  int debugger_breakpoint_hover_pane = 0;
  int debugger_breakpoint_hover_buffer = 0;
  int debugger_breakpoint_hover_line = 0;

  TreeSitterManager ts_manager_;

  EventLoop event_loop_;
  std::unique_ptr<TaskQueue> task_queue_;

  UI *ui = nullptr;

  LuaAPI *lua_api;
  std::unique_ptr<EditorHostAPI> host_api;
  std::unique_ptr<RpcServer> rpc_server;
  bool rpc_stdio_pending = false;
  std::string rpc_listen_pending;

  FramePerfTracker frame_perf;
};

#endif
