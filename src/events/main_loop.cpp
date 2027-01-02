// The editor main loop: run(), the frame render step, and idle drain.
#include "base/signal_exit.h"
#include "core/editor.h"
#include "core/rpc_server.h"
#include "lua/api/api.h"
#include <cstdlib>
#include <exception>

namespace
{
  // The terminal a terminate handler has to put back. Until run() sets it, a
  // throw has nothing to restore and only aborts.
  Terminal *g_terminate_terminal = nullptr;

  // An uncaught exception in a callback (an allocation failure in a background
  // scan, a filesystem error out of a timer) used to take the editor down with
  // the terminal still in raw mode and mouse reporting still on: the shell then
  // printed a mouse report as text on every move, which reads as a broken
  // terminal. Restoring it first leaves the session usable after the abort.
  void restore_terminal_on_terminate()
  {
    Terminal *terminal = g_terminate_terminal;
    g_terminate_terminal = nullptr;
    if (terminal)
    {
      terminal->cleanup();
    }
    std::abort();
  }
} // namespace

void Editor::render_frame()
{
#ifdef _WIN32
  constexpr int kMaxDrainPerFrame = 64;
  // Same resize coalescing as the POSIX stdin watcher: the console can deliver
  // several size changes per drain and only the last one matters.
  bool resize_pending = false;
  int resize_w = 0;
  int resize_h = 0;
  for (int drained = 0; drained < kMaxDrainPerFrame; drained++)
  {
    Event ev = terminal.poll_event();
    if (ev.type == EVENT_REDRAW)
    {
      break;
    }
    if (ev.type == EVENT_RESIZE)
    {
      resize_pending = true;
      resize_w = ev.resize.width;
      resize_h = ev.resize.height;
      continue;
    }
    handle_terminal_event(ev);
  }
  if (resize_pending)
  {
    apply_resize(resize_w, resize_h);
  }
#endif
  // Terminal size is authoritative in terminal mode. In GUI mode the SDL
  // window (polled by the GUI pump, including its defensive re-sync) owns
  // the grid, so the hosting terminal's SIGWINCH must not resize it.
  if (!gui_mode && !headless_mode)
  {
    const Event rsz = terminal.check_resize_event();
    if (rsz.type == EVENT_RESIZE)
    {
      apply_resize(rsz.resize.width, rsz.resize.height);
    }
  }
  // Deliver autocmds coalesced during this drain (BufChange, CursorMoved)
  // before the frame paints, so Lua handlers see the edits and their UI
  // effects land in the same frame.
  if (lua_api)
  {
    lua_api->flush_pending_autocmds();
  }
  // Smooth scrolling runs on the frame clock (neoscroll's line timer, sampled
  // per frame): advance the animation before the paint so this frame shows the
  // new viewport, and repaint while it is still moving.
  if (advance_smooth_scroll(std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::steady_clock::now().time_since_epoch())
                                .count()))
  {
    needs_redraw = true;
  }
  // The status line carries two labels that move on their own -- the local
  // clock and the session duration -- and nothing else on screen changes without
  // input. Asking before the paint is what puts a rolled-over label on the frame
  // it rolls over on; a label that would come out identical buys nothing, so an
  // idle editor still paints only when the caret needs a flush.
  // See status_time_due_soon in status_line.cpp.
  if (status_time_due_soon())
  {
    needs_redraw = true;
  }
  if (needs_redraw || ui->cursor_needs_flush())
  {
    render();
  }
  // The completion preview appears once the typing pauses, and the frame clock is
  // what reveals it: when the wait that withheld it is over, ask for the frame
  // that draws it. Deliberately after the paint above -- the frame bought here is
  // the next one, which is the first that can draw the preview. A wait that is
  // still running asks for nothing, so typing does not repaint at the frame rate.
  if (lsp_completion_preview_due_soon())
  {
    needs_redraw = true;
  }
  // The selected completion row has rested: ask its server for the full item.
  // Sent between frames, never from the painter.
  if (lsp_completion_docs_due_soon())
  {
    request_lsp_completion_docs();
  }
  // The occurrence highlight holds back while typing (word_highlight_delay_ms
  // past the buffer's last edit) and is revealed by the frame clock the same
  // way: when the hold ends, ask for the frame that draws it again.
  if (word_highlight_due_soon())
  {
    needs_redraw = true;
  }
}

