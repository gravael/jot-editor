#include "base/string_util.h"
#include "core/editor.h"
#include "lua/api/api.h"

#include <algorithm>
#include <string_view>

namespace
{
  std::string clip(std::string_view text, int width)
  {
    if (width <= 0)
    {
      return "";
    }
    if ((int)text.size() <= width)
    {
      return std::string(text);
    }
    if (width <= 2)
    {
      return std::string(text.substr(0, (size_t)width));
    }
    return std::string(text.substr(0, (size_t)(width - 2))) + "..";
  }
} // namespace

void Editor::render_debugger_panel()
{
  if (!show_right_panel || active_right_panel_tab != RIGHT_PANEL_DEBUG || !ui)
  {
    return;
  }
  int panel_w = effective_right_panel_width();
  if (panel_w <= 0)
  {
    return;
  }
  int panel_x = std::max(0, ui->get_render_width() - panel_w);
  int panel_y = side_column_top();
  int panel_h = std::max(1, ui->get_height() - status_height - panel_y);
  SidePanelView view;
  view.mode = "debugger";
  view.x = panel_x;
  view.y = panel_y;
  view.w = panel_w;
  view.h = panel_h;
  view.title = " Debug ";
  build_right_panel_tab_strip_view(view);

  int tab_x = panel_x + 1;
  for (int i = 0; i < (int)debugger_session_state.size(); i++)
  {
    const auto &state = debugger_session_state[i];
    std::string status = state.stopped ? " paused" : (state.running ? " run" : " done");
    std::string label = " " + state.name + status + " ";
    if (tab_x + (int)label.size() >= panel_x + panel_w - 1)
    {
      break;
    }
    bool active = i == current_debugger_session;
    view.tabs.push_back({label, active});
    tab_x += (int)label.size() + 1;
  }

  // No bottom border row to reserve: the panel's last row is content, and the
  // error line below writes into it rather than over a rule (see pane_edges.h).
  int content_h = std::max(1, panel_h - 3);
  int content_w = std::max(1, panel_w - 2);

  if (debugger_sessions.empty() || debugger_session_state.empty() || current_debugger_session < 0
      || current_debugger_session >= (int)debugger_session_state.size())
  {
    std::vector<std::string> lines = {"No debug session",
                                      "",
                                      ":debug <program> [args]",
                                      ":debugconfig <name>",
                                      ":debugattach <pid>",
                                      "",
                                      "Breakpoints: click gutter (F9 at cursor)",
                                      "Keys: F5 cont  F6 thr  F7/F8 frame  F10 over  F11 in"};
    int row = 0;
    for (const auto &line : lines)
    {
      if (row >= content_h)
      {
        break;
      }
      int fg = row == 0 ? theme.fg_status_info : theme.fg_comment;
      SidePanelRowView r;
      r.text = clip(line, content_w);
      r.fg = fg;
      r.bg = theme.bg_terminal;
      r.bold = row == 0;
      r.kind = row == 0 ? "empty" : "";
      view.rows.push_back(std::move(r));
      row++;
    }
    if (!debugger_configs.empty() && row + 1 < content_h)
    {
      SidePanelRowView r;
      r.text = "Configs";
      r.fg = theme.fg_status_info;
      r.bg = theme.bg_terminal;
      r.bold = true;
      r.kind = "section";
      view.rows.push_back(std::move(r));
      row++;
      for (const auto &cfg : debugger_configs)
      {
        if (row >= content_h)
        {
          break;
        }
        SidePanelRowView rc;
        rc.text = clip("  " + cfg.name, content_w);
        rc.fg = theme.fg_terminal;
        rc.bg = theme.bg_terminal;
        rc.kind = "config";
        view.rows.push_back(std::move(rc));
        row++;
      }
    }
    lua_api->emit_side_panel(view);
    return;
  }


  // Non-const: the render clamps output_scroll against the visible window.
  auto &state = debugger_session_state[current_debugger_session];
  view.header = state.adapter + "  " + state.program;
  {
    SidePanelRowView r;
    r.text = "Threads / Stack";
    r.fg = theme.fg_status_info;
    r.bg = theme.bg_terminal;
    r.bold = true;
    r.kind = "section";
    view.rows.push_back(std::move(r));
  }

  int row = 1;
  for (const auto &thread : state.threads)
  {
    if (row >= content_h)
    {
      break;
    }
    std::string prefix = thread.id == state.active_thread_id ? "> " : "  ";
    {
      SidePanelRowView r;
      r.text = clip(prefix + "T" + std::to_string(thread.id) + " " + thread.name, content_w);
      r.fg = theme.fg_terminal;
      r.bg = theme.bg_terminal;
      r.bold = thread.id == state.active_thread_id;
      r.kind = thread.id == state.active_thread_id ? "thread_active" : "thread";
      view.rows.push_back(std::move(r));
    }
    row++;
    for (const auto &frame : thread.frames)
    {
      if (row >= content_h)
      {
        break;
      }
      const bool active_frame = frame.id == state.active_frame_id;
      std::string loc = frame.filepath.empty()
                            ? frame.name
                            : get_filename(frame.filepath) + ":" + std::to_string(frame.line + 1);
      {
        SidePanelRowView r;
        r.text = clip("  #" + loc, content_w);
        r.fg = active_frame ? theme.fg_terminal : theme.fg_comment;
        r.bg = theme.bg_terminal;
        r.bold = active_frame;
        r.kind = active_frame ? "frame_active" : "frame";
        view.rows.push_back(std::move(r));
      }
      row++;
    }
  }

  if (row < content_h)
  {
    row++;
  }
  if (row < content_h)
  {
    {
      SidePanelRowView r;
      r.text = "Variables";
      r.fg = theme.fg_status_info;
      r.bg = theme.bg_terminal;
      r.bold = true;
      r.kind = "section";
      view.rows.push_back(std::move(r));
    }
    row++;
  }
  for (const auto &var : state.variables)
  {
    if (row >= content_h)
    {
      break;
    }
    std::string text = var.name + " = " + var.value;
    if (!var.type.empty())
    {
      text += " : " + var.type;
    }
    {
      SidePanelRowView r;
      r.text = clip(text, content_w);
      r.fg = theme.fg_terminal;
      r.bg = theme.bg_terminal;
      r.kind = "var";
      view.rows.push_back(std::move(r));
    }
    row++;
  }

  if (row < content_h)
  {
    row++;
  }
  if (row < content_h)
  {
    {
      SidePanelRowView r;
      r.text = "Memory";
      r.fg = theme.fg_status_info;
      r.bg = theme.bg_terminal;
      r.bold = true;
      r.kind = "section";
      view.rows.push_back(std::move(r));
    }
    row++;
  }
  for (const auto &mem : state.memory_rows)
  {
    if (row >= content_h)
    {
      break;
    }
    {
      SidePanelRowView r;
      r.text = clip(mem.address + "  " + mem.bytes + "  " + mem.ascii, content_w);
      r.fg = theme.fg_terminal;
      r.bg = theme.bg_terminal;
      r.kind = "memory";
      view.rows.push_back(std::move(r));
    }
    row++;
  }

  if (row < content_h)
  {
    row++;
  }
  if (row < content_h)
  {
    {
      SidePanelRowView r;
      r.text = "Disassembly / Output";
      r.fg = theme.fg_status_info;
      r.bg = theme.bg_terminal;
      r.bold = true;
      r.kind = "section";
      view.rows.push_back(std::move(r));
    }
    row++;
  }
  for (const auto &inst : state.instructions)
  {
    if (row >= content_h)
    {
      break;
    }
    const std::string text = clip(inst.address + "  " + inst.instruction, content_w);
    SidePanelRowView r;
    r.text = text;
    r.fg = theme.fg_terminal;
    r.bg = theme.bg_terminal;
    r.kind = "instruction";
    view.rows.push_back(std::move(r));
    row++;
  }

  if (row < content_h)
  {
    // Output history window: `output_scroll` counts lines back from the end, 0
    // newest, and the wheel / Ctrl+PageUp/Down move it. Only the rows on screen
    // are cut out, so a long log is not rebuilt line by line every frame.
    const int visible = content_h - row;
    const int total = (int)string_util::line_count(state.output);
    const int max_scroll = std::max(0, total - visible);
    const int scroll = std::clamp(state.output_scroll, 0, max_scroll);
    state.output_scroll = scroll;
    for (std::string_view line :
         string_util::tail_lines(state.output, (size_t)visible, (size_t)scroll))
    {
      const std::string text = clip(line, content_w);
      SidePanelRowView r;
      r.text = text;
      r.fg = theme.fg_comment;
      r.bg = theme.bg_terminal;
      r.kind = "output";
      view.rows.push_back(std::move(r));
      row++;
    }
  }
  if (!state.last_error.empty())
  {
    view.error = clip(" " + state.last_error, panel_w - 2);
  }
  lua_api->emit_side_panel(view);
}
