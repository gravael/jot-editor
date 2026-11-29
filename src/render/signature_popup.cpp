// The LSP signature-help popup overlay.
#include "bracket.h"
#include "column_utils.h"
#include "core/editor.h"
#include "folding.h"
#include "lua/api/api.h"
#include "render/gutter.h"
#include "render/overlay_internal.h"
#include "ui/text.h"
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <sstream>

using namespace overlay_internal;

void Editor::render_lsp_signature()
{
  if (!lsp_signature_visible || lsp_signature_result.signatures.empty() || panes.empty())
  {
    return;
  }

  auto &pane = get_pane();
  auto &buf = get_buffer(pane.buffer_id);
  // The popup hangs off the caret's column, so it is measured with the width
  // this buffer's tabs take: its own when it holds one (jot.buffer.set_option),
  // else the session's, which is what the pane painted the caret at.
  const int tab_size = option_int(buf, "tab_size", this->tab_size);
  if (buf.filepath != lsp_signature_filepath)
  {
    hide_lsp_signature();
    return;
  }

  // The popup tracks the call that asked for it: the caret must still sit past
  // the recorded '(' on the same line. Any edit that closed or moved the paren
  // dismisses it here, so no key handler needs to know about every possible
  // way the call could disappear.
  if (buf.cursor.y != lsp_signature_open_paren_line || buf.cursor.y < 0
      || buf.cursor.y >= (int)buf.line_count())
  {
    hide_lsp_signature();
    return;
  }
  const std::string &paren_line = buf.line(buf.cursor.y);
  if (lsp_signature_open_paren_col >= (int)paren_line.size()
      || paren_line[(size_t)lsp_signature_open_paren_col] != '('
      || buf.cursor.x <= lsp_signature_open_paren_col)
  {
    hide_lsp_signature();
    return;
  }

  const int sig_idx = std::clamp(lsp_signature_result.active_signature, 0,
                                 (int)lsp_signature_result.signatures.size() - 1);
  const LSPSignature &sig = lsp_signature_result.signatures[(size_t)sig_idx];

  // Which parameter the caret is filling. clangd sends the older result-level
  // `activeParameter` and no per-signature one, so reading only the latter left
  // every call unhighlighted; the result-level value wins when it is there.
  int active_param = lsp_signature_result.active_parameter;
  if (active_param < 0)
  {
    active_param = sig.active_parameter;
  }

  // Pick the parameter documentation when the signature has none of its own.
  std::string doc = sig.documentation;
  int hl_start = -1;
  int hl_len = -1;
  if (active_param >= 0 && active_param < (int)sig.parameters.size())
  {
    const LSPSignatureParameter &param = sig.parameters[(size_t)active_param];
    if (doc.empty())
    {
      doc = param.documentation;
    }
    if (param.label_start >= 0 && param.label_end > param.label_start
        && param.label_end <= (int)sig.label.size())
    {
      hl_start = param.label_start;
      hl_len = param.label_end - param.label_start;
    }
    else if (!param.label.empty())
    {
      const size_t found = sig.label.find(param.label);
      if (found != std::string::npos)
      {
        hl_start = (int)found;
        hl_len = (int)param.label.size();
      }
    }
  }

  // Compose the popup rows: label first, then the (capped) documentation.
  std::vector<SignatureLineView> lines;
  SignatureLineView label_line;
  label_line.role = 0;
  label_line.text = sig.label;
  lines.push_back(std::move(label_line));
  std::string remaining_doc = doc;
  int doc_rows = 0;
  while (!remaining_doc.empty() && doc_rows < 6 && lines.size() < 8)
  {
    size_t nl = remaining_doc.find('\n');
    std::string row_text =
        nl == std::string::npos ? remaining_doc : remaining_doc.substr(0, nl);
    remaining_doc = nl == std::string::npos ? "" : remaining_doc.substr(nl + 1);
    if (!row_text.empty() && row_text.back() == '\r')
    {
      row_text.pop_back();
    }
    size_t fence_start = 0;
    while (fence_start < row_text.size()
           && (row_text[fence_start] == ' ' || row_text[fence_start] == '\t'))
    {
      fence_start++;
    }
    if (row_text.compare(fence_start, 3, "```") == 0)
    {
      continue; // markdown code fences are visual noise in a compact popup
    }
    SignatureLineView doc_line;
    doc_line.role = 1;
    doc_line.text = row_text;
    lines.push_back(std::move(doc_line));
    doc_rows++;
  }
  const int signature_total = (int)lsp_signature_result.signatures.size();
  const bool valid_param = active_param >= 0 && active_param < (int)sig.parameters.size();
  const bool wants_footer = signature_total > 1 || valid_param;
  if (wants_footer)
  {
    SignatureLineView footer_line;
    footer_line.role = 2;
    if (signature_total > 1)
    {
      footer_line.text = "overload " + std::to_string(sig_idx + 1) + "/"
                         + std::to_string(signature_total);
    }
    else
    {
      footer_line.text = "parameter " + std::to_string(std::max(0, active_param) + 1) + "/"
                         + std::to_string((int)sig.parameters.size());
    }
    lines.push_back(std::move(footer_line));
  }

  int draw_w = std::max(1, pane.w);
  if (show_minimap && draw_w > 20)
  {
    draw_w = std::max(1, draw_w - minimap_width);
  }
  const int line_num_width = gutter::width(buf.line_count());
  const auto close_unplaced = [&] {
    if (lua_api)
      lua_api->emit_lua_ui_close("lsp_signature");
  };
  const int visible_h = pane_viewport_h(pane);
  const int visible_w = draw_w - 2 - line_num_width;
  if (visible_w < 8 || visible_h == 0)
  {
    close_unplaced();
    return;
  }

  int widest = 0;
  for (const auto &ln : lines)
  {
    widest = std::max(widest, (int)ui_cell_count(ln.text));
  }
  const int box_w = std::min({std::max(16, widest + 2), visible_w, 96});
  const int content_cap = box_w - 2;

  // Anchor above the caret; fall back to the top of the pane when the popup
  // would overflow (a completion box usually occupies the space below).
  int safe_cursor_y = std::clamp(buf.cursor.y, 0, (int)buf.line_count() - 1);
  const std::string &line = buf.line(safe_cursor_y);
  int cursor_visual = compute_visual_column(line, buf.cursor.x, tab_size);
  int scroll_visual = compute_visual_column(line, buf.scroll_x, tab_size);
  int cursor_x =
      pane.x + 1 + line_num_width + (cursor_visual - scroll_visual)
      + lsp_inlay_hint_cells_before(buf.filepath, buf.cursor.y, buf.cursor.x, line);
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
  int above = cursor_row;
  int below = visible_h - cursor_row - 1;
  if (lsp_completion_box_h > 0)
  {
    if (lsp_completion_box_y < cursor_y)
      above = std::max(0, cursor_y - lsp_completion_box_y - lsp_completion_box_h);
    else
      below = std::max(0, lsp_completion_box_y - cursor_y - 1);
  }
  const int wanted = (int)lines.size() + 2;
  const bool place_above = above >= wanted || (below < wanted && above >= below);
  const int capacity = (place_above ? above : below) - 2;
  if (capacity < 1)
  {
    close_unplaced();
    return;
  }
  if ((int)lines.size() > capacity)
  {
    if (wants_footer && capacity > 1)
      lines[capacity - 1] = std::move(lines.back());
    lines.resize(capacity);
  }
  const int box_h = (int)lines.size();
  const int min_x = pane.x + 1 + line_num_width;
  const int max_x = pane.x + draw_w - box_w - 1;
  const int box_x = std::clamp(cursor_x - 2, min_x, max_x);
  const int box_y = place_above ? cursor_y - box_h - 1 : cursor_y + 2;

  if (hl_start > 0 && ui_cell_count(lines[0].text.substr(0, hl_start + hl_len)) > content_cap)
  {
    lines[0].text = "…" + lines[0].text.substr(hl_start);
    hl_start = (int)std::string_view("…").size();
  }
  for (auto &ln : lines)
  {
    if ((int)ui_cell_count(ln.text) > content_cap)
    {
      ln.text = ui_truncate_cells(ln.text, content_cap);
    }
  }
  if (hl_start >= 0)
  {
    const int label_len = (int)lines[0].text.size();
    if (hl_start >= label_len)
    {
      hl_start = -1;
      hl_len = -1;
    }
    else
    {
      hl_len = std::min(hl_len, label_len - hl_start);
    }
  }

  // A registered Lua UI handler paints the popup from this state (label +
  // highlighted parameter + documentation); the native draw is the fallback.
  if (lua_api && lua_api->has_lua_ui_handler("lsp_signature"))
  {
    SignatureView view;
    view.x = box_x;
    view.y = box_y;
    view.w = box_w;
    view.h = box_h;
    view.active_signature = sig_idx;
    view.signature_total = signature_total;
    view.label_hl_start = hl_start;
    view.label_hl_len = hl_len;
    view.lines = lines;
    if (lua_api->emit_lsp_signature(view))
    {
      return;
    }
  }

  UIRect rect = {box_x, box_y, box_w, box_h};
  ui->fill_rect(rect, " ", theme.fg_command, theme.bg_command);
  UIRect border_rect = {box_x - 1, box_y - 1, box_w + 2, box_h + 2};
  ui->draw_border(border_rect, theme.fg_panel_border, theme.bg_command);
  for (int i = 0; i < (int)lines.size() && i < box_h; i++)
  {
    const int fg = lines[i].role == 0 ? theme.fg_command : theme.fg_comment;
    const std::string &text = lines[i].text;
    ui->draw_text(box_x + 1, box_y + i, text, fg, theme.bg_command, false);
    if (lines[i].role == 0 && i == 0 && hl_start >= 0 && hl_len > 0
        && hl_start < (int)text.size())
    {
      const int kept = std::min(hl_len, (int)text.size() - hl_start);
      const std::string hl = text.substr((size_t)hl_start, (size_t)kept);
      if (!hl.empty())
      {
        ui->draw_text(box_x + 1 + (int)ui_cell_count(text.substr(0, (size_t)hl_start)),
                      box_y + i,
                      hl,
                      theme.fg_selection,
                      theme.bg_selection,
                      true);
      }
    }
  }
}
