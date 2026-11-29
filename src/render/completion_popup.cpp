// The LSP completion popup overlay.
#include "bracket.h"
#include "column_utils.h"
#include "core/editor.h"
#include "lsp/matching.h"
#include "folding.h"
#include "lua/api/api.h"
#include "render/gutter.h"
#include "render/overlay_internal.h"
#include "text/completion_docs.h"
#include "ui/text.h"
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <sstream>

using namespace overlay_internal;

  std::string completion_kind_icon(int kind, bool use_nerd_icons)
  {
    if (!use_nerd_icons)
    {
      switch (kind)
      {
      case 2:
        return "[M] "; // Method
      case 3:
        return "[F] "; // Function
      case 4:
        return "[C] "; // Constructor
      case 5:
        return "[Fd] "; // Field
      case 6:
        return "[V] "; // Variable
      case 7:
        return "[Cl] "; // Class
      case 8:
        return "[I] "; // Interface
      case 9:
        return "[Mo] "; // Module
      case 10:
        return "[P] "; // Property
      case 12:
        return "[Val] "; // Value
      case 14:
        return "[K] "; // Keyword
      default:
        return "[?] ";
      }
    }

    switch (kind)
    {
    case 2:
      return "󰊕 "; // Method
    case 3:
      return "󰊕 "; // Function
    case 4:
      return " "; // Constructor
    case 5:
      return "󰇽 "; // Field
    case 6:
      return "󰀫 "; // Variable
    case 7:
      return "󰠱 "; // Class
    case 8:
      return " "; // Interface
    case 9:
      return " "; // Module
    case 10:
      return "󰜢 "; // Property
    case 12:
      return "󰎠 "; // Value
    case 14:
      return "󰌋 "; // Keyword
    default:
      return "󰘍 ";
    }
  }

  std::string completion_kind_name(int kind)
  {
    switch (kind)
    {
    case 2:
      return "method";
    case 3:
      return "function";
    case 4:
      return "ctor";
    case 5:
      return "field";
    case 6:
      return "variable";
    case 7:
      return "class";
    case 8:
      return "interface";
    case 9:
      return "module";
    case 10:
      return "property";
    case 12:
      return "value";
    case 14:
      return "keyword";
    default:
      return "symbol";
    }
  }