void Editor::run()
{
  g_terminate_terminal = &terminal;
  std::set_terminate(restore_terminal_on_terminate);

  task_queue_ = std::make_unique<TaskQueue>(&event_loop_);

  // The workspace main() opens is opened before this queue exists, so its C++
  // definition scan is still waiting to start (see app/cpp_definitions.cpp).
  // Nothing else requests one at startup, so this is the first and last time
  // the deferred flag has to be looked at here.
  if (cpp_defs_scan_pending)
  {
    cpp_defs_scan_pending = false;
    request_cpp_definitions_scan(false);
  }
  if (web_index_scan_pending)
  {
    web_index_scan_pending = false;
    request_web_index_scan();
  }
  // The queue exists now, which is all WakaTime's cli check and its first
  // today-total fetch were waiting for (see sync_wakatime).
  sync_wakatime();

  event_loop_.prepare();

  if (rpc_stdio_pending || !rpc_listen_pending.empty())
  {
    rpc_server = std::make_unique<RpcServer>(*this);
    if (rpc_stdio_pending)
    {
      if (!rpc_server->start_stdio())
      {
        std::fprintf(stderr, "jot: failed to start MessagePack-RPC stdio transport\n");
        running = false;
        return;
      }
    }
    if (!rpc_listen_pending.empty())
    {
      if (!rpc_server->start_listen(rpc_listen_pending))
      {
        std::fprintf(stderr, "jot: failed to listen on %s\n", rpc_listen_pending.c_str());
        if (headless_mode)
        {
          running = false;
          return;
        }
      }
    }
  }

  // Re-probe terminal size immediately before the first frame. The size
  // may have changed between Editor construction and run() (e.g. if the
  // window was resized during Python init), or it may still be stuck at
  // the 80x24 fallback if no SIGWINCH has been delivered yet. If the size
  // actually changed, UI::resize() will invalidate (emitting one ESC[2J
  // and resetting last_grid). If it didn't change, we still need the
  // first frame to be a full redraw, which UI's full_redraw_pending flag
  // already covers (set in the constructor). Either way, we never call
  // ui->invalidate() here unconditionally - that would emit a second
  // ESC[2J and a second full-redraw pass on top of the resize path.
  if (!gui_mode && !headless_mode)
  {
    if (terminal.refresh_size())
    {
      ui->resize(terminal.get_width(), terminal.get_height());
      update_pane_layout();
    }
    terminal.enable_mouse_hover();
    terminal.enable_focus_reporting();
  }
  lsp_mouse_hover_enabled = true;

  needs_redraw = true;

#ifdef _WIN32
  // Windows consoles consume the Ctrl+S keystroke as the output-pause key
  // (the legacy "ExtendedEditKeys" Ctrl+S -> VK_PAUSE mapping): neither
  // Ctrl+S nor Ctrl+Shift+S (both emit control code 0x13) ever reaches the
  // application, so the save shortcut cannot fire there no matter what the
  // app does. Tell the user once which save paths actually work so they
  // stop hitting a frozen terminal. Classic conhost does not grab Ctrl+S
  // when the user has disabled ExtendedEditKeys, hence the WT_SESSION gate.
  {
    const char *wt = std::getenv("WT_SESSION");
    if (wt && wt[0])
    {
      set_message("Windows Terminal takes Ctrl+S (pause): save with :w or enable :autosave");
    }
  }
#endif

#ifndef _WIN32
  int stdin_fd = -1;
  int stdin_flags = 0;
  if (!gui_mode && !headless_mode)
  {
    stdin_fd = terminal.get_input_fd();

    stdin_flags = fcntl(stdin_fd, F_GETFL, 0);
    fcntl(stdin_fd, F_SETFL, stdin_flags | O_NONBLOCK);
  }
#endif

  // GUI frontend: SDL drives input through a high-frequency pump (input-
  // to-paint latency is a few ms; the vsync'd swap paces presentation).
#ifdef JOT_GUI
  if (gui_mode)
  {
    event_loop_.set_timer(4, true, [this] { pump_gui_events(); });
  }
#endif

  // JOT_SAFE_MODE disables every non-essential background timer so
  // we can isolate native crashes from periodic work.
  static int safe_mode_cached = -1;
  if (safe_mode_cached < 0)
  {
    const char *env = std::getenv("JOT_SAFE_MODE");
    safe_mode_cached = (env && env[0] && env[0] != '0') ? 1 : 0;
  }
  const bool safe_mode = safe_mode_cached == 1;

  // Wake the main loop directly when a background tree-sitter parse finishes,
  // avoiding any permanent polling timer.
  ts_manager_.set_async_parse_ready_callback(
      [this]
      {
        event_loop_.post(
            [this]
            {
              if (lua_api)
              {
                lua_api->tick_deferred_treesitter_parses();
              }
              if (needs_redraw || (ui && ui->cursor_needs_flush()))
              {
                render_frame();
              }
            });
      });

  const auto now_ms_fn = []() -> long long
  {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
  };

  const int render_ms = std::max(1, 1000 / std::max(1, render_fps));
  EventLoop::TimerId active_timer_id = 0;
  int active_timer_ms = 0;
  long long interactive_until_ms = 0;

  // Adaptive fast timer: runs at frame rate while animating or redrawing, at
  // 50ms during brief post-input holds (hover, diagnostics, completion preview,
  // word highlight, active compile output), and stops completely when idle.
  std::function<void()> ensure_active_timer;
  ensure_active_timer = [&]()
  {
    if (!running || signal_exit::requested())
    {
      if (active_timer_id != 0)
      {
        event_loop_.cancel_timer(active_timer_id);
        active_timer_id = 0;
        active_timer_ms = 0;
      }
      event_loop_.stop();
      return;
    }
    const long long now = now_ms_fn();
    const bool need_frame_rate =
        gui_mode || needs_redraw || (ui && ui->cursor_needs_flush()) || smooth_scroll_.active;
    const bool need_short_poll =
        !gui_mode && (now < interactive_until_ms || compile.running || compile.pid >= 0);
    const int wanted_ms = need_frame_rate ? render_ms : (need_short_poll ? 50 : 0);
    if (wanted_ms == active_timer_ms)
    {
      return;
    }
    if (active_timer_id != 0)
    {
      event_loop_.cancel_timer(active_timer_id);
      active_timer_id = 0;
      active_timer_ms = 0;
    }
    if (wanted_ms <= 0)
    {
      return;
    }
    active_timer_ms = wanted_ms;
    active_timer_id = event_loop_.set_timer(
        wanted_ms,
        true,
        [this, &ensure_active_timer, safe_mode]
        {
          if (!running || signal_exit::requested())
          {
            event_loop_.stop();
            return;
          }
          maybe_fire_lsp_mouse_hover();
          maybe_paint_held_lsp_diagnostics();
          if (!safe_mode && (compile.running || compile.pid >= 0))
          {
            poll_compile_job();
          }
          render_frame();
          if (!running || signal_exit::requested())
          {
            event_loop_.stop();
            return;
          }
          ensure_active_timer();
        });
  };

#ifndef _WIN32
  if (!gui_mode && !headless_mode)
  {
    event_loop_.watch_fd(stdin_fd,
                         true,
                         false,
                         [this, &now_ms_fn, &interactive_until_ms, &ensure_active_timer]
                         {
                           constexpr int kMaxDrainPerWake = 256;
                           int drained = 0;
                           bool resize_pending = false;
                           int resize_w = 0;
                           int resize_h = 0;
                           for (;;)
                           {
                             Event ev = terminal.read_event();
                             if (ev.type == EVENT_REDRAW)
                               break;
                             if (ev.type == EVENT_RESIZE)
                             {
                               resize_pending = true;
                               resize_w = ev.resize.width;
                               resize_h = ev.resize.height;
                             }
                             else
                             {
                               handle_terminal_event(ev);
                             }
                             if (++drained >= kMaxDrainPerWake)
                               break;
                           }
                           if (resize_pending)
                           {
                             apply_resize(resize_w, resize_h);
                           }
                           render_frame();
                           if (!running || signal_exit::requested())
                           {
                             event_loop_.stop();
                             return;
                           }
                           interactive_until_ms = now_ms_fn() + 500;
                           ensure_active_timer();
                         });
  }
#endif

  if (gui_mode)
  {
    event_loop_.set_timer(render_ms, true, [this] { render_frame(); });
  }
  else
  {
    // Paint the initial frame immediately before entering the idle wait.
    render_frame();
    ensure_active_timer();
  }

  if (!safe_mode && auto_save_enabled && auto_save_interval_ms > 0)
  {
    event_loop_.set_timer(auto_save_interval_ms,
                          true,
                          [this, &now_ms_fn]
                          {
                            last_auto_save_ms = now_ms_fn();
                            auto_save_modified_buffers();
                          });
  }

  // Coalesced 250ms housekeeping tick: keeps idle wakeups at 4/s instead of
  // stacking a dozen independent repeating timers.
  uint64_t idle_ticks = 0;
  EventLoop::TimerId idle_timer_id = event_loop_.set_timer(
      250,
      true,
      [this, &idle_ticks, &now_ms_fn, &ensure_active_timer, safe_mode]
      {
        ++idle_ticks;
        if (!running || signal_exit::requested())
        {
          event_loop_.stop();
          return;
        }

        maybe_fire_lsp_mouse_hover();
        maybe_paint_held_lsp_diagnostics();

        if (!safe_mode)
        {
          poll_lsp_clients();
          poll_compile_job();

          if ((idle_ticks % 2) == 0)
          {
            poll_debugger_sessions();
          }
          if ((idle_ticks % 3) == 0)
          {
            if (cpp_definitions_dirty_changed())
            {
              request_cpp_definitions_scan(false);
            }
          }
          if ((idle_ticks % 4) == 0)
          {
            poll_file_tree_changes();
            for (auto &term : integrated_terminals)
            {
              int fd = term ? term->get_master_fd() : -1;
              if (term && term->poll_output() && show_integrated_terminal)
                needs_redraw = true;
              if (term && fd >= 0 && term->get_master_fd() != fd)
                event_loop_.unwatch_fd(fd);
            }
            if (floating_terminal)
            {
              const int fd = floating_terminal->get_master_fd();
              if (floating_terminal->poll_output() && show_floating_terminal)
                needs_redraw = true;
              if (fd >= 0 && floating_terminal->get_master_fd() != fd)
                event_loop_.unwatch_fd(fd);
            }
            poll_tree_sitter_installs();
            poll_lsp_installs();
            discord.poll(now_ms_fn());
          }
          if ((idle_ticks % 6) == 0 && git_status_active())
          {
            refresh_git_status(false);
          }
        }

        if (!gui_mode)
        {
          render_frame();
          ensure_active_timer();
        }
        if (!running || signal_exit::requested())
        {
          event_loop_.stop();
        }
      });

  event_loop_.run();

  if (rpc_server)
  {
    rpc_server->shutdown();
  }

  if (active_timer_id != 0)
  {
    event_loop_.cancel_timer(active_timer_id);
  }
  event_loop_.cancel_timer(idle_timer_id);
  ts_manager_.set_async_parse_ready_callback(nullptr);

#ifndef _WIN32
  if (!gui_mode && !headless_mode)
  {
    fcntl(stdin_fd, F_SETFL, stdin_flags);
  }
#endif
}
