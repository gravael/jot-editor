// Command palette layout, view emission, and terminal-cursor placement.
//
// Compact, minimal centered modal:
//   - Top border: title
//   - Input row: `: <query>` + subtle `N/M` counter
//   - Tab row: `All  File  Edit  Git  LSP  View  Plugin`
//   - One single divider line
//   - Clean single-column command list (`▸ label   description`)
//   - Clean bottom border
#include "core/editor.h"
#include "lua/api/api.h"
#include "ui/components.h"
#include "ui/text.h"

#include <algorithm>
#include <string>
#include <vector>

namespace
{
  const std::vector<std::string> &palette_tab_names()
  {
    static const std::vector<std::string> names = {
        "All", "File", "Edit", "Git", "LSP", "View", "Plugin"};
    return names;
  }
} // namespace

CommandPaletteLayout Editor::build_command_palette_layout()
{
  CommandPaletteLayout layout;
  if (!ui)
  {
    return layout;
  }
  const int screen_w = std::max(20, ui->get_render_width());
  const int screen_h = std::max(8, ui->get_height());
  layout.screen_w = screen_w;
  layout.screen_h = screen_h;

  // Compact centered modal: uncluttered and fast to scan.
  const int max_w = std::max(20, screen_w - 4);
  const int target_w = std::clamp(screen_w * 64 / 100, std::min(max_w, 52), std::min(max_w, 78));
  const int max_h = std::max(7, screen_h - 4);
  const int target_h = std::clamp(screen_h * 56 / 100, std::min(max_h, 11), std::min(max_h, 17));

  layout.w = std::min(target_w, max_w);
  layout.h = std::min(target_h, max_h);
  layout.x = std::max(0, (screen_w - layout.w) / 2);
  layout.y = std::max(1, (screen_h - layout.h) / 4);
  if (layout.y + layout.h > screen_h)
  {
    layout.y = std::max(0, screen_h - layout.h);
  }

  const int inner_x = layout.x + 1;
  const int inner_w = std::max(1, layout.w - 2);
  const int inner_h = std::max(1, layout.h - 2);

  // Interior vertical layout (minimal chrome):
  //   0: input row (` : <query>`)
  //   1: category tab strip (omitted only if inner_h < 5)
  //   2: single separator line
  //   3..end: clean single-column command list
  layout.prompt_y = layout.y + 1;
  layout.input_x = inner_x + 2; // after " :"
  layout.footer_y = layout.y + layout.h - 1;
  layout.detail_y = -1;

  const bool show_tabs = (inner_h >= 5);
  int cur_y = layout.prompt_y + 1;
  if (show_tabs)
  {
    layout.tab_y = cur_y;
    cur_y += 2; // tab row + single divider below it
  }
  else
  {
    layout.tab_y = -1;
    cur_y += 1; // single divider below input
  }

  const int bottom_inner = layout.y + layout.h - 2;
  layout.grid_x = inner_x;
  layout.grid_y = cur_y;
  layout.grid_cols = 1;
  layout.grid_col_w = inner_w;
  layout.result_count = static_cast<int>(command_palette_results.size());
  layout.rows_per_col = layout.result_count;
  layout.grid_rows = std::max(1, bottom_inner - layout.grid_y + 1);

  layout.active_tab = command_palette_tab;
  layout.arg_mode = command_palette_arg_mode;
  layout.arg_cmd = command_palette_arg_cmd;
  layout.total_count = command_palette_total_count;
  layout.tab_names = palette_tab_names();
  layout.tab_counts = command_palette_tab_counts;
  if (layout.tab_counts.size() < layout.tab_names.size())
  {
    layout.tab_counts.resize(layout.tab_names.size(), 0);
  }
  layout.tab_spans.clear();
  if (show_tabs && !layout.arg_mode)
  {
    int tx = inner_x + 1;
    for (size_t i = 0; i < layout.tab_names.size(); i++)
    {
      const std::string pill = " " + layout.tab_names[i] + " ";
      const int pw = ui_cell_count(pill);
      if (tx + pw > inner_x + inner_w)
      {
        break;
      }
      layout.tab_spans.push_back({tx, tx + pw});
      tx += pw + 1;
    }
  }

  // Follow-window scroll for the single-column list.
  if (layout.result_count > 0 && layout.grid_rows > 0)
  {
    const int sel = std::clamp(command_palette_selected, 0, layout.result_count - 1);
    int first = std::clamp(command_palette_scroll, 0, std::max(0, layout.result_count - 1));
    if (sel < first)
    {
      first = sel;
    }
    else if (sel >= first + layout.grid_rows)
    {
      first = sel - layout.grid_rows + 1;
    }
    first = std::clamp(first, 0, std::max(0, layout.result_count - layout.grid_rows));
    command_palette_scroll = first;
    layout.grid_first_row = first;
  }
  else
  {
    command_palette_scroll = 0;
    layout.grid_first_row = 0;
  }

  return layout;
}

void Editor::render_command_palette()
{
  if (!show_command_palette)
  {
    return;
  }

  const CommandPaletteLayout layout = build_command_palette_layout();
  PaletteView view;
  view.query = command_palette_query;
  view.cursor =
      std::clamp(command_palette_cursor, 0, static_cast<int>(command_palette_query.size()));
  view.selected = command_palette_selected;
  view.active_tab = layout.active_tab;
  view.arg_mode = layout.arg_mode;
  view.tab_cycling = command_palette_theme_mode;
  view.arg_cmd = layout.arg_cmd;
  view.total_count = layout.total_count;
  view.tab_names = layout.tab_names;
  view.tab_counts = layout.tab_counts;
  view.x = layout.x;
  view.y = layout.y;
  view.w = layout.w;
  view.h = layout.h;
  view.screen_w = layout.screen_w;
  view.screen_h = layout.screen_h;
  view.prompt_y = layout.prompt_y;
  view.input_x = layout.input_x;
  view.tab_y = layout.tab_y;
  view.detail_y = layout.detail_y;
  view.footer_y = layout.footer_y;
  view.grid_x = layout.grid_x;
  view.grid_y = layout.grid_y;
  view.grid_cols = layout.grid_cols;
  view.grid_col_w = layout.grid_col_w;
  view.grid_rows = layout.grid_rows;
  view.grid_first_row = layout.grid_first_row;
  view.rows_per_col = layout.rows_per_col;
  view.help_for = -1;
  view.results.reserve(command_palette_results.size());
  for (const auto &r : command_palette_results)
  {
    PaletteItemView item;
    item.label = r.label;
    item.category = r.category;
    item.detail = r.detail;
    item.help = r.help;
    item.aliases = r.aliases;
    item.args = r.args;
    item.match = r.match;
    view.results.push_back(std::move(item));
  }
  lua_api->emit_command_palette(view);
}

void Editor::place_command_palette_cursor()
{
  if (!show_command_palette)
  {
    return;
  }
  const CommandPaletteLayout layout = build_command_palette_layout();
  std::string display = command_palette_query;
  int cursor_off =
      std::clamp(command_palette_cursor, 0, static_cast<int>(command_palette_query.size()));
  if (!display.empty() && display[0] == ':')
  {
    display.erase(0, 1);
    cursor_off = std::max(0, cursor_off - 1);
  }
  const int max_input = std::max(1, (layout.x + layout.w - 2) - layout.input_x);
  const std::string before =
      ui_truncate_cells(display.substr(0, static_cast<size_t>(cursor_off)), max_input);
  ui->set_cursor(layout.input_x + ui_cell_count(before), layout.prompt_y);
}