void Editor::render_lsp_completion()
{
  // The pointer hit-tests read this (handle_mouse_input / handle_mouse), so it
  // describes the frame that is being painted: cleared here, set below only
  // where the box really goes up. A frame that skips the popup -- nothing to
  // show, another pane's buffer, a caret that moved off the word -- must not
  // leave the last frame's rect behind, or the wheel would walk a list that is
  // not on screen and a click would land in a box that is not there.
  lsp_completion_box_x = -1;
  lsp_completion_box_y = -1;
  lsp_completion_box_w = 0;
  lsp_completion_box_h = 0;
  lsp_completion_box_start = 0;
  lsp_completion_box_rows = 0;
  if (!lsp_completion_visible || lsp_completion_items.empty() || panes.empty())
  {
    return;
  }

  auto &pane = get_pane();
  auto &buf = get_buffer(pane.buffer_id);
  // The box is anchored on the caret's column, measured the way the pane paints
  // it: this buffer's own tab width when it holds one (jot.buffer.set_option),
  // else the session's.
  const int tab_size = option_int(buf, "tab_size", this->tab_size);
  if (!lsp_completion_filepath.empty() && buf.filepath != lsp_completion_filepath)
  {
    hide_lsp_completion();
    return;
  }
  if (buf.cursor.y != lsp_completion_replace_start.y
      || buf.cursor.x < lsp_completion_replace_start.x)
  {
    hide_lsp_completion();
    return;
  }
  refresh_lsp_completion_filter();
  if (!lsp_completion_visible || lsp_completion_items.empty())
  {
    return;
  }

  int draw_w = std::max(1, pane.w);
  if (show_minimap && draw_w > 20)
  {
    draw_w = std::max(1, draw_w - minimap_width);
  }

  const int line_num_width = gutter::width(buf.line_count());
  const bool use_nerd_icons = config.get_bool("lsp_completion_nerd_icons", true);
  const auto close_unplaced = [&] {
    if (lua_api)
      lua_api->emit_lua_ui_close("lsp_completion");
  };
  const int visible_h = pane_viewport_h(pane);
  const int visible_w = draw_w - 2 - line_num_width;
  if (visible_w < 8 || visible_h == 0)
  {
    close_unplaced();
    return;
  }

  // Caret screen row: the popup placement is decided from the space below
  // and above it, so this must be known before sizing the box.
  const int viewport_h = std::max(1, pane_viewport_h(pane));
  const auto fold_view = Folding::view_of(buf.fold_ranges);
  const int cursor_row = fold_view->visible_row_for_line(buf.scroll_offset, buf.cursor.y,
                                                        viewport_h, (int)buf.line_count());
  if (cursor_row < 0 || cursor_row >= visible_h)
  {
    close_unplaced();
    return;
  }
  const int cursor_y = pane_content_top(pane) + cursor_row;
  const int space_below = visible_h - cursor_row - 1;
  const int space_above = cursor_row;

  const int max_items_cfg = std::clamp(config.get_int("lsp_completion_max_items", 8), 3, 20);
  const int footer_h = 1;
  const int max_items = std::min({max_items_cfg, (int)lsp_completion_items.size(),
                                  std::max(space_below, space_above) - footer_h - 2});
  if (max_items <= 0)
  {
    close_unplaced();
    return;
  }
  const int need_h = max_items + footer_h + 2;
  const bool place_below = space_below >= need_h;
  const int docs_room = (place_below ? space_below : space_above) - need_h;
  int selected = std::clamp(lsp_completion_selected, 0, (int)lsp_completion_items.size() - 1);
  int start_idx = std::max(0, selected - max_items + 1);
  if (selected < start_idx)
  {
    start_idx = selected;
  }
  if (start_idx + max_items > (int)lsp_completion_items.size())
  {
    start_idx = std::max(0, (int)lsp_completion_items.size() - max_items);
  }

  int longest_label = 12;
  int longest_right = 8;
  for (int i = start_idx; i < start_idx + max_items; i++)
  {
    if (i < 0 || i >= (int)lsp_completion_items.size())
    {
      continue;
    }
    const LSPCompletionItem &item = lsp_completion_items[i];
    // Two layouts share this width: the native fallback puts kind + detail in a
    // meta column, while the Lua row splits the label and puts the type /
    // labelDetails annotation to the right. Estimate both from the same fields
    // the rows will use, so neither is clipped in the text that makes it
    // readable and the popup is not left wider than its content.
    //
    // labelDetails.detail holds a bare parameter list for some servers (clangd),
    // which the row appends to the label; for others it holds the signature and
    // belongs in the annotation.
    std::string label_text = item.label;
    std::string annotation;
    if (!item.label_detail.empty() && item.label_detail.front() == '(')
    {
      label_text += item.label_detail;
      annotation = one_line_text(item.detail);
    }
    else
    {
      annotation = one_line_text(item.label_detail);
      if (annotation.empty())
      {
        annotation = one_line_text(item.detail);
      }
    }
    if (!item.label_description.empty())
    {
      if (!annotation.empty())
      {
        annotation += "  ";
      }
      annotation += one_line_text(item.label_description);
    }
    std::string native_meta = completion_kind_name(item.kind);
    if (!item.detail.empty())
    {
      native_meta += " " + one_line_text(item.detail);
    }
    longest_label = std::max(longest_label, ui_cell_count(label_text) + 4);
    const int right = std::max(ui_cell_count(native_meta), ui_cell_count(annotation));
    longest_right = std::max(longest_right, std::min(48, right));
  }

  const int box_w = std::min({longest_label + longest_right + 6, visible_w, 82});

  // Documentation of the selected row, resolved on its own (see
  // lsp/completion.cpp): a rule, the signature, then the flattened docs.
  std::string docs_signature;
  std::vector<std::string> docs_lines;
  if (config.get_bool("lsp_completion_docs", true))
  {
    const LSPCompletionItem &selected_item = lsp_completion_items[selected];
    // detail alone is already on the row, so only docs earn the block.
    if (!selected_item.documentation.empty())
    {
      docs_signature = one_line_text(selected_item.detail);
      docs_lines = completion_doc_lines(selected_item.documentation, std::max(12, box_w - 2));
      const int room = std::max(0, std::min(6, docs_room - 1)
                                      - (docs_signature.empty() ? 0 : 1));
      if ((int)docs_lines.size() > room)
      {
        docs_lines.resize(room);
      }
    }
  }
  int docs_extra = 0;
  if (!docs_signature.empty() || !docs_lines.empty())
  {
    docs_extra = 1 + (docs_signature.empty() ? 0 : 1) + (int)docs_lines.size();
  }
  if (docs_extra > docs_room)
  {
    docs_extra = 0;
    docs_signature.clear();
    docs_lines.clear();
  }
  const int box_h = max_items + footer_h + docs_extra;

  int safe_cursor_y = std::clamp(buf.cursor.y, 0, (int)buf.line_count() - 1);
  const std::string &line = buf.line(safe_cursor_y);
  int cursor_visual = compute_visual_column(line, buf.cursor.x, tab_size);
  int scroll_visual = compute_visual_column(line, buf.scroll_x, tab_size);
  int cursor_x =
      pane.x + 1 + line_num_width + (cursor_visual - scroll_visual)
      + lsp_inlay_hint_cells_before(buf.filepath, buf.cursor.y, buf.cursor.x, line);

  int min_x = pane.x + 1 + line_num_width;
  int max_x = pane.x + draw_w - box_w - 1;
  if (max_x < min_x)
  {
    max_x = min_x;
  }

  const int box_x = std::clamp(cursor_x - 2, min_x, max_x);
  const int box_y = place_below ? cursor_y + 2 : cursor_y - box_h - 1;

  // The pointer's hit test reads this. The border is part of the picture the
  // pointer is over, so the rect is the box plus its one-cell frame -- both the
  // Lua float and the native fallback paint it that way -- and the window the
  // rows were drawn from is remembered with it, so a click can name the item
  // under the pointer without recomputing what the painter chose to show.
  lsp_completion_box_x = box_x - 1;
  lsp_completion_box_y = box_y - 1;
  lsp_completion_box_w = box_w + 2;
  lsp_completion_box_h = box_h + 2;
  lsp_completion_box_start = start_idx;
  lsp_completion_box_rows = max_items;

  // A registered Lua UI handler paints the completion popup from this state;
  // the box geometry stays native (placement is cursor-avoidance logic the
  // Lua layer shouldn't duplicate) so the popup tracks the caret exactly.
  if (lua_api && lua_api->has_lua_ui_handler("lsp_completion"))
  {
    CompletionView view;
    view.x = box_x;
    view.y = box_y;
    view.w = box_w;
    view.h = box_h;
    view.max_items = max_items;
    view.start = start_idx;
    view.selected = selected;
    view.total = (int)lsp_completion_items.size();
    view.all_total = (int)lsp_completion_all_items.size();
    view.filtered = view.all_total > view.total;
    view.prefix = lsp_completion_prefix;
    view.server = lsp_completion_server;
    view.docs_signature = docs_signature;
    view.docs_lines = docs_lines;
    for (int row = 0; row < max_items; row++)
    {
      const int item_idx = start_idx + row;
      if (item_idx < 0 || item_idx >= (int)lsp_completion_items.size())
      {
        break;
      }
      const auto &item = lsp_completion_items[item_idx];
      CompletionItemView iv;
      iv.label = item.label;
      iv.kind = item.kind;
      iv.kind_name = completion_kind_name(item.kind);
      iv.kind_icon = completion_kind_icon(item.kind, use_nerd_icons);
      iv.deprecated = item.deprecated;
      iv.detail = one_line_text(item.detail);
      iv.documentation = one_line_text(item.documentation);
      iv.label_detail = one_line_text(item.label_detail);
      iv.label_description = one_line_text(item.label_description);
      iv.match = completion_matching::match_positions(lsp_completion_prefix, item.label);
      view.items.push_back(std::move(iv));
    }
    if (lua_api->emit_lsp_completion(view))
    {
      return;
    }
  }

  UIRect rect = {box_x, box_y, box_w, box_h};
  ui->fill_rect(rect, " ", theme.fg_command, theme.bg_command);
  UIRect border_rect = {box_x - 1, box_y - 1, box_w + 2, box_h + 2};
  ui->draw_border(border_rect, theme.fg_panel_border, theme.bg_command);

  const int label_w = std::min(box_w - 3, std::max(12, box_w * 65 / 100));
  const int meta_x = box_x + 2 + label_w + 1;
  int meta_w = std::max(0, box_w - (meta_x - box_x) - 1);

  for (int row = 0; row < max_items; row++)
  {
    int item_idx = start_idx + row;
    if (item_idx < 0 || item_idx >= (int)lsp_completion_items.size())
    {
      break;
    }

    const auto &item = lsp_completion_items[item_idx];
    bool selected_row = (item_idx == selected);
    int fg = selected_row ? theme.fg_selection : theme.fg_command;
    int bg = selected_row ? theme.bg_selection : theme.bg_command;
    std::string icon = completion_kind_icon(item.kind, use_nerd_icons);
    std::string label = (selected_row ? ">" : " ") + ui_truncate_cells(icon + item.label, label_w);
    std::string meta = completion_kind_name(item.kind);
    if (item.deprecated)
    {
      meta += " deprecated";
    }
    const std::string detail = one_line_text(item.detail);
    if (!detail.empty())
    {
      meta += "  " + detail;
    }
    meta = clip_text(meta, meta_w);

    UIRect row_rect = {box_x, box_y + row, box_w, 1};
    ui->fill_rect(row_rect, " ", fg, bg);
    ui->draw_text(box_x + 1, box_y + row, label, fg, bg, selected_row);
    if (meta_w > 0)
    {
      ui->draw_text(meta_x,
                    box_y + row,
                    meta,
                    selected_row ? theme.fg_selection : theme.fg_comment,
                    bg,
                    selected_row);
    }
  }

  UIRect footer_rect = {box_x, box_y + max_items, box_w, 1};
  ui->fill_rect(footer_rect, " ", theme.fg_comment, theme.bg_command);
  std::string footer = std::to_string(std::clamp(selected + 1, 1, (int)lsp_completion_items.size()))
                       + "/" + std::to_string(lsp_completion_items.size());
  ui->draw_text(box_x + 2,
                box_y + max_items,
                clip_text(footer, std::max(0, box_w - 2)),
                theme.fg_comment,
                theme.bg_command);

  if (docs_extra > 0)
  {
    const int docs_y = box_y + max_items + footer_h;
    std::string rule;
    for (int i = 0; i < box_w; i++)
    {
      rule += "─";
    }
    ui->draw_text(box_x, docs_y, clip_text(rule, box_w), theme.fg_panel_border, theme.bg_command);
    int row = docs_y + 1;
    if (!docs_signature.empty())
    {
      ui->draw_text(box_x + 1,
                    row,
                    clip_text(docs_signature, std::max(0, box_w - 2)),
                    theme.fg_type,
                    theme.bg_command);
      row++;
    }
    for (const auto &line : docs_lines)
    {
      ui->draw_text(box_x + 1,
                    row,
                    clip_text(line, std::max(0, box_w - 2)),
                    theme.fg_comment,
                    theme.bg_command);
      row++;
    }
  }
}
