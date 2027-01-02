#include "autoclose.h"
#include "bracket_text_object.h"
#include "core/editor.h"
#include "lua/api/api.h"
#include "quote_text_object.h"
#include "ui/smooth_scroll.h"
#include "ui/text.h"
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <regex>
#include <string>
#include <vector>

namespace
{
  bool is_plain_ctrl_c(int ch, bool is_ctrl, bool is_shift, bool is_alt)
  {
    return (is_ctrl && !is_shift && !is_alt && (ch == 'c' || ch == 'C')) || ch == 3;
  }

  int normal_last_col(const std::string &line)
  {
    if (line.empty())
      return 0;
    return ui_prev_grapheme_boundary(line, (int)line.size());
  }

  int clamp_normal_col(const std::string &line, int col)
  {
    if (line.empty())
      return 0;
    int x = ui_clamp_to_utf8_boundary(line, col);
    if (x >= (int)line.size())
      x = ui_prev_grapheme_boundary(line, (int)line.size());
    return std::max(0, x);
  }

  int first_nonblank_col(const std::string &line)
  {
    int x = 0;
    while (x < (int)line.size() && (line[(size_t)x] == ' ' || line[(size_t)x] == '\t'))
      x++;
    return x < (int)line.size() ? x : 0;
  }

  int vim_word_class(unsigned char c, bool big_word)
  {
    if (std::isspace(c))
      return 0;
    if (big_word)
      return 1;
    if (c >= 0x80 || std::isalnum(c) || c == '_')
      return 1;
    return 2;
  }

  Cursor vim_next_word_start(const FileBuffer &buf, Cursor p, bool big_word, bool for_change)
  {
    const int lines = (int)buf.line_count();
    if (lines <= 0)
      return {0, 0};
    p.y = std::clamp(p.y, 0, lines - 1);
    const std::string &cur_line = buf.line(p.y);
    int x = std::clamp(p.x, 0, (int)cur_line.size());

    if (for_change)
    {
      if (x < (int)cur_line.size())
      {
        const int cls = vim_word_class((unsigned char)cur_line[(size_t)x], big_word);
        while (x < (int)cur_line.size()
               && vim_word_class((unsigned char)cur_line[(size_t)x], big_word) == cls)
        {
          x = ui_next_grapheme_boundary(cur_line, x);
        }
      }
      return {x, p.y};
    }

    if (x < (int)cur_line.size())
    {
      const int cls = vim_word_class((unsigned char)cur_line[(size_t)x], big_word);
      if (cls != 0)
      {
        while (x < (int)cur_line.size()
               && vim_word_class((unsigned char)cur_line[(size_t)x], big_word) == cls)
        {
          x = ui_next_grapheme_boundary(cur_line, x);
        }
      }
      while (x < (int)cur_line.size()
             && vim_word_class((unsigned char)cur_line[(size_t)x], big_word) == 0)
      {
        x = ui_next_grapheme_boundary(cur_line, x);
      }
      if (x < (int)cur_line.size())
        return {x, p.y};
    }

    int y = p.y + 1;
    while (y < lines)
    {
      const std::string &line = buf.line(y);
      if (line.empty())
        return {0, y};
      int col = 0;
      while (col < (int)line.size() && vim_word_class((unsigned char)line[(size_t)col], big_word) == 0)
        col = ui_next_grapheme_boundary(line, col);
      if (col < (int)line.size())
        return {col, y};
      y++;
    }
    const std::string &last = buf.line(lines - 1);
    return {normal_last_col(last), lines - 1};
  }

  Cursor vim_prev_word_start(const FileBuffer &buf, Cursor p, bool big_word)
  {
    const int lines = (int)buf.line_count();
    if (lines <= 0)
      return {0, 0};
    int y = std::clamp(p.y, 0, lines - 1);
    int x = std::clamp(p.x, 0, (int)buf.line(y).size());

    auto step_back = [&]() -> bool
    {
      if (x > 0)
      {
        x = ui_prev_grapheme_boundary(buf.line(y), x);
        return true;
      }
      if (y > 0)
      {
        y--;
        const std::string &prev = buf.line(y);
        x = prev.empty() ? 0 : ui_prev_grapheme_boundary(prev, (int)prev.size());
        return true;
      }
      return false;
    };

    if (!step_back())
      return {0, 0};

    while (true)
    {
      const std::string &line = buf.line(y);
      if (line.empty())
        return {0, y};
      if (vim_word_class((unsigned char)line[(size_t)x], big_word) != 0)
        break;
      if (!step_back())
        return {0, 0};
    }

    const std::string &line = buf.line(y);
    const int cls = vim_word_class((unsigned char)line[(size_t)x], big_word);
    while (x > 0)
    {
      const int prev_x = ui_prev_grapheme_boundary(line, x);
      if (vim_word_class((unsigned char)line[(size_t)prev_x], big_word) != cls)
        break;
      x = prev_x;
    }
    return {x, y};
  }

  Cursor vim_word_end(const FileBuffer &buf, Cursor p, bool big_word)
  {
    const int lines = (int)buf.line_count();
    if (lines <= 0)
      return {0, 0};
    int y = std::clamp(p.y, 0, lines - 1);
    int x = std::clamp(p.x, 0, (int)buf.line(y).size());

    auto step_fwd = [&]() -> bool
    {
      const std::string &line = buf.line(y);
      if (x < (int)line.size())
      {
        const int nx = ui_next_grapheme_boundary(line, x);
        if (nx < (int)line.size())
        {
          x = nx;
          return true;
        }
      }
      if (y + 1 < lines)
      {
        y++;
        x = 0;
        return true;
      }
      return false;
    };

    if (!step_fwd())
      return {normal_last_col(buf.line(y)), y};

    while (true)
    {
      const std::string &line = buf.line(y);
      if (!line.empty() && x < (int)line.size()
          && vim_word_class((unsigned char)line[(size_t)x], big_word) != 0)
      {
        break;
      }
      if (!step_fwd())
        return {normal_last_col(buf.line(y)), y};
    }

    const std::string &line = buf.line(y);
    const int cls = vim_word_class((unsigned char)line[(size_t)x], big_word);
    while (true)
    {
      const int nx = ui_next_grapheme_boundary(line, x);
      if (nx >= (int)line.size()
          || vim_word_class((unsigned char)line[(size_t)nx], big_word) != cls)
      {
        break;
      }
      x = nx;
    }
    return {x, y};
  }

  int vim_find_char_on_line(
      const std::string &line, int col, char target, bool forward, bool till, int count)
  {
    if (line.empty())
      return -1;
    int pos = std::clamp(col, 0, (int)line.size() - 1);
    int found = -1;
    if (forward)
    {
      for (int i = pos + 1; i < (int)line.size(); i++)
      {
        if (line[(size_t)i] == target)
        {
          if (--count == 0)
          {
            found = till ? std::max(0, i - 1) : i;
            break;
          }
        }
      }
    }
    else
    {
      for (int i = pos - 1; i >= 0; i--)
      {
        if (line[(size_t)i] == target)
        {
          if (--count == 0)
          {
            found = till ? std::min((int)line.size() - 1, i + 1) : i;
            break;
          }
        }
      }
    }
    return found;
  }

  Cursor vim_paragraph_motion(const FileBuffer &buf, Cursor p, bool forward)
  {
    const int lines = (int)buf.line_count();
    if (lines <= 0)
      return {0, 0};
    auto is_blank = [&](int row)
    {
      const std::string &s = buf.line(row);
      return s.find_first_not_of(" \t\r") == std::string::npos;
    };
    int y = std::clamp(p.y, 0, lines - 1);
    const int step = forward ? 1 : -1;
    y += step;
    while (y >= 0 && y < lines && is_blank(y))
      y += step;
    while (y >= 0 && y < lines && !is_blank(y))
      y += step;
    y = std::clamp(y, 0, lines - 1);
    return {0, y};
  }

  bool vim_word_textobject(
      const std::string &line, int col, bool big_word, bool inner, int &start_x, int &end_x)
  {
    if (line.empty())
      return false;
    const int pos = std::clamp(col, 0, (int)line.size() - 1);
    const int cls = vim_word_class((unsigned char)line[(size_t)pos], big_word);
    int s = pos;
    while (s > 0)
    {
      const int prev = ui_prev_grapheme_boundary(line, s);
      if (vim_word_class((unsigned char)line[(size_t)prev], big_word) != cls)
        break;
      s = prev;
    }
    int e = ui_next_grapheme_boundary(line, pos);
    while (e < (int)line.size()
           && vim_word_class((unsigned char)line[(size_t)e], big_word) == cls)
    {
      e = ui_next_grapheme_boundary(line, e);
    }
    if (!inner && cls != 0)
    {
      int after = e;
      while (after < (int)line.size()
             && vim_word_class((unsigned char)line[(size_t)after], big_word) == 0)
      {
        after = ui_next_grapheme_boundary(line, after);
      }
      if (after > e)
      {
        e = after;
      }
      else
      {
        while (s > 0)
        {
          const int prev = ui_prev_grapheme_boundary(line, s);
          if (vim_word_class((unsigned char)line[(size_t)prev], big_word) != 0)
            break;
          s = prev;
        }
      }
    }
    start_x = s;
    end_x = e;
    return end_x > start_x;
  }

  bool vim_pair_textobject(const FileBuffer &buf,
                           Cursor cur,
                           char open_ch,
                           char close_ch,
                           bool inner,
                           Cursor &lo,
                           Cursor &hi)
  {
    const int lines = (int)buf.line_count();
    if (lines <= 0)
      return false;
    cur.y = std::clamp(cur.y, 0, lines - 1);
    cur.x = std::clamp(cur.x, 0, std::max(0, (int)buf.line(cur.y).size()));

    // Scan backward from cursor for unmatched open_ch.
    int depth = 0;
    Cursor open_pos{-1, -1};
    const int min_y = std::max(0, cur.y - 400);
    const int max_y = std::min(lines - 1, cur.y + 400);
    for (int y = cur.y; y >= min_y && open_pos.y < 0; --y)
    {
      const std::string &line = buf.line(y);
      int start_col = (y == cur.y) ? std::min(cur.x, (int)line.size() - 1) : (int)line.size() - 1;
      for (int x = start_col; x >= 0; --x)
      {
        const char c = line[(size_t)x];
        if (c == close_ch && !(y == cur.y && x == cur.x))
        {
          depth++;
        }
        else if (c == open_ch)
        {
          if (depth == 0)
          {
            open_pos = {x, y};
            break;
          }
          depth--;
        }
      }
    }
    if (open_pos.y < 0)
      return false;

    // Scan forward from open_pos for matching close_ch.
    depth = 0;
    Cursor close_pos{-1, -1};
    for (int y = open_pos.y; y <= max_y && close_pos.y < 0; ++y)
    {
      const std::string &line = buf.line(y);
      int start_col = (y == open_pos.y) ? open_pos.x + 1 : 0;
      for (int x = start_col; x < (int)line.size(); ++x)
      {
        const char c = line[(size_t)x];
        if (c == open_ch)
          depth++;
        else if (c == close_ch)
        {
          if (depth == 0)
          {
            close_pos = {x, y};
            break;
          }
          depth--;
        }
      }
    }
    if (close_pos.y < 0)
      return false;

    if (inner)
    {
      lo = {open_pos.x + 1, open_pos.y};
      hi = close_pos;
    }
    else
    {
      lo = open_pos;
      hi = {close_pos.x + 1, close_pos.y};
    }
    return true;
  }

  std::vector<std::string> split_lines_raw(const std::string &text)
  {
    std::vector<std::string> out;
    size_t start = 0;
    while (start <= text.size())
    {
      size_t nl = text.find('\n', start);
      if (nl == std::string::npos)
      {
        out.push_back(text.substr(start));
        break;
      }
      std::string row = text.substr(start, nl - start);
      if (!row.empty() && row.back() == '\r')
        row.pop_back();
      out.push_back(std::move(row));
      start = nl + 1;
    }
    return out;
  }
} // namespace

void Editor::handle_modeless_input(int ch, bool is_ctrl, bool is_shift, bool is_alt)
{
  handle_modal_input(ch, is_ctrl, is_shift, is_alt);
}

void Editor::handle_modal_input(int ch, bool is_ctrl, bool is_shift, bool is_alt)
{
  if (handle_tabline_key(ch, is_ctrl, is_shift, is_alt))
  {
    return;
  }

  const bool image_buffer = current_buffer >= 0 && current_buffer < (int)buffers.size()
                            && image_viewer.is_image_file(buffers[(size_t)current_buffer].filepath);
  if (image_buffer && !is_ctrl && !is_alt)
  {
    int scroll_lines = 0;
    if (ch == 1008 || ch == 'k' || ch == 'K')
      scroll_lines = -1;
    else if (ch == 1009 || ch == 'j' || ch == 'J')
      scroll_lines = 1;
    else if (ch == 1015)
      scroll_lines = -10;
    else if (ch == 1016)
      scroll_lines = 10;
    else if (ch == 1012)
    {
      image_viewer.set_preview_scroll(0);
      needs_redraw = true;
      return;
    }
    else if (ch == 1013)
    {
      image_viewer.set_preview_scroll(image_viewer.preview_content_rows());
      needs_redraw = true;
      return;
    }
    if (scroll_lines != 0)
    {
      image_viewer.scroll_preview(scroll_lines);
      needs_redraw = true;
      return;
    }
    const bool editing_key = ch == '\n' || ch == 13 || ch == '\t' || ch == 9 || ch == 127 || ch == 8
                             || ch == 1001 || ch == 1017 || (ch >= 32 && ch < 1000);
    if (editing_key)
      return;
  }

  // Ctrl+Shift+C / Ctrl+Shift+V: system clipboard copy/paste in every mode.
  if (is_ctrl && is_shift && !is_alt && (ch == 'c' || ch == 'C'))
  {
    hide_lsp_completion();
    clipboard_linewise = (mode == EditorMode::VisualLine);
    copy();
    if (mode == EditorMode::Visual || mode == EditorMode::VisualLine)
      set_mode(EditorMode::Normal);
    set_message("Copied");
    return;
  }
  if (is_ctrl && is_shift && !is_alt && (ch == 'v' || ch == 'V'))
  {
    hide_lsp_completion();
    paste();
    if (mode == EditorMode::Visual || mode == EditorMode::VisualLine)
      set_mode(EditorMode::Normal);
    return;
  }

  // Ctrl+C is the default Normal mode keybind across all editor modes.
  if (is_plain_ctrl_c(ch, is_ctrl, is_shift, is_alt))
  {
    if (mode != EditorMode::Normal)
    {
      set_mode(EditorMode::Normal);
      return;
    }
    if (modal_count > 0 || modal_operator != 0 || modal_textobj_mod != 0)
    {
      reset_modal_pending();
      needs_redraw = true;
      return;
    }
    hide_lsp_completion();
    hide_lsp_signature();
    auto &buf = get_buffer();
    if (!buf.extra_carets.empty())
    {
      clear_extra_carets();
      return;
    }
    if (buf.selection.active)
    {
      clear_selection();
      needs_redraw = true;
    }
    return;
  }

  // Global chords kept active across modes (save, palette, find, tabs, LSP pickers, comments).
  if (is_ctrl && is_shift && !is_alt)
  {
    if (ch == 's' || ch == 'S')
    {
      int saved = 0;
      for (int i = 0; i < (int)buffers.size(); i++)
      {
        if (!buffers[i].filepath.empty() && buffers[i].modified && save_buffer_at(i, false))
          saved++;
      }
      set_message(saved > 0 ? "Saved " + std::to_string(saved) + " file(s)"
                            : "No modified saved files");
      needs_redraw = true;
      return;
    }
    if (ch == 't' || ch == 'T')
    {
      reopen_last_closed_buffer();
      return;
    }
    if (ch == 'f' || ch == 'F')
    {
      hide_lsp_completion();
      if (search.open_scoped_replace_from_selection())
        return;
      show_project_search();
      return;
    }
    if (ch == 'o' || ch == 'O')
    {
      hide_lsp_completion();
      show_symbol_picker();
      return;
    }
    if (ch == 'm' || ch == 'M')
    {
      hide_lsp_completion();
      show_diagnostics_picker();
      return;
    }
    if (ch == 'r' || ch == 'R')
    {
      open_rename_prompt();
      return;
    }
    if (ch == 'w' || ch == 'W')
    {
      hide_lsp_completion();
      show_workspace_symbols_picker();
      return;
    }
    if (ch == 'x' || ch == 'X')
    {
      hide_lsp_completion();
      show_workspace_diagnostics_picker();
      return;
    }
  }

  if (is_ctrl && (ch == '\t' || ch == 9))
  {
    if (cycle_local_tab(is_shift ? -1 : 1))
      return;
  }
  if (is_ctrl && ch == 1017)
  {
    if (cycle_local_tab(-1))
      return;
  }

  if (is_ctrl && !is_alt && !is_shift)
  {
    switch (ch)
    {
    case 'p':
    case 'P':
      toggle_command_palette();
      needs_redraw = true;
      return;
    case 'e':
    case 'E':
      telescope.open(telescope_launch_root());
      telescope.scan_async(task_queue_.get(), [this] { needs_redraw = true; });
      needs_redraw = true;
      return;
    case 'f':
    case 'F':
      hide_lsp_completion();
      search.open();
      needs_redraw = true;
      return;
    case 'o':
    case 'O':
      jump_back();
      return;
    case 'i':
    case 'I':
      jump_forward();
      return;
    case '/':
    case '?':
    case 31:
    case '_':
      toggle_comment();
      if (mode == EditorMode::Visual || mode == EditorMode::VisualLine)
        set_mode(EditorMode::Normal);
      return;
    default:
      break;
    }
  }
  if (ch == 31)
  {
    hide_lsp_completion();
    toggle_comment();
    if (mode == EditorMode::Visual || mode == EditorMode::VisualLine)
      set_mode(EditorMode::Normal);
    return;
  }
  if (ch == 19)
  {
    hide_lsp_completion();
    save_file();
    needs_redraw = true;
    return;
  }

  // Alt convenience chords that stay clear of modal typing.
  if (is_alt && !is_ctrl)
  {
    if (ch == 'p' || ch == 'P')
    {
      toggle_command_palette();
      needs_redraw = true;
      return;
    }
    if (ch == 's' || ch == 'S')
    {
      save_file();
      needs_redraw = true;
      return;
    }
    if (ch == 'w' || ch == 'W')
    {
      close_buffer();
      return;
    }
    if (ch == 'n' || ch == 'N')
    {
      create_new_buffer();
      needs_redraw = true;
      return;
    }
    if (ch == 'b' || ch == 'B')
    {
      toggle_sidebar();
      return;
    }
    if (ch == 'm' || ch == 'M')
    {
      toggle_minimap();
      needs_redraw = true;
      return;
    }
    if (ch == 't' || ch == 'T')
    {
      open_theme_chooser();
      needs_redraw = true;
      return;
    }
    if (ch == 'f' || ch == 'F')
    {
      search.toggle();
      needs_redraw = true;
      return;
    }
    if (ch == 1008)
    {
      move_line_up();
      return;
    }
    if (ch == 1009)
    {
      move_line_down();
      return;
    }
  }

  if (mode == EditorMode::Insert)
  {
    handle_insert_input(ch, is_ctrl, is_shift, is_alt);
    return;
  }
  if (mode == EditorMode::Visual || mode == EditorMode::VisualLine)
  {
    handle_visual_input(ch, is_ctrl, is_shift, is_alt);
    return;
  }
  handle_normal_input(ch, is_ctrl, is_shift, is_alt);
}

void Editor::handle_normal_input(int ch, bool is_ctrl, bool is_shift, bool is_alt)
{
  auto &buf = get_buffer();

  auto clamp_cursor_normal = [&](bool keep_goal = false)
  {
    if (buf.line_count() == 0)
      return;
    buf.cursor.y = std::clamp(buf.cursor.y, 0, (int)buf.line_count() - 1);
    buf.cursor.x = clamp_normal_col(buf.line(buf.cursor.y), buf.cursor.x);
    if (keep_goal)
    {
      vertical_goal_buf = get_pane().buffer_id;
      vertical_goal_line = buf.cursor.y;
      vertical_goal_col = buf.cursor.x;
    }
    else
    {
      buf.preferred_x = buf.cursor.x;
      vertical_goal_visual = -1;
    }
    ensure_cursor_visible();
    needs_redraw = true;
  };

  auto apply_operator_range = [&](char op, Cursor a, Cursor b, bool inclusive, bool linewise)
  {
    const int lines = (int)buf.line_count();
    if (lines <= 0)
      return;
    a.y = std::clamp(a.y, 0, lines - 1);
    b.y = std::clamp(b.y, 0, lines - 1);
    const bool a_first = (a.y < b.y) || (a.y == b.y && a.x <= b.x);
    Cursor lo = a_first ? a : b;
    Cursor hi = a_first ? b : a;

    if (linewise)
    {
      const int line_count = hi.y - lo.y + 1;
      if (op == 'd')
      {
        buf.cursor = {0, lo.y};
        clear_selection();
        delete_lines_at_cursor(line_count);
        clipboard_linewise = true;
        clamp_cursor_normal();
      }
      else if (op == 'y')
      {
        buf.cursor = {0, lo.y};
        clear_selection();
        yank_lines_at_cursor(line_count);
        clipboard_linewise = true;
        clamp_cursor_normal();
      }
      else if (op == 'c')
      {
        if (!edit_allowed())
          return;
        save_state();
        std::string yanked;
        for (int y = lo.y; y <= hi.y; y++)
        {
          if (y > lo.y)
            yanked += '\n';
          yanked += buf.line(y);
        }
        set_clipboard_text(yanked);
        clipboard_linewise = true;
        const std::string &first_line = buf.line(lo.y);
        std::string indent;
        for (char c : first_line)
        {
          if (c == ' ' || c == '\t')
            indent.push_back(c);
          else
            break;
        }
        buf.replace_lines(lo.y, line_count, {indent});
        buf.cursor = {(int)indent.size(), lo.y};
        buf.preferred_x = buf.cursor.x;
        buf.modified = true;
        clear_selection();
        ensure_cursor_visible();
        if (!buf.filepath.empty())
          notify_lsp_change(buf.filepath);
        set_mode(EditorMode::Insert);
      }
      else if (op == '>' || op == '<')
      {
        buf.selection.start = {0, lo.y};
        buf.selection.end = {(int)buf.line(hi.y).size(), hi.y};
        buf.selection.active = true;
        if (op == '>')
          indent_selection();
        else
          outdent_selection();
        clear_selection();
        buf.cursor = {first_nonblank_col(buf.line(lo.y)), lo.y};
        clamp_cursor_normal();
      }
      return;
    }

    const std::string &hi_line = buf.line(hi.y);
    int hi_x = std::clamp(hi.x, 0, (int)hi_line.size());
    if (inclusive && hi_x < (int)hi_line.size())
      hi_x = ui_next_grapheme_boundary(hi_line, hi_x);
    int lo_x = std::clamp(lo.x, 0, (int)buf.line(lo.y).size());
    if (lo.y == hi.y && hi_x <= lo_x)
    {
      if (op == 'c')
        set_mode(EditorMode::Insert);
      return;
    }

    buf.selection.start = {lo_x, lo.y};
    buf.selection.end = {hi_x, hi.y};
    buf.selection.active = true;
    clipboard_linewise = false;

    if (op == 'y')
    {
      copy();
      clear_selection();
      buf.cursor = {lo_x, lo.y};
      set_message("Yanked");
      clamp_cursor_normal();
    }
    else if (op == 'd')
    {
      copy();
      delete_selection();
      clamp_cursor_normal();
    }
    else if (op == 'c')
    {
      copy();
      delete_selection();
      set_mode(EditorMode::Insert);
    }
    else if (op == '>' || op == '<')
    {
      if (op == '>')
        indent_selection();
      else
        outdent_selection();
      clear_selection();
      clamp_cursor_normal();
    }
  };

  auto apply_textobject = [&](char op, bool inner, int obj_ch) -> bool
  {
    const std::string &line = buf.line(buf.cursor.y);
    if (obj_ch == 'w' || obj_ch == 'W')
    {
      int s = 0, e = 0;
      if (vim_word_textobject(line, buf.cursor.x, obj_ch == 'W', inner, s, e))
      {
        apply_operator_range(op, {s, buf.cursor.y}, {e, buf.cursor.y}, false, false);
      }
      return true;
    }
    if (obj_ch == '"' || obj_ch == '\'' || obj_ch == '`')
    {
      auto r = QuoteTextObject::find_inner_range(line, buf.cursor.x, (char)obj_ch);
      if (r.found)
      {
        const int s = inner ? r.inner_start : r.open;
        const int e = inner ? r.inner_end : (r.close + 1);
        apply_operator_range(op, {s, buf.cursor.y}, {e, buf.cursor.y}, false, false);
      }
      return true;
    }
    char open_ch = 0, close_ch = 0;
    if (obj_ch == '(' || obj_ch == ')' || obj_ch == 'b')
    {
      open_ch = '(';
      close_ch = ')';
    }
    else if (obj_ch == '[' || obj_ch == ']')
    {
      open_ch = '[';
      close_ch = ']';
    }
    else if (obj_ch == '{' || obj_ch == '}' || obj_ch == 'B')
    {
      open_ch = '{';
      close_ch = '}';
    }
    else if (obj_ch == '<' || obj_ch == '>')
    {
      open_ch = '<';
      close_ch = '>';
    }
    if (open_ch != 0)
    {
      Cursor lo{}, hi{};
      if (vim_pair_textobject(buf, buf.cursor, open_ch, close_ch, inner, lo, hi))
      {
        apply_operator_range(op, lo, hi, false, false);
      }
      return true;
    }
    std::string ts_kind;
    if (obj_ch == 'f')
      ts_kind = "function";
    else if (obj_ch == 'c')
      ts_kind = "class";
    else if (obj_ch == 'a')
      ts_kind = "argument";
    else if (obj_ch == 's')
      ts_kind = "statement";
    if (!ts_kind.empty())
    {
      if (select_textobject(ts_kind, inner) && buf.selection.active)
      {
        apply_operator_range(op, buf.selection.start, buf.selection.end, false, false);
      }
      return true;
    }
    return false;
  };

  auto put_clipboard = [&](bool after)
  {
    if (!edit_allowed())
      return;
    std::string text = clipboard_for_paste();
    if (text.empty())
      return;
    if (clipboard_linewise)
    {
      save_state();
      if (buf.is_lazy())
        buf.materialize();
      std::vector<std::string> pasted = split_lines_raw(text);
      const int insert_at = after ? (buf.cursor.y + 1) : buf.cursor.y;
      buf.lines.insert(buf.lines.begin() + std::clamp(insert_at, 0, (int)buf.lines.size()),
                       pasted.begin(), pasted.end());
      buf.mark_edited(insert_at);
      buf.cursor.y = std::clamp(insert_at, 0, (int)buf.line_count() - 1);
      buf.cursor.x = first_nonblank_col(buf.line(buf.cursor.y));
      buf.preferred_x = buf.cursor.x;
      buf.modified = true;
      ensure_cursor_visible();
      needs_redraw = true;
      if (!buf.filepath.empty())
        notify_lsp_change(buf.filepath);
      return;
    }
    const std::string &line = buf.line(buf.cursor.y);
    if (after && !line.empty() && buf.cursor.x < (int)line.size())
    {
      buf.cursor.x = ui_next_grapheme_boundary(line, buf.cursor.x);
    }
    paste_text(text);
    const std::string &after_line = buf.line(buf.cursor.y);
    if (buf.cursor.x > 0)
      buf.cursor.x = ui_prev_grapheme_boundary(after_line, std::min(buf.cursor.x, (int)after_line.size()));
    clamp_cursor_normal();
  };

  if (ch == 27)
  {
    if (modal_count > 0 || modal_operator != 0 || modal_textobj_mod != 0)
    {
      reset_modal_pending();
      needs_redraw = true;
      return;
    }
    hide_lsp_completion();
    hide_lsp_signature();
    if (!buf.extra_carets.empty())
    {
      clear_extra_carets();
      return;
    }
    if (buf.selection.active)
    {
      clear_selection();
      needs_redraw = true;
    }
    return;
  }

  // Ctrl chords specific to Normal mode.
  if (is_ctrl && !is_alt)
  {
    const int count = std::max(1, modal_count);
    if (ch == 'r' || ch == 'R')
    {
      reset_modal_pending();
      for (int i = 0; i < count; i++)
        redo();
      clamp_cursor_normal();
      return;
    }
    if (ch == 'd' || ch == 'D')
    {
      reset_modal_pending();
      const int half = std::max(1, pane_viewport_h(get_pane()) / 2);
      move_cursor(0, half * count, false);
      clamp_cursor_normal(true);
      return;
    }
    if (ch == 'u' || ch == 'U')
    {
      reset_modal_pending();
      const int half = std::max(1, pane_viewport_h(get_pane()) / 2);
      move_cursor(0, -half * count, false);
      clamp_cursor_normal(true);
      return;
    }
    if (ch == 'a' || ch == 'A')
    {
      reset_modal_pending();
      increment_number_at_cursor(count);
      clamp_cursor_normal();
      return;
    }
    if (ch == 'x' || ch == 'X')
    {
      reset_modal_pending();
      increment_number_at_cursor(-count);
      clamp_cursor_normal();
      return;
    }
    if (ch == 1008)
    {
      if (scroll_view_smooth(-1, SmoothScroll::kWheelDurationMs))
        needs_redraw = true;
      return;
    }
    if (ch == 1009)
    {
      if (scroll_view_smooth(1, SmoothScroll::kWheelDurationMs))
        needs_redraw = true;
      return;
    }
    return;
  }

  if (is_alt)
    return;

  // Pending single-character argument operators: r, f/F/t/T, m, '/`, q, @.
  if (modal_operator == 'r')
  {
    const int count = std::max(1, modal_count);
    reset_modal_pending();
    if (ch >= 32 && ch < 127 && edit_allowed())
    {
      std::string &line = buf.line_mut(buf.cursor.y);
      if (!line.empty() && buf.cursor.x < (int)line.size())
      {
        save_state();
        int end = buf.cursor.x;
        int n = 0;
        while (n < count && end < (int)line.size())
        {
          end = ui_next_grapheme_boundary(line, end);
          n++;
        }
        line.replace((size_t)buf.cursor.x, (size_t)(end - buf.cursor.x), (size_t)n, (char)ch);
        buf.cursor.x = clamp_normal_col(line, buf.cursor.x + std::max(0, n - 1));
        buf.mark_edited(buf.cursor.y);
        buf.modified = true;
        if (!buf.filepath.empty())
          notify_lsp_change(buf.filepath);
      }
      needs_redraw = true;
    }
    return;
  }

  if (modal_operator == 'f' || modal_operator == 'F' || modal_operator == 't'
      || modal_operator == 'T')
  {
    const bool forward = (modal_operator == 'f' || modal_operator == 't');
    const bool till = (modal_operator == 't' || modal_operator == 'T');
    const int count = std::max(1, modal_count);
    reset_modal_pending();
    if (ch >= 32 && ch < 127)
    {
      modal_find_char = (char)ch;
      modal_find_forward = forward;
      modal_find_till = till;
      const int col =
          vim_find_char_on_line(buf.line(buf.cursor.y), buf.cursor.x, (char)ch, forward, till, count);
      if (col >= 0)
      {
        buf.cursor.x = col;
        clamp_cursor_normal();
      }
    }
    needs_redraw = true;
    return;
  }

  if (modal_operator == 'm')
  {
    reset_modal_pending();
    if (ch >= 'a' && ch <= 'z')
    {
      buf.marks[(char)ch] = buf.cursor;
      set_message(std::string("Mark '") + (char)ch + "' set");
    }
    needs_redraw = true;
    return;
  }

  if (modal_operator == '\'' || modal_operator == '`')
  {
    const bool line_start = (modal_operator == '\'');
    reset_modal_pending();
    if (ch >= 'a' && ch <= 'z')
    {
      auto it = buf.marks.find((char)ch);
      if (it != buf.marks.end())
      {
        record_jump();
        buf.cursor.y = std::clamp(it->second.y, 0, std::max(0, (int)buf.line_count() - 1));
        buf.cursor.x = line_start ? first_nonblank_col(buf.line(buf.cursor.y)) : it->second.x;
        clamp_cursor_normal();
      }
      else
      {
        set_message(std::string("Mark '") + (char)ch + "' not set");
      }
    }
    needs_redraw = true;
    return;
  }

  if (modal_operator == 'q')
  {
    reset_modal_pending();
    if (ch >= 'a' && ch <= 'z')
    {
      macro_record_toggle(std::string(1, (char)ch));
    }
    needs_redraw = true;
    return;
  }

  if (modal_operator == '@')
  {
    const int count = std::max(1, modal_count);
    reset_modal_pending();
    if (ch == '@')
      macro_play("", count, true);
    else if (ch >= 'a' && ch <= 'z')
      macro_play(std::string(1, (char)ch), count, true);
    needs_redraw = true;
    return;
  }

  // g prefix: gg, gd, gD, gr, gi, gt, gT, gcc.
  if (modal_operator == 'g')
  {
    if (modal_textobj_mod == 'c')
    {
      const int count = std::max(1, modal_count);
      reset_modal_pending();
      if (ch == 'c')
      {
        if (count > 1)
        {
          const int end_y = std::min((int)buf.line_count() - 1, buf.cursor.y + count - 1);
          buf.selection.start = {0, buf.cursor.y};
          buf.selection.end = {(int)buf.line(end_y).size(), end_y};
          buf.selection.active = true;
          toggle_comment();
          clear_selection();
        }
        else
        {
          toggle_comment();
        }
      }
      needs_redraw = true;
      return;
    }
    if (ch == 'c')
    {
      modal_textobj_mod = 'c';
      needs_redraw = true;
      return;
    }
    const int count = modal_count;
    reset_modal_pending();
    if (ch == 'g')
    {
      record_jump();
      if (count > 0)
      {
        buf.cursor.y = std::clamp(count - 1, 0, std::max(0, (int)buf.line_count() - 1));
        buf.cursor.x = first_nonblank_col(buf.line(buf.cursor.y));
        clamp_cursor_normal();
      }
      else
      {
        move_to_file_start(false);
        clamp_cursor_normal();
      }
    }
    else if (ch == 'd')
      request_lsp_definition();
    else if (ch == 'D')
      request_lsp_declaration();
    else if (ch == 'r')
      request_lsp_references();
    else if (ch == 'i')
      request_lsp_implementation();
    else if (ch == 't')
      cycle_local_tab(1);
    else if (ch == 'T')
      cycle_local_tab(-1);
    else if (ch == '0')
    {
      move_to_line_start(false);
      clamp_cursor_normal();
    }
    else if (ch == '$')
    {
      move_to_line_end(false);
      clamp_cursor_normal();
    }
    needs_redraw = true;
    return;
  }

  // z prefix: folds (za, zc, zo, zm, zr) and viewport align (zz, zt, zb).
  if (modal_operator == 'z')
  {
    reset_modal_pending();
    if (ch == 'a')
      toggle_fold_at_cursor();
    else if (ch == 'c')
      fold_at_cursor();
    else if (ch == 'o')
      unfold_at_cursor();
    else if (ch == 'm' || ch == 'M')
      fold_all();
    else if (ch == 'r' || ch == 'R')
      unfold_all();
    else if (ch == 'z')
    {
      const int vh = std::max(1, pane_viewport_h(get_pane()));
      buf.scroll_offset = std::max(0, buf.cursor.y - vh / 2);
    }
    else if (ch == 't')
    {
      buf.scroll_offset = std::max(0, buf.cursor.y);
    }
    else if (ch == 'b')
    {
      const int vh = std::max(1, pane_viewport_h(get_pane()));
      buf.scroll_offset = std::max(0, buf.cursor.y - vh + 1);
    }
    needs_redraw = true;
    return;
  }

  // ] / [ unimpaired navigation prefix.
  if (modal_operator == ']' || modal_operator == '[')
  {
    const int dir = (modal_operator == ']') ? 1 : -1;
    const int count = std::max(1, modal_count);
    reset_modal_pending();
    for (int i = 0; i < count; i++)
    {
      if (ch == 'd')
        goto_next_diagnostic(dir);
      else if (ch == 'f')
        goto_relative_object("function", dir);
      else if (ch == 'c')
        goto_relative_object("class", dir);
      else if (ch == 'b')
      {
        if (dir > 0)
          next_bookmark();
        else
          prev_bookmark();
      }
      else if (ch == 'e')
        execute_ex_command(dir > 0 ? ":cnext" : ":cprev");
      else if (ch == 't')
        execute_ex_command(dir > 0 ? ":TodoNext" : ":TodoPrev");
    }
    clamp_cursor_normal();
    return;
  }

  // Pending operator: d, c, y, >, <.
  if (modal_operator == 'd' || modal_operator == 'c' || modal_operator == 'y'
      || modal_operator == '>' || modal_operator == '<')
  {
    const char op = modal_operator;
    if (ch >= '1' && ch <= '9' && modal_textobj_mod == 0)
    {
      modal_count = std::min(999, modal_count * 10 + (ch - '0'));
      needs_redraw = true;
      return;
    }
    if (ch == '0' && modal_count > 0 && modal_textobj_mod == 0)
    {
      modal_count = std::min(999, modal_count * 10);
      needs_redraw = true;
      return;
    }

    const int count = std::max(1, modal_count);

    if (modal_textobj_mod == 'i' || modal_textobj_mod == 'a')
    {
      const bool inner = (modal_textobj_mod == 'i');
      const char mod = modal_textobj_mod;
      reset_modal_pending();
      if (lua_api && ch >= 32 && ch < 127)
      {
        Cursor o_start{}, o_end{};
        bool o_inc = false, o_line = false, o_has_range = false;
        std::string lhs;
        lhs.push_back(mod);
        lhs.push_back(static_cast<char>(ch));
        if (lua_api->run_operator_keymap(
                lhs, op, count, o_start, o_end, o_inc, o_line, o_has_range))
        {
          if (o_has_range)
            apply_operator_range(op, o_start, o_end, o_inc, o_line);
          return;
        }
      }
      apply_textobject(op, inner, ch);
      return;
    }

    if (modal_textobj_mod == 'f' || modal_textobj_mod == 'F' || modal_textobj_mod == 't'
        || modal_textobj_mod == 'T')
    {
      const bool forward = (modal_textobj_mod == 'f' || modal_textobj_mod == 't');
      const bool till = (modal_textobj_mod == 't' || modal_textobj_mod == 'T');
      reset_modal_pending();
      if (ch >= 32 && ch < 127)
      {
        modal_find_char = (char)ch;
        modal_find_forward = forward;
        modal_find_till = till;
        const int col = vim_find_char_on_line(
            buf.line(buf.cursor.y), buf.cursor.x, (char)ch, forward, till, count);
        if (col >= 0)
        {
          apply_operator_range(op, buf.cursor, {col, buf.cursor.y}, forward, false);
        }
      }
      return;
    }

    if (modal_textobj_mod == 'g')
    {
      const int explicit_count = modal_count;
      reset_modal_pending();
      if (ch == 'g')
      {
        const int target_y = explicit_count > 0
                                 ? std::clamp(explicit_count - 1, 0, (int)buf.line_count() - 1)
                                 : 0;
        apply_operator_range(op, buf.cursor, {0, target_y}, true, true);
      }
      return;
    }

    // Doubled operator acts linewise (dd, cc, yy, >>, <<).
    if (ch == op)
    {
      reset_modal_pending();
      const int end_y = std::min((int)buf.line_count() - 1, buf.cursor.y + count - 1);
      apply_operator_range(op, {0, buf.cursor.y}, {0, end_y}, true, true);
      return;
    }

    if (ch == 'i' || ch == 'a' || ch == 'f' || ch == 'F' || ch == 't' || ch == 'T' || ch == 'g')
    {
      modal_textobj_mod = (char)ch;
      needs_redraw = true;
      return;
    }

    // Custom Lua operator-pending (`o`-mode) single-key motion/textobject.
    if (lua_api && ch >= 32 && ch < 127)
    {
      Cursor o_start{}, o_end{};
      bool o_inc = false, o_line = false, o_has_range = false;
      const std::string lhs(1, static_cast<char>(ch));
      if (lua_api->run_operator_keymap(lhs, op, count, o_start, o_end, o_inc, o_line, o_has_range))
      {
        reset_modal_pending();
        if (o_has_range)
          apply_operator_range(op, o_start, o_end, o_inc, o_line);
        return;
      }
    }

    // Operator + motion.
    Cursor start = buf.cursor;
    Cursor end = start;
    bool inclusive = false;
    bool linewise = false;
    bool valid_motion = true;

    if (ch == 'h' || ch == 1011)
    {
      for (int i = 0; i < count; i++)
        end.x = ui_prev_grapheme_boundary(buf.line(end.y), end.x);
    }
    else if (ch == 'l' || ch == 1010)
    {
      const std::string &line = buf.line(end.y);
      for (int i = 0; i < count && end.x < (int)line.size(); i++)
        end.x = ui_next_grapheme_boundary(line, end.x);
    }
    else if (ch == 'j' || ch == 1009)
    {
      end.y = std::min((int)buf.line_count() - 1, start.y + count);
      linewise = true;
    }
    else if (ch == 'k' || ch == 1008)
    {
      end.y = std::max(0, start.y - count);
      linewise = true;
    }
    else if (ch == 'w' || ch == 'W')
    {
      const bool big = (ch == 'W');
      for (int i = 0; i < count; i++)
      {
        const bool last_change = (op == 'c' && i + 1 == count);
        end = vim_next_word_start(buf, end, big, last_change);
      }
    }
    else if (ch == 'b' || ch == 'B')
    {
      for (int i = 0; i < count; i++)
        end = vim_prev_word_start(buf, end, ch == 'B');
    }
    else if (ch == 'e' || ch == 'E')
    {
      for (int i = 0; i < count; i++)
        end = vim_word_end(buf, end, ch == 'E');
      inclusive = true;
    }
    else if (ch == '0' || ch == 1012)
    {
      end.x = 0;
    }
    else if (ch == '^' || ch == '_')
    {
      end.x = first_nonblank_col(buf.line(end.y));
    }
    else if (ch == '$' || ch == 1013)
    {
      end.x = (int)buf.line(end.y).size();
    }
    else if (ch == 'G')
    {
      end.y = modal_count > 0 ? std::clamp(modal_count - 1, 0, (int)buf.line_count() - 1)
                              : std::max(0, (int)buf.line_count() - 1);
      linewise = true;
    }
    else if (ch == '{' || ch == '}')
    {
      for (int i = 0; i < count; i++)
        end = vim_paragraph_motion(buf, end, ch == '}');
      linewise = true;
    }
    else if (ch == '%')
    {
      const Cursor saved = buf.cursor;
      jump_to_matching_bracket();
      end = buf.cursor;
      buf.cursor = saved;
      inclusive = true;
    }
    else if ((ch == ';' || ch == ',') && modal_find_char != 0)
    {
      const bool fwd = (ch == ';') ? modal_find_forward : !modal_find_forward;
      const int col = vim_find_char_on_line(
          buf.line(start.y), start.x, modal_find_char, fwd, modal_find_till, count);
      if (col >= 0)
      {
        end.x = col;
        inclusive = fwd;
      }
      else
      {
        valid_motion = false;
      }
    }
    else
    {
      valid_motion = false;
    }

    reset_modal_pending();
    if (valid_motion)
    {
      apply_operator_range(op, start, end, inclusive, linewise);
    }
    else
    {
      needs_redraw = true;
    }
    return;
  }

  // Count accumulation (leading 0 is line-start motion, non-leading extends count).
  if (ch >= '1' && ch <= '9')
  {
    modal_count = std::min(999, modal_count * 10 + (ch - '0'));
    needs_redraw = true;
    return;
  }
  if (ch == '0' && modal_count > 0)
  {
    modal_count = std::min(999, modal_count * 10);
    needs_redraw = true;
    return;
  }

  const int explicit_count = modal_count;
  const int count = std::max(1, modal_count);

  // Prefix operators that keep modal_count for the motion/object that follows.
  if (ch == 'd' || ch == 'c' || ch == 'y' || ch == '>' || ch == '<' || ch == 'g' || ch == 'z'
      || ch == ']' || ch == '[' || ch == 'r' || ch == 'f' || ch == 'F' || ch == 't' || ch == 'T'
      || ch == 'm' || ch == '\'' || ch == '`' || ch == '@')
  {
    modal_operator = (char)ch;
    modal_textobj_mod = 0;
    needs_redraw = true;
    return;
  }

  if (ch == 'q')
  {
    reset_modal_pending();
    if (macro_recording)
    {
      macro_stop();
    }
    else
    {
      modal_operator = 'q';
    }
    needs_redraw = true;
    return;
  }

  reset_modal_pending();

  // Mode entries: Insert and Visual.
  if (ch == 'i')
  {
    set_mode(EditorMode::Insert);
    return;
  }
  if (ch == 'I')
  {
    move_to_line_smart_start(false);
    set_mode(EditorMode::Insert);
    return;
  }
  if (ch == 'a')
  {
    const std::string &line = buf.line(buf.cursor.y);
    if (!line.empty() && buf.cursor.x < (int)line.size())
      buf.cursor.x = ui_next_grapheme_boundary(line, buf.cursor.x);
    buf.preferred_x = buf.cursor.x;
    set_mode(EditorMode::Insert);
    return;
  }
  if (ch == 'A')
  {
    move_to_line_end(false);
    set_mode(EditorMode::Insert);
    return;
  }
  if (ch == 'o')
  {
    insert_line_below();
    set_mode(EditorMode::Insert);
    return;
  }
  if (ch == 'O')
  {
    insert_line_above();
    set_mode(EditorMode::Insert);
    return;
  }
  if (ch == 'v')
  {
    set_mode(EditorMode::Visual);
    return;
  }
  if (ch == 'V')
  {
    set_mode(EditorMode::VisualLine);
    return;
  }

  // Single-key Normal edits.
  if (ch == 'x')
  {
    const std::string &line = buf.line(buf.cursor.y);
    if (!line.empty() && buf.cursor.x < (int)line.size())
    {
      int end_x = buf.cursor.x;
      for (int i = 0; i < count && end_x < (int)line.size(); i++)
        end_x = ui_next_grapheme_boundary(line, end_x);
      apply_operator_range('d', buf.cursor, {end_x, buf.cursor.y}, false, false);
    }
    return;
  }
  if (ch == 'X')
  {
    if (buf.cursor.x > 0)
    {
      const std::string &line = buf.line(buf.cursor.y);
      int start_x = buf.cursor.x;
      for (int i = 0; i < count && start_x > 0; i++)
        start_x = ui_prev_grapheme_boundary(line, start_x);
      apply_operator_range('d', {start_x, buf.cursor.y}, buf.cursor, false, false);
    }
    return;
  }
  if (ch == 's')
  {
    const std::string &line = buf.line(buf.cursor.y);
    if (!line.empty() && buf.cursor.x < (int)line.size())
    {
      int end_x = buf.cursor.x;
      for (int i = 0; i < count && end_x < (int)line.size(); i++)
        end_x = ui_next_grapheme_boundary(line, end_x);
      apply_operator_range('c', buf.cursor, {end_x, buf.cursor.y}, false, false);
    }
    else
    {
      set_mode(EditorMode::Insert);
    }
    return;
  }
  if (ch == 'S')
  {
    const int end_y = std::min((int)buf.line_count() - 1, buf.cursor.y + count - 1);
    apply_operator_range('c', {0, buf.cursor.y}, {0, end_y}, true, true);
    return;
  }
  if (ch == 'D')
  {
    apply_operator_range('d', buf.cursor, {(int)buf.line(buf.cursor.y).size(), buf.cursor.y}, false, false);
    return;
  }
  if (ch == 'C')
  {
    apply_operator_range('c', buf.cursor, {(int)buf.line(buf.cursor.y).size(), buf.cursor.y}, false, false);
    return;
  }
  if (ch == 'Y')
  {
    apply_operator_range('y', buf.cursor, {(int)buf.line(buf.cursor.y).size(), buf.cursor.y}, false, false);
    return;
  }
  if (ch == '~')
  {
    if (!edit_allowed())
      return;
    std::string &line = buf.line_mut(buf.cursor.y);
    if (!line.empty() && buf.cursor.x < (int)line.size())
    {
      save_state();
      int x = buf.cursor.x;
      for (int i = 0; i < count && x < (int)line.size(); i++)
      {
        unsigned char c = (unsigned char)line[(size_t)x];
        if (std::islower(c))
          line[(size_t)x] = (char)std::toupper(c);
        else if (std::isupper(c))
          line[(size_t)x] = (char)std::tolower(c);
        x = ui_next_grapheme_boundary(line, x);
      }
      buf.cursor.x = clamp_normal_col(line, x);
      buf.mark_edited(buf.cursor.y);
      buf.modified = true;
      if (!buf.filepath.empty())
        notify_lsp_change(buf.filepath);
      clamp_cursor_normal();
    }
    return;
  }
  if (ch == 'J')
  {
    join_lines_selection_or_current(explicit_count > 0 ? std::max(2, explicit_count) : 2);
    clamp_cursor_normal();
    return;
  }
  if (ch == 'p')
  {
    for (int i = 0; i < count; i++)
      put_clipboard(true);
    return;
  }
  if (ch == 'P')
  {
    for (int i = 0; i < count; i++)
      put_clipboard(false);
    return;
  }
  if (ch == 'u')
  {
    for (int i = 0; i < count; i++)
      undo();
    clamp_cursor_normal();
    return;
  }

  // Ex mode & search.
  if (ch == ':')
  {
    open_command_palette(":");
    return;
  }
  if (ch == '/' || ch == '?')
  {
    search.open();
    needs_redraw = true;
    return;
  }
  if (ch == 'n')
  {
    for (int i = 0; i < count; i++)
      search.find_next();
    clamp_cursor_normal();
    return;
  }
  if (ch == 'N')
  {
    for (int i = 0; i < count; i++)
      search.find_prev();
    clamp_cursor_normal();
    return;
  }
  if (ch == '*' || ch == '#')
  {
    int s = 0, e = 0;
    const std::string &line = buf.line(buf.cursor.y);
    if (vim_word_textobject(line, buf.cursor.x, false, true, s, e))
    {
      const std::string word = line.substr((size_t)s, (size_t)(e - s));
      search.open();
      for (char wc : word)
        search.handle_panel_input((unsigned char)wc, false, false);
      search.close();
      if (ch == '*')
        search.find_next();
      else
        search.find_prev();
      clamp_cursor_normal();
    }
    return;
  }
  if (ch == 'K')
  {
    request_lsp_hover();
    return;
  }

  // Motions.
  if (ch == 'h' || ch == 1011 || ch == 127 || ch == 8)
  {
    move_cursor(-count, 0, false);
    clamp_cursor_normal();
    return;
  }
  if (ch == 'l' || ch == 1010)
  {
    move_cursor(count, 0, false);
    clamp_cursor_normal();
    return;
  }
  if (ch == 'j' || ch == 1009)
  {
    move_cursor(0, count, false);
    clamp_cursor_normal(true);
    return;
  }
  if (ch == 'k' || ch == 1008)
  {
    move_cursor(0, -count, false);
    clamp_cursor_normal(true);
    return;
  }
  if (ch == 'w' || ch == 'W')
  {
    for (int i = 0; i < count; i++)
      buf.cursor = vim_next_word_start(buf, buf.cursor, ch == 'W', false);
    clamp_cursor_normal();
    return;
  }
  if (ch == 'b' || ch == 'B')
  {
    for (int i = 0; i < count; i++)
      buf.cursor = vim_prev_word_start(buf, buf.cursor, ch == 'B');
    clamp_cursor_normal();
    return;
  }
  if (ch == 'e' || ch == 'E')
  {
    for (int i = 0; i < count; i++)
      buf.cursor = vim_word_end(buf, buf.cursor, ch == 'E');
    clamp_cursor_normal();
    return;
  }
  if (ch == '0' || ch == 1012)
  {
    move_to_line_start(false);
    clamp_cursor_normal();
    return;
  }
  if (ch == '^' || ch == '_')
  {
    move_to_line_smart_start(false);
    clamp_cursor_normal();
    return;
  }
  if (ch == '$' || ch == 1013)
  {
    move_to_line_end(false);
    buf.preferred_x = 1000000;
    vertical_goal_visual = 1000000;
    clamp_cursor_normal(true);
    return;
  }
  if (ch == 'G')
  {
    record_jump();
    if (explicit_count > 0)
    {
      buf.cursor.y = std::clamp(explicit_count - 1, 0, std::max(0, (int)buf.line_count() - 1));
      buf.cursor.x = first_nonblank_col(buf.line(buf.cursor.y));
    }
    else
    {
      buf.cursor.y = std::max(0, (int)buf.line_count() - 1);
      buf.cursor.x = first_nonblank_col(buf.line(buf.cursor.y));
    }
    clamp_cursor_normal();
    return;
  }
  if (ch == '{' || ch == '}')
  {
    for (int i = 0; i < count; i++)
      buf.cursor = vim_paragraph_motion(buf, buf.cursor, ch == '}');
    clamp_cursor_normal();
    return;
  }
  if (ch == '%')
  {
    jump_to_matching_bracket();
    clamp_cursor_normal();
    return;
  }
  if ((ch == ';' || ch == ',') && modal_find_char != 0)
  {
    const bool fwd = (ch == ';') ? modal_find_forward : !modal_find_forward;
    const int col = vim_find_char_on_line(
        buf.line(buf.cursor.y), buf.cursor.x, modal_find_char, fwd, modal_find_till, count);
    if (col >= 0)
    {
      buf.cursor.x = col;
      clamp_cursor_normal();
    }
    return;
  }
  if (ch == 1015)
  {
    move_cursor(0, -10 * count, false);
    clamp_cursor_normal(true);
    return;
  }
  if (ch == 1016)
  {
    move_cursor(0, 10 * count, false);
    clamp_cursor_normal(true);
    return;
  }
  if ((ch == '\n' || ch == 13) && compile_buffer_focused())
  {
    compile_jump_from_row(buf.cursor.y);
    return;
  }
  if (ch == '\n' || ch == 13)
  {
    move_cursor(0, count, false);
    buf.cursor.x = first_nonblank_col(buf.line(buf.cursor.y));
    clamp_cursor_normal();
    return;
  }
  (void)is_shift;
}

void Editor::handle_visual_input(int ch, bool is_ctrl, bool is_shift, bool is_alt)
{
  auto &buf = get_buffer();

  auto finish_motion = [&](bool keep_goal = false)
  {
    if (buf.line_count() == 0)
      return;
    buf.cursor.y = std::clamp(buf.cursor.y, 0, (int)buf.line_count() - 1);
    buf.cursor.x = clamp_normal_col(buf.line(buf.cursor.y), buf.cursor.x);
    if (keep_goal)
    {
      vertical_goal_buf = get_pane().buffer_id;
      vertical_goal_line = buf.cursor.y;
      vertical_goal_col = buf.cursor.x;
    }
    else
    {
      buf.preferred_x = buf.cursor.x;
      vertical_goal_visual = -1;
    }
    sync_visual_selection();
    ensure_cursor_visible();
    needs_redraw = true;
  };

  auto move_visual_vertical = [&](int dy)
  {
    move_cursor(0, dy, false);
    finish_motion(true);
  };

  if (ch == 27)
  {
    set_mode(EditorMode::Normal);
    return;
  }

  if (is_ctrl && !is_alt)
  {
    const int count = std::max(1, modal_count);
    if (ch == 'd' || ch == 'D')
    {
      reset_modal_pending();
      const int half = std::max(1, pane_viewport_h(get_pane()) / 2);
      move_visual_vertical(half * count);
      return;
    }
    if (ch == 'u' || ch == 'U')
    {
      reset_modal_pending();
      const int half = std::max(1, pane_viewport_h(get_pane()) / 2);
      move_visual_vertical(-half * count);
      return;
    }
    return;
  }

  if (is_alt)
    return;

  // Pending f/F/t/T in Visual mode.
  if (modal_operator == 'f' || modal_operator == 'F' || modal_operator == 't'
      || modal_operator == 'T')
  {
    const bool forward = (modal_operator == 'f' || modal_operator == 't');
    const bool till = (modal_operator == 't' || modal_operator == 'T');
    const int count = std::max(1, modal_count);
    reset_modal_pending();
    if (ch >= 32 && ch < 127)
    {
      modal_find_char = (char)ch;
      modal_find_forward = forward;
      modal_find_till = till;
      const int col =
          vim_find_char_on_line(buf.line(buf.cursor.y), buf.cursor.x, (char)ch, forward, till, count);
      if (col >= 0)
      {
        buf.cursor.x = col;
        finish_motion();
      }
    }
    return;
  }

  // Pending text object in Visual mode (viw, va", vi(, vaf, ...).
  if (modal_textobj_mod == 'i' || modal_textobj_mod == 'a')
  {
    const bool inner = (modal_textobj_mod == 'i');
    reset_modal_pending();
    const std::string &line = buf.line(buf.cursor.y);
    Cursor lo{}, hi{};
    bool ok = false;
    if (ch == 'w' || ch == 'W')
    {
      int s = 0, e = 0;
      if (vim_word_textobject(line, buf.cursor.x, ch == 'W', inner, s, e))
      {
        lo = {s, buf.cursor.y};
        hi = {ui_prev_grapheme_boundary(line, e), buf.cursor.y};
        ok = true;
      }
    }
    else if (ch == '"' || ch == '\'' || ch == '`')
    {
      auto r = QuoteTextObject::find_inner_range(line, buf.cursor.x, (char)ch);
      if (r.found)
      {
        const int s = inner ? r.inner_start : r.open;
        const int e = inner ? r.inner_end : (r.close + 1);
        if (e > s)
        {
          lo = {s, buf.cursor.y};
          hi = {ui_prev_grapheme_boundary(line, e), buf.cursor.y};
          ok = true;
        }
      }
    }
    else
    {
      char open_ch = 0, close_ch = 0;
      if (ch == '(' || ch == ')' || ch == 'b')
      {
        open_ch = '(';
        close_ch = ')';
      }
      else if (ch == '[' || ch == ']')
      {
        open_ch = '[';
        close_ch = ']';
      }
      else if (ch == '{' || ch == '}' || ch == 'B')
      {
        open_ch = '{';
        close_ch = '}';
      }
      else if (ch == '<' || ch == '>')
      {
        open_ch = '<';
        close_ch = '>';
      }
      if (open_ch != 0 && vim_pair_textobject(buf, buf.cursor, open_ch, close_ch, inner, lo, hi))
      {
        const std::string &hi_line = buf.line(hi.y);
        if (hi.x > 0)
          hi.x = ui_prev_grapheme_boundary(hi_line, hi.x);
        ok = true;
      }
      else
      {
        std::string ts_kind;
        if (ch == 'f')
          ts_kind = "function";
        else if (ch == 'c')
          ts_kind = "class";
        else if (ch == 'a')
          ts_kind = "argument";
        else if (ch == 's')
          ts_kind = "statement";
        if (!ts_kind.empty() && select_textobject(ts_kind, inner) && buf.selection.active)
        {
          lo = buf.selection.start;
          hi = buf.selection.end;
          const std::string &hi_line = buf.line(hi.y);
          if (hi.x > 0)
            hi.x = ui_prev_grapheme_boundary(hi_line, hi.x);
          ok = true;
        }
      }
    }
    if (ok)
    {
      mode = EditorMode::Visual;
      visual_anchor = lo;
      buf.cursor = hi;
      finish_motion();
    }
    return;
  }

  // Pending g in Visual mode (gg, gc).
  if (modal_operator == 'g')
  {
    const int explicit_count = modal_count;
    reset_modal_pending();
    if (ch == 'g')
    {
      buf.cursor.y = explicit_count > 0
                         ? std::clamp(explicit_count - 1, 0, std::max(0, (int)buf.line_count() - 1))
                         : 0;
      buf.cursor.x = 0;
      finish_motion();
    }
    else if (ch == 'c')
    {
      sync_visual_selection();
      toggle_comment();
      set_mode(EditorMode::Normal);
    }
    return;
  }

  // Counts in Visual mode.
  if (ch >= '1' && ch <= '9')
  {
    modal_count = std::min(999, modal_count * 10 + (ch - '0'));
    needs_redraw = true;
    return;
  }
  if (ch == '0' && modal_count > 0)
  {
    modal_count = std::min(999, modal_count * 10);
    needs_redraw = true;
    return;
  }

  if (ch == 'i' || ch == 'a')
  {
    modal_textobj_mod = (char)ch;
    needs_redraw = true;
    return;
  }
  if (ch == 'g' || ch == 'f' || ch == 'F' || ch == 't' || ch == 'T')
  {
    modal_operator = (char)ch;
    needs_redraw = true;
    return;
  }

  const int explicit_count = modal_count;
  const int count = std::max(1, modal_count);
  reset_modal_pending();

  // Mode toggles.
  if (ch == 'v')
  {
    set_mode(mode == EditorMode::Visual ? EditorMode::Normal : EditorMode::Visual);
    return;
  }
  if (ch == 'V')
  {
    set_mode(mode == EditorMode::VisualLine ? EditorMode::Normal : EditorMode::VisualLine);
    return;
  }
  if (ch == 'o' || ch == 'O')
  {
    std::swap(visual_anchor, buf.cursor);
    finish_motion();
    return;
  }

  // Visual actions on selection.
  if (ch == 'y' || ch == 'Y')
  {
    sync_visual_selection();
    const bool linewise = (mode == EditorMode::VisualLine);
    const int lo_y = std::min(visual_anchor.y, buf.cursor.y);
    const int hi_y = std::max(visual_anchor.y, buf.cursor.y);
    const Cursor lo = buf.selection.start;
    if (linewise)
    {
      buf.cursor = {0, lo_y};
      yank_lines_at_cursor(hi_y - lo_y + 1);
      clipboard_linewise = true;
    }
    else
    {
      copy();
      clipboard_linewise = false;
      buf.cursor = lo;
      set_message("Yanked");
    }
    set_mode(EditorMode::Normal);
    return;
  }
  if (ch == 'd' || ch == 'x' || ch == 127 || ch == 1001)
  {
    sync_visual_selection();
    if (mode == EditorMode::VisualLine)
    {
      const int lo_y = std::min(visual_anchor.y, buf.cursor.y);
      const int hi_y = std::max(visual_anchor.y, buf.cursor.y);
      clear_selection();
      buf.cursor = {0, lo_y};
      delete_lines_at_cursor(hi_y - lo_y + 1);
      clipboard_linewise = true;
    }
    else
    {
      copy();
      clipboard_linewise = false;
      delete_selection();
    }
    set_mode(EditorMode::Normal);
    return;
  }
  if (ch == 'c' || ch == 's')
  {
    sync_visual_selection();
    if (mode == EditorMode::VisualLine)
    {
      if (!edit_allowed())
        return;
      const int lo_y = std::min(visual_anchor.y, buf.cursor.y);
      const int hi_y = std::max(visual_anchor.y, buf.cursor.y);
      save_state();
      std::string yanked;
      for (int y = lo_y; y <= hi_y; y++)
      {
        if (y > lo_y)
          yanked += '\n';
        yanked += buf.line(y);
      }
      set_clipboard_text(yanked);
      clipboard_linewise = true;
      buf.replace_lines(lo_y, hi_y - lo_y + 1, {""});
      buf.cursor = {0, lo_y};
      buf.modified = true;
      if (!buf.filepath.empty())
        notify_lsp_change(buf.filepath);
      set_mode(EditorMode::Insert);
    }
    else
    {
      copy();
      clipboard_linewise = false;
      delete_selection();
      set_mode(EditorMode::Insert);
    }
    return;
  }
  if (ch == 'p' || ch == 'P')
  {
    sync_visual_selection();
    paste();
    set_mode(EditorMode::Normal);
    return;
  }
  if (ch == '>')
  {
    sync_visual_selection();
    indent_selection();
    set_mode(EditorMode::Normal);
    return;
  }
  if (ch == '<')
  {
    sync_visual_selection();
    outdent_selection();
    set_mode(EditorMode::Normal);
    return;
  }
  if (ch == 'u')
  {
    sync_visual_selection();
    transform_selection_lowercase();
    set_mode(EditorMode::Normal);
    return;
  }
  if (ch == 'U')
  {
    sync_visual_selection();
    transform_selection_uppercase();
    set_mode(EditorMode::Normal);
    return;
  }
  if (ch == 'J')
  {
    sync_visual_selection();
    join_lines_selection_or_current();
    set_mode(EditorMode::Normal);
    return;
  }
  if (ch == ':')
  {
    open_command_palette(":");
    return;
  }

  // Visual motions.
  if (ch == 'h' || ch == 1011)
  {
    const std::string &line = buf.line(buf.cursor.y);
    for (int i = 0; i < count && buf.cursor.x > 0; i++)
      buf.cursor.x = ui_prev_grapheme_boundary(line, buf.cursor.x);
    finish_motion();
    return;
  }
  if (ch == 'l' || ch == 1010)
  {
    const std::string &line = buf.line(buf.cursor.y);
    for (int i = 0; i < count && buf.cursor.x < (int)line.size(); i++)
      buf.cursor.x = ui_next_grapheme_boundary(line, buf.cursor.x);
    finish_motion();
    return;
  }
  if (ch == 'j' || ch == 1009)
  {
    move_visual_vertical(count);
    return;
  }
  if (ch == 'k' || ch == 1008)
  {
    move_visual_vertical(-count);
    return;
  }
  if (ch == 'w' || ch == 'W')
  {
    for (int i = 0; i < count; i++)
      buf.cursor = vim_next_word_start(buf, buf.cursor, ch == 'W', false);
    finish_motion();
    return;
  }
  if (ch == 'b' || ch == 'B')
  {
    for (int i = 0; i < count; i++)
      buf.cursor = vim_prev_word_start(buf, buf.cursor, ch == 'B');
    finish_motion();
    return;
  }
  if (ch == 'e' || ch == 'E')
  {
    for (int i = 0; i < count; i++)
      buf.cursor = vim_word_end(buf, buf.cursor, ch == 'E');
    finish_motion();
    return;
  }
  if (ch == '0' || ch == 1012)
  {
    buf.cursor.x = 0;
    finish_motion();
    return;
  }
  if (ch == '^' || ch == '_')
  {
    buf.cursor.x = first_nonblank_col(buf.line(buf.cursor.y));
    finish_motion();
    return;
  }
  if (ch == '$' || ch == 1013)
  {
    buf.cursor.x = normal_last_col(buf.line(buf.cursor.y));
    buf.preferred_x = 1000000;
    vertical_goal_visual = 1000000;
    finish_motion(true);
    return;
  }
  if (ch == 'G')
  {
    buf.cursor.y = explicit_count > 0
                       ? std::clamp(explicit_count - 1, 0, std::max(0, (int)buf.line_count() - 1))
                       : std::max(0, (int)buf.line_count() - 1);
    finish_motion();
    return;
  }
  if (ch == '{' || ch == '}')
  {
    for (int i = 0; i < count; i++)
      buf.cursor = vim_paragraph_motion(buf, buf.cursor, ch == '}');
    finish_motion();
    return;
  }
  if (ch == '%')
  {
    jump_to_matching_bracket();
    finish_motion();
    return;
  }
  if ((ch == ';' || ch == ',') && modal_find_char != 0)
  {
    const bool fwd = (ch == ';') ? modal_find_forward : !modal_find_forward;
    const int col = vim_find_char_on_line(
        buf.line(buf.cursor.y), buf.cursor.x, modal_find_char, fwd, modal_find_till, count);
    if (col >= 0)
    {
      buf.cursor.x = col;
      finish_motion();
    }
    return;
  }
  if (ch == 1015)
  {
    move_visual_vertical(-10 * count);
    return;
  }
  if (ch == 1016)
  {
    move_visual_vertical(10 * count);
    return;
  }
  (void)is_shift;
}

void Editor::handle_insert_input(int ch, bool is_ctrl, bool is_shift, bool is_alt)
{
  if (is_plain_ctrl_c(ch, is_ctrl, is_shift, is_alt))
  {
    set_mode(EditorMode::Normal);
    return;
  }
  if (ch == 27)
  {
    set_mode(EditorMode::Normal);
    return;
  }
  // The workspace strip's keys (Alt+1..9 and friends, jump-to-buffer mode):
  // first, so a jump letter is never read as a command of its own.
  if (handle_tabline_key(ch, is_ctrl, is_shift, is_alt))
  {
    return;
  }

  // An image tab's buffer is only an empty placeholder (see open_file). Letting
  // an edit key through would type into that placeholder, and the next save
  // would write it over the picture; navigation pans the preview instead of a
  // cursor. Everything that is neither editing nor scrolling falls through to
  // the normal handling, so the global shortcuts still work here.
  const bool image_buffer = current_buffer >= 0 && current_buffer < (int)buffers.size()
                            && image_viewer.is_image_file(buffers[(size_t)current_buffer].filepath);
  if (image_buffer && !is_ctrl && !is_alt)
  {
    int scroll_lines = 0;
    if (ch == 1008 || ch == 'k' || ch == 'K')
    {
      scroll_lines = -1;
    }
    else if (ch == 1009 || ch == 'j' || ch == 'J')
    {
      scroll_lines = 1;
    }
    else if (ch == 1015)
    {
      scroll_lines = -10;
    }
    else if (ch == 1016)
    {
      scroll_lines = 10;
    }
    else if (ch == 1012)
    {
      image_viewer.set_preview_scroll(0);
      needs_redraw = true;
      return;
    }
    else if (ch == 1013)
    {
      image_viewer.set_preview_scroll(image_viewer.preview_content_rows());
      needs_redraw = true;
      return;
    }
    if (scroll_lines != 0)
    {
      image_viewer.scroll_preview(scroll_lines);
      needs_redraw = true;
      return;
    }

    const bool editing_key = ch == '\n' || ch == 13 || ch == '\t' || ch == 9 || ch == 127 || ch == 8
                             || ch == 1001 || ch == 1017 || (ch >= 32 && ch < 1000);
    if (editing_key)
    {
      return;
    }
  }

  // The popup owns the bare arrows, Enter, Tab and Esc while it is up. A
  // chord is not one of those: Ctrl+Up/Down still scrolls the view (and
  // Ctrl+Left/Right still moves by word) instead of stepping the selection.
  if (lsp_completion_visible && !is_ctrl && !is_alt)
  {
    if (ch == 1008)
    {
      lsp_completion_selected = std::max(0, lsp_completion_selected - 1);
      update_lsp_completion_ghost();
      needs_redraw = true;
      return;
    }
    if (ch == 1009)
    {
      lsp_completion_selected =
          std::min(std::max(0, (int)lsp_completion_items.size() - 1), lsp_completion_selected + 1);
      update_lsp_completion_ghost();
      needs_redraw = true;
      return;
    }
    if (ch == '\n' || ch == 13 || ch == '\t' || ch == 9)
    {
      if (apply_selected_lsp_completion())
      {
        needs_redraw = true;
      }
      return;
    }
    if (ch == 27)
    {
      hide_lsp_completion();
      hide_lsp_signature();
      return;
    }
  }

  const bool modified_enter = (is_ctrl || is_alt) && (ch == '\n' || ch == 13);
  if (modified_enter)
  {
    hide_lsp_completion();
    if (is_shift)
    {
      insert_line_above();
    }
    else
    {
      insert_line_below();
    }
    return;
  }

  if (is_ctrl && is_shift && (ch == 'l' || ch == 'L'))
  {
    select_current_line();
    return;
  }
  if (is_ctrl && is_shift && (ch == 's' || ch == 'S'))
  {
    int saved = 0;
    for (int i = 0; i < (int)buffers.size(); i++)
    {
      if (!buffers[i].filepath.empty() && buffers[i].modified && save_buffer_at(i, false))
      {
        saved++;
      }
    }
    if (saved > 0)
    {
      set_message("Saved " + std::to_string(saved) + " file(s)");
    }
    else
    {
      set_message("No modified saved files");
    }
    needs_redraw = true;
    return;
  }
  if (is_ctrl && is_shift && (ch == 't' || ch == 'T'))
  {
    reopen_last_closed_buffer();
    return;
  }
  if (is_ctrl && is_shift && (ch == 'u' || ch == 'U'))
  {
    transform_selection_uppercase();
    return;
  }
  if (is_ctrl && is_shift && (ch == 'n' || ch == 'N'))
  {
    transform_selection_lowercase();
    return;
  }
  if (is_ctrl && is_shift && (ch == 'f' || ch == 'F'))
  {
    hide_lsp_completion();
    if (search.open_scoped_replace_from_selection())
    {
      return;
    }
    show_project_search();
    return;
  }
  if (is_ctrl && is_shift && (ch == 'd' || ch == 'D'))
  {
    duplicate_line();
    return;
  }
  if (is_ctrl && is_shift && (ch == 'o' || ch == 'O'))
  {
    hide_lsp_completion();
    show_symbol_picker();
    return;
  }
  if (is_ctrl && is_shift && (ch == 'm' || ch == 'M'))
  {
    hide_lsp_completion();
    show_diagnostics_picker();
    return;
  }
  if (is_ctrl && is_shift && (ch == 'r' || ch == 'R'))
  {
    // Rename the symbol under the cursor: helix's Space+r prompt.
    open_rename_prompt();
    return;
  }
  if (is_ctrl && is_shift && (ch == 'w' || ch == 'W'))
  {
    // Workspace symbols / workspace diagnostics: the project-wide versions of
    // Ctrl+Shift+O and Ctrl+Shift+M.
    hide_lsp_completion();
    show_workspace_symbols_picker();
    return;
  }
  if (is_ctrl && is_shift && (ch == 'x' || ch == 'X'))
  {
    hide_lsp_completion();
    show_workspace_diagnostics_picker();
    return;
  }
  // Ctrl+Shift+Z is redo wherever Ctrl+Y is. It has to be tested before the
  // Ctrl block below, which reads a bare 'z' as undo -- and it only arrives
  // apart from Ctrl+Z on terminals that report modifiers distinctly (kitty
  // protocol); elsewhere both are the same 0x1a byte, so this is an extra
  // binding rather than a replacement for Ctrl+Y.
  if (is_ctrl && is_shift && (ch == 'z' || ch == 'Z'))
  {
    redo();
    needs_redraw = true;
    return;
  }
  // Ctrl+Tab / Ctrl+Shift+Tab: cycle pane-local tabs.
  if (is_ctrl && (ch == '\t' || ch == 9))
  {
    if (is_shift)
    {
      if (cycle_local_tab(-1))
      {
        return;
      }
    }
    else
    {
      if (cycle_local_tab(1))
      {
        return;
      }
    }
  }
  if (is_ctrl && ch == 1017)
  { // Shift+Tab code path
    if (cycle_local_tab(-1))
    {
      return;
    }
  }

  if (is_ctrl)
  {
    switch (ch)
    {
    case 'o':
    case 'O':
      // Ctrl+O / Ctrl+I walk the jumplist. Ctrl+I is only distinguishable from
      // Tab where the terminal reports modifiers distinctly (kitty protocol);
      // 0x09 never arrives with the ctrl flag, so Tab keeps inserting.
      jump_back();
      return;
    case 'i':
    case 'I':
      jump_forward();
      return;
    case 'q':
    case 'Q':
    {
      if (panes.size() > 1)
      {
        close_pane();
      }
      else
      {
        bool unsaved = false;
        for (const auto &b : buffers)
        {
          if (b.modified)
          {
            unsaved = true;
            break;
          }
        }
        if (unsaved)
        {
          show_quit_prompt = true;
          needs_redraw = true;
        }
        else
        {
          running = false;
        }
      }
      return;
    }
    case 's':
    case 'S':
      save_file();
      needs_redraw = true;
      return;
    case 'z':
    case 'Z':
      undo();
      needs_redraw = true;
      return;
    case 'y':
    case 'Y':
      redo();
      needs_redraw = true;
      return;
    case 'a':
    case 'A':
      select_all();
      needs_redraw = true;
      return;
    case 'c':
    case 'C':
      set_mode(EditorMode::Normal);
      return;
    case 'x':
    case 'X':
      hide_lsp_completion();
      cut();
      set_message("Cut");
      return;
    case 'v':
    case 'V':
      hide_lsp_completion();
      paste();
      return;
    case 'b':
    case 'B':
      toggle_sidebar();
      return;
    case 'e':
    case 'E':
      telescope.open(telescope_launch_root());
      telescope.scan_async(task_queue_.get(), [this] { needs_redraw = true; });
      needs_redraw = true;
      return;
    case 'f':
    case 'F':
      hide_lsp_completion();
      search.open();
      needs_redraw = true;
      return;
    case 'r':
    case 'R':
      show_command_palette = true;
      command_palette_query = "openrecent ";
      command_palette_results.clear();
      command_palette_selected = 0;
      command_palette_theme_mode = false;
      command_palette_theme_original.clear();
      refresh_command_palette();
      needs_redraw = true;
      return;
    case 'g':
    case 'G':
      show_command_palette = true;
      command_palette_query = "line ";
      command_palette_results.clear();
      command_palette_selected = 0;
      command_palette_theme_mode = false;
      command_palette_theme_original.clear();
      refresh_command_palette();
      needs_redraw = true;
      return;
    case 'p':
    case 'P':
      toggle_command_palette();
      needs_redraw = true;
      return;
    case 'm':
    case 'M':
      toggle_minimap();
      needs_redraw = true;
      return;
    case 't':
    case 'T':
      open_theme_chooser();
      needs_redraw = true;
      return;
    case 'd':
    case 'D':
      select_next_occurrence();
      return;
    case 'k':
    case 'K':
      delete_line();
      return;
    case '/':
    case '?':
    case 31:
    case '_': // terminals report Ctrl+/ as byte 0x1f, decoded as Ctrl+_
      toggle_comment();
      return;
    case 'h':
    case 'H':
    case 'w':
    case 'W':
      delete_word_backward();
      return;
    case 127:
    case 8:
    case 23:
      delete_word_backward();
      return;
    case 1001:
      delete_word_forward();
      return;
    // Ctrl+Left / Ctrl+Right (Shift extends) are the word motions every other
    // editor answers this chord with, and the hand is already on the arrow
    // keys: the same movement Alt+H / Alt+L make. This is where the chord has
    // to be claimed, ahead of the bare arrows below, which would otherwise
    // take it as a plain one-cell step; the pane-resize block in dispatch.cpp
    // runs first and claims the same arrows, which is why that one is gated on
    // Shift (Ctrl+Shift+Arrow) and these are not. Deleting a word is
    // Ctrl+Delete / Ctrl+Backspace (case 1001), so the arrows stay free to
    // move.
    case 1010:
      hide_lsp_completion();
      move_word_forward(is_shift);
      return;
    case 1011:
      hide_lsp_completion();
      move_word_backward(is_shift);
      return;
    // Ctrl+Up / Ctrl+Down scroll the view a line at a time and leave the caret
    // where it is: reading through a file without losing the place, the wheel's
    // gesture with the hand still on the keys (and the same animation). The
    // caret walking out of the viewport is expected here -- the next movement
    // pulls the view back to it -- which is why this is not move_cursor.
    case 1008:
      hide_lsp_completion();
      if (scroll_view_smooth(-1, SmoothScroll::kWheelDurationMs))
      {
        needs_redraw = true;
      }
      return;
    case 1009:
      hide_lsp_completion();
      if (scroll_view_smooth(1, SmoothScroll::kWheelDurationMs))
      {
        needs_redraw = true;
      }
      return;
    // Ctrl+Home / Ctrl+End reach the file's ends (Shift selects): the vertical
    // counterpart of the pair above, and the chord the same editors use.
    case 1012:
      hide_lsp_completion();
      move_to_file_start(is_shift);
      return;
    case 1013:
      hide_lsp_completion();
      move_to_file_end(is_shift);
      return;
    case ' ':
      request_lsp_completion(true);
      return;
    }
    return;
  }

  // Some terminals send Ctrl+Space as NUL without the ctrl modifier flag.
  if (ch == 0)
  {
    request_lsp_completion(true);
    return;
  }

  if (ch == 27)
  {
    hide_lsp_completion();
    hide_lsp_signature();
    auto &buf = get_buffer();
    if (!buf.extra_carets.empty())
    {
      clear_extra_carets();
      return;
    }
    if (buf.selection.active)
    {
      clear_selection();
      needs_redraw = true;
    }
    return;
  }

  // Terminal fallback mappings for control bytes that may arrive without the
  // ctrl modifier bit on some terminals.
  if (ch == 19)
  { // Ctrl+S
    hide_lsp_completion();
    save_file();
    needs_redraw = true;
    return;
  }

  // Terminal fallback mappings for Ctrl+Backspace / Ctrl+/
  if (ch == 23)
  {
    hide_lsp_completion();
    delete_word_backward();
    return;
  }
  if (ch == 31)
  { // Ctrl+/ arriving as a raw control byte (no modifier flag)
    hide_lsp_completion();
    toggle_comment();
    return;
  }

  // VSCode-like line move shortcut.

  // Power user action shortcuts (modeless-friendly).
  if (is_alt && (ch == 'w' || ch == 'W'))
  {
    close_buffer();
    return;
  }
  if (is_alt && ch == 'g')
  {
    move_to_file_start(false);
    return;
  }
  if (is_alt && ch == 'G')
  {
    move_to_file_end(false);
    return;
  }
  if (is_alt && (ch == 'i' || ch == 'I'))
  {
    move_to_line_smart_start(false);
    return;
  }
  if (is_alt && (ch == 'a' || ch == 'A'))
  {
    move_to_line_end(false);
    return;
  }
  if (is_alt && (ch == 'h' || ch == 'H'))
  {
    move_word_backward(false);
    return;
  }
  if (is_alt && (ch == 'l' || ch == 'L'))
  {
    move_word_forward(false);
    return;
  }
  // Alt+D is the delete operator of the keymap grammar (see
  // runtime/lua/features/keymaps.lua); deleting a line is Alt+D l. Alt+Shift+D
  // below still duplicates the line.
  if (is_alt && ch == 'D')
  { // convenience: duplicate current line
    duplicate_line();
    return;
  }
  if (is_alt && (ch == 'n' || ch == 'N'))
  {
    create_new_buffer();
    needs_redraw = true;
    return;
  }
  if (is_alt && (ch == 's' || ch == 'S'))
  {
    save_file();
    needs_redraw = true;
    return;
  }
  if (is_alt && (ch == 'f' || ch == 'F'))
  {
    search.toggle();
    needs_redraw = true;
    return;
  }
  if (is_alt && ch == 'e')
  {
    goto_next_diagnostic(1);
    return;
  }
  if (is_alt && ch == 'E')
  {
    goto_next_diagnostic(-1);
    return;
  }
  if (is_alt && (ch == 'p' || ch == 'P'))
  {
    toggle_command_palette();
    needs_redraw = true;
    return;
  }
  if (is_alt && (ch == 'b' || ch == 'B'))
  {
    toggle_sidebar();
    return;
  }
  if (is_alt && (ch == 'm' || ch == 'M'))
  {
    toggle_minimap();
    needs_redraw = true;
    return;
  }
  if (is_alt && (ch == 't' || ch == 'T'))
  {
    open_theme_chooser();
    needs_redraw = true;
    return;
  }
  if (is_alt && ch == 'u')
  {
    transform_selection_uppercase();
    return;
  }
  if (is_alt && ch == 'U')
  {
    transform_selection_lowercase();
    return;
  }
  if (is_alt && (ch == 'o' || ch == 'O'))
  {
    sort_selected_lines();
    return;
  }

  // VSCode-like line move shortcut.
  if (is_alt && ch == 1008)
  {
    move_line_up();
    return;
  }
  if (is_alt && ch == 1009)
  {
    move_line_down();
    return;
  }

  if (ch == 1008)
  {
    hide_lsp_completion();
    move_cursor(0, -1, is_shift);
    return;
  }
  if (ch == 1009)
  {
    hide_lsp_completion();
    move_cursor(0, 1, is_shift);
    return;
  }
  if (ch == 1010)
  {
    hide_lsp_completion();
    move_cursor(1, 0, is_shift);
    return;
  }
  if (ch == 1011)
  {
    hide_lsp_completion();
    move_cursor(-1, 0, is_shift);
    return;
  }
  if (ch == 1012)
  {
    hide_lsp_completion();
    move_to_line_smart_start(is_shift);
    return;
  }
  if (ch == 1013)
  {
    hide_lsp_completion();
    move_to_line_end(is_shift);
    return;
  }
  if (ch == 1015)
  {
    hide_lsp_completion();
    hide_lsp_signature();
    move_cursor(0, -10, is_shift);
    return;
  }
  if (ch == 1016)
  {
    hide_lsp_completion();
    hide_lsp_signature();
    move_cursor(0, 10, is_shift);
    return;
  }

  // Alt+Backspace takes the word the caret is sitting on, where Ctrl+Backspace
  // (and Alt+D W) eat to the boundary. The Lua keymap registers the same chord,
  // so this is the fallback when no plugin config is loaded.
  if (is_alt && (ch == 127 || ch == 8))
  {
    hide_lsp_completion();
    delete_word_at_cursor();
    return;
  }

  if (ch == 127 || ch == 8)
  {
    bool had_completion = lsp_completion_visible;
    delete_char(false);
    needs_redraw = true;
    // Deleting inside the argument list can move the caret to a different
    // parameter: re-ask so the popup keeps the right one highlighted.
    if (lsp_signature_visible)
    {
      request_lsp_signature_help();
    }
    if (had_completion && refresh_lsp_completion_filter())
    {
      request_lsp_completion(false, '_');
    }
    else
    {
      hide_lsp_completion();
      request_lsp_completion(false, '_');
    }
    return;
  }
  if (ch == 1001)
  {
    hide_lsp_completion();
    delete_char(true);
    needs_redraw = true;
    return;
  }

  // The compilation buffer is a list of locations: Enter on a row jumps to the
  // one it names, the way RET does in Emacs' own *compilation* buffer.
  if ((ch == '\n' || ch == 13) && !is_ctrl && !is_alt && compile_buffer_focused())
  {
    compile_jump_from_row(get_buffer().cursor.y);
    return;
  }

  if (ch == '\n' || ch == 13)
  {
    hide_lsp_completion();
    new_line();
    needs_redraw = true;
    return;
  }

  if (ch == '\t' || ch == 9)
  {
    hide_lsp_completion();
    apply_default_tab();
    return;
  }

  // Shift+Tab (terminal escape \e[Z mapped in terminal.cpp)
  if (ch == 1017)
  {
    hide_lsp_completion();
    apply_default_shift_tab();
    return;
  }

  // A bare printable key is text. A chord is not: Alt+X must not type "x"
  // just because no keybind claims the chord, and neither must Ctrl+X when the
  // terminal reports it as a plain code point with the modifier attached
  // (kitty CSI-u does exactly that, for every Ctrl+letter the editor has not
  // bound). Shift is deliberately not excluded -- Shift+1 is "!".
  if (!is_ctrl && !is_alt && ch >= 32 && ch < 1000)
  {
    auto &buf = get_buffer();
    // A pair opener is the one key that does not mean "replace what I marked":
    // over a selection it puts the pair around it, and insert_char does the
    // insert. Deleting the selection here first (as every other printable key
    // does) is what used to reduce that selection to the single typed
    // character, which is the opposite of what quoting or bracketing a word is
    // asked for.
    const bool wraps_selection = buf.selection.active && AutoClose::should_auto_close((char)ch);
    if (buf.selection.active && !wraps_selection)
    {
      delete_selection();
    }
    bool had_completion = lsp_completion_visible;
    bool inserted_html_closing_tag = insert_char((char)ch);
    char typed = (char)ch;

    if (wraps_selection)
    {
      // The pair went around the marked text, so no call is being opened and no
      // word is being completed: none of what follows a typed key applies. The
      // closer is where a closer belongs -- the next `)` steps over it.
      hide_lsp_completion();
      needs_redraw = true;
      return;
    }

    if (inserted_html_closing_tag)
    {
      hide_lsp_completion();
      needs_redraw = true;
      return;
    }

    bool trigger_completion = std::isalnum((unsigned char)typed) || typed == '_' || typed == '.'
                              || typed == ':' || typed == '>' || typed == '<' || typed == '/';
    if (trigger_completion)
    {
      if (had_completion)
      {
        refresh_lsp_completion_filter();
      }
      request_lsp_completion(false, typed);
      // Typing the first argument of a call the editor auto-closed (or the
      // caret was moved back into an existing '(' ... ')') has no '(' or ','
      // keystroke left to trigger on - surface the popup from the argument
      // text itself when the caret is inside an open call.
      refresh_lsp_signature_if_in_call();
    }
    else
    {
      hide_lsp_completion();
      // Signature help rides along the call syntax: an open paren starts a
      // call, each comma advances the highlighted parameter, and the closing
      // paren dismisses the popup.
      if (typed == '(')
      {
        request_lsp_signature_help('(');
      }
      else if (typed == ')')
      {
        hide_lsp_signature();
      }
      else if (typed == ',')
      {
        request_lsp_signature_help(',');
      }
    }
    needs_redraw = true;
    return;
  }
}

// ---------------------------------------------------------------------------
// The status-line prompt (the minibuffer)
// ---------------------------------------------------------------------------
//
// Emacs' minibuffer, kept on the editor's own last row. The ex commands are
// the way in -- :compile asks what to build ("Compile command: make -j8"),
// :isearch starts an incremental search ("I-search: main"), :findfile asks for
// a file ("Find file: src/render/frame.cpp") -- and the Alt+Q family in
// runtime/lua/features/keymaps.lua is the chord onto the same three (Alt+Q c /
// Alt+Q s / Alt+Q f, with Alt+Q k stopping a build).
// The prompt owns the row and the keyboard while it is up, and what was typed
// goes to the command that opened it -- which is why the compile prompt holds
// any shell command at all: the editor never parses it, the shell does.
//
// The keys are read here rather than in the buffer's editing path because a
// prompt is an input surface: Enter submits, Esc abandons, Tab completes, and
// every printable byte extends the input at the caret.

void Editor::open_minibuffer(MinibufferKind kind,
                             const std::string &label,
                             const std::string &prefill)
{
  show_minibuffer = true;
  minibuffer_kind = kind;
  minibuffer_label = label;
  minibuffer_input = prefill;
  minibuffer_cursor = (int)prefill.size();
  minibuffer_matches.clear();
  minibuffer_selected = 0;
  isearch_failed = false;
  needs_redraw = true;
}

void Editor::close_minibuffer()
{
  show_minibuffer = false;
  minibuffer_kind = MINIBUFFER_NONE;
  minibuffer_label.clear();
  minibuffer_input.clear();
  minibuffer_cursor = 0;
  minibuffer_matches.clear();
  minibuffer_selected = 0;
  needs_redraw = true;
}

void Editor::open_compile_prompt()
{
  open_minibuffer(MINIBUFFER_COMPILE, "Compile command: ", default_compile_command());
}

void Editor::open_find_file_prompt()
{
  open_minibuffer(MINIBUFFER_FIND_FILE, "Find file: ");
}

void Editor::open_isearch_prompt()
{
  if (buffers.empty())
  {
    return;
  }
  FileBuffer &buf = get_buffer();
  // Where Esc puts the caret back, and where a changed query searches from:
  // the incremental search restarts at the origin on every keystroke, so
  // deleting a character walks back to the shorter query's match.
  isearch_origin_line = buf.cursor.y;
  isearch_origin_col = buf.cursor.x;
  isearch_origin_scroll = buf.scroll_offset;
  open_minibuffer(MINIBUFFER_ISEARCH, isearch_regex ? "Regexp I-search: " : "I-search: ");
}

bool Editor::handle_minibuffer_input(int ch, bool is_ctrl, bool is_shift, bool is_alt)
{
  (void)is_shift;
  if (!show_minibuffer)
  {
    return false;
  }
  auto input_changed = [&]()
  {
    if (minibuffer_kind == MINIBUFFER_ISEARCH)
    {
      isearch_step(1, true);
    }
    needs_redraw = true;
  };

  if (ch == 27 || is_plain_ctrl_c(ch, is_ctrl, is_shift, is_alt))
  {
    if (minibuffer_kind == MINIBUFFER_ISEARCH)
    {
      isearch_cancel();
    }
    else
    {
      close_minibuffer();
    }
    return true;
  }
  if (ch == '\n' || ch == 13)
  {
    submit_minibuffer();
    return true;
  }
  if (ch == '\t' || ch == 9)
  {
    minibuffer_complete();
    return true;
  }
  if (ch == 127 || ch == 8)
  {
    if (minibuffer_cursor > 0)
    {
      minibuffer_input.erase((size_t)minibuffer_cursor - 1, 1);
      minibuffer_cursor--;
      input_changed();
    }
    return true;
  }
  // 1003 / 1004 are the decoded Right / Left arrow codes: the caret sits inside
  // the input, not only at its end.
  if (ch == 1004)
  {
    minibuffer_cursor = std::max(0, minibuffer_cursor - 1);
    needs_redraw = true;
    return true;
  }
  if (ch == 1003)
  {
    minibuffer_cursor = std::min((int)minibuffer_input.size(), minibuffer_cursor + 1);
    needs_redraw = true;
    return true;
  }
  // Ctrl+S / Ctrl+R keep searching, the way pressing them repeatedly does in
  // Emacs: the query stays as it is and the caret moves to the next match.
  if (is_ctrl && (ch == 's' || ch == 'S' || ch == 19))
  {
    if (minibuffer_kind == MINIBUFFER_ISEARCH)
    {
      isearch_step(1, false);
    }
    return true;
  }
  if (is_ctrl && (ch == 'r' || ch == 'R' || ch == 18))
  {
    if (minibuffer_kind == MINIBUFFER_ISEARCH)
    {
      isearch_step(-1, false);
    }
    return true;
  }
  if (is_alt && (ch == 'r' || ch == 'R'))
  {
    // The pattern toggle. Emacs spells it C-M-s / C-M-r; Alt+R is the chord
    // this editor has free, and the label says which mode is on.
    if (minibuffer_kind == MINIBUFFER_ISEARCH)
    {
      isearch_regex = !isearch_regex;
      minibuffer_label = isearch_regex ? "Regexp I-search: " : "I-search: ";
      isearch_step(1, true);
    }
    return true;
  }
  if (!is_ctrl && !is_alt && ch >= 32 && ch < 127)
  {
    minibuffer_input.insert((size_t)minibuffer_cursor, 1, (char)ch);
    minibuffer_cursor++;
    input_changed();
    return true;
  }
  // The prompt owns every other key while it is up: a stray chord must not edit
  // the buffer the prompt is being typed over.
  return true;
}

namespace
{
  // A match of `query` in `line` at or after `from`, with the length it covers
  // so the match can be highlighted. Case matters only when the query carries
  // an uppercase letter, which is how Emacs' own search reads it.
  bool minibuffer_search_line(const std::string &line,
                              const std::string &query,
                              int from,
                              bool regex_mode,
                              int &col,
                              int &len)
  {
    if (query.empty())
    {
      return false;
    }
    bool case_sensitive = false;
    for (unsigned char c : query)
    {
      if (std::isupper(c))
      {
        case_sensitive = true;
        break;
      }
    }
    const int start = std::clamp(from, 0, (int)line.size());
    if (regex_mode)
    {
      std::regex pattern;
      try
      {
        std::regex::flag_type flags = std::regex::ECMAScript;
        if (!case_sensitive)
        {
          flags |= std::regex::icase;
        }
        pattern = std::regex(query, flags);
      }
      catch (const std::regex_error &)
      {
        return false;
      }
      std::smatch match;
      const std::string tail = line.substr((size_t)start);
      if (!std::regex_search(tail, match, pattern) || match.length(0) == 0)
      {
        return false;
      }
      col = start + (int)match.position(0);
      len = (int)match.length(0);
      return true;
    }
    std::string haystack = line;
    std::string needle = query;
    if (!case_sensitive)
    {
      for (char &c : haystack)
      {
        c = (char)std::tolower((unsigned char)c);
      }
      for (char &c : needle)
      {
        c = (char)std::tolower((unsigned char)c);
      }
    }
    const size_t found = haystack.find(needle, (size_t)start);
    if (found == std::string::npos)
    {
      return false;
    }
    col = (int)found;
    len = (int)needle.size();
    return true;
  }
} // namespace

void Editor::isearch_step(int direction, bool from_origin)
{
  if (buffers.empty())
  {
    return;
  }
  FileBuffer &buf = get_buffer();
  if (isearch_decoration != 0)
  {
    remove_decoration(buf, isearch_decoration);
    isearch_decoration = 0;
  }
  if (minibuffer_input.empty())
  {
    isearch_failed = false;
    needs_redraw = true;
    return;
  }
  const int line_count = (int)buf.line_count();
  if (line_count <= 0)
  {
    return;
  }

  // An extended query searches from the origin, a repeated Ctrl+S from just
  // past the match the caret is on: that is the difference between adding a
  // character and asking for the next hit.
  const int start_line =
      std::clamp(from_origin ? isearch_origin_line : buf.cursor.y, 0, line_count - 1);
  const int start_col = from_origin ? std::max(0, isearch_origin_col) : buf.cursor.x + 1;
  int found_line = -1;
  int found_col = 0;
  int found_len = 0;
  for (int step = 0; step < line_count; step++)
  {
    const int current = start_line + direction * step;
    if (current < 0 || current >= line_count)
    {
      break;
    }
    const std::string text = buf.line(current);
    const int limit = std::clamp(
        step == 0 ? start_col : (direction >= 0 ? 0 : (int)text.size()), 0, (int)text.size());
    if (direction >= 0)
    {
      int col = 0;
      int len = 0;
      if (minibuffer_search_line(text, minibuffer_input, limit, isearch_regex, col, len))
      {
        found_line = current;
        found_col = col;
        found_len = len;
        break;
      }
      continue;
    }
    // Backwards: the useful hit is the last one before the caret, so the whole
    // line is walked and the newest match inside the limit wins.
    int best_col = -1;
    int best_len = 0;
    int scan = 0;
    while (scan <= limit)
    {
      int col = 0;
      int len = 0;
      if (!minibuffer_search_line(text, minibuffer_input, scan, isearch_regex, col, len)
          || col >= limit)
      {
        break;
      }
      best_col = col;
      best_len = len;
      scan = col + std::max(1, len);
    }
    if (best_col >= 0)
    {
      found_line = current;
      found_col = best_col;
      found_len = best_len;
      break;
    }
  }

  if (found_line < 0)
  {
    isearch_failed = true;
    needs_redraw = true;
    return;
  }
  isearch_failed = false;
  buf.cursor = {found_col, found_line};
  buf.preferred_x = found_col;
  if (current_pane >= 0 && current_pane < (int)panes.size())
  {
    const int rows = std::max(1, pane_viewport_h(panes[(size_t)current_pane]));
    if (found_line < buf.scroll_offset)
    {
      buf.scroll_offset = found_line;
    }
    else if (found_line >= buf.scroll_offset + rows)
    {
      buf.scroll_offset = found_line - rows + 1;
    }
  }
  Decoration decoration;
  decoration.id = ++isearch_decoration_id;
  decoration.row = found_line;
  decoration.col = found_col;
  decoration.width = found_len;
  decoration.hl = "CurSearch";
  decoration.priority = 2;
  const std::uint64_t decoration_id = decoration.id;
  add_decoration(buf, std::move(decoration));
  isearch_decoration = decoration_id;
  needs_redraw = true;
}

void Editor::isearch_cancel()
{
  if (!buffers.empty())
  {
    FileBuffer &buf = get_buffer();
    if (isearch_decoration != 0)
    {
      remove_decoration(buf, isearch_decoration);
      isearch_decoration = 0;
    }
    buf.cursor = {isearch_origin_col, isearch_origin_line};
    buf.preferred_x = isearch_origin_col;
    buf.scroll_offset = isearch_origin_scroll;
  }
  close_minibuffer();
}

void Editor::submit_minibuffer()
{
  const MinibufferKind kind = minibuffer_kind;
  size_t start = minibuffer_input.find_first_not_of(" \t");
  size_t end = minibuffer_input.find_last_not_of(" \t");
  const std::string text = (start == std::string::npos)
                               ? std::string()
                               : minibuffer_input.substr(start, end - start + 1);

  if (kind == MINIBUFFER_ISEARCH)
  {
    // Accepting leaves the caret on the match the search reached.
    if (!buffers.empty() && isearch_decoration != 0)
    {
      remove_decoration(get_buffer(), isearch_decoration);
      isearch_decoration = 0;
    }
    close_minibuffer();
    return;
  }
  if (kind == MINIBUFFER_COMPILE)
  {
    close_minibuffer();
    if (text.empty())
    {
      set_message("No build command", true);
      return;
    }
    // The line is the shell's, not the editor's: `make`, `cmake --build build`,
    // `cargo test -- --nocapture` all arrive here as they were typed.
    compile_run(text);
    return;
  }
  if (kind == MINIBUFFER_FIND_FILE)
  {
    close_minibuffer();
    if (text.empty())
    {
      set_message("No file name", true);
      return;
    }
    namespace fs = std::filesystem;
    fs::path path(text);
    if (path.is_relative())
    {
      std::error_code ec;
      const fs::path base =
          (root_dir.empty() || root_dir == ".") ? fs::current_path(ec) : fs::path(root_dir);
      path = base / path;
    }
    open_file(path.lexically_normal().string());
    return;
  }
  if (kind == MINIBUFFER_ZIP_EXTRACT)
  {
    submit_zip_extract_prompt();
    return;
  }
  close_minibuffer();
}

void Editor::minibuffer_complete()
{
  if (minibuffer_kind != MINIBUFFER_FIND_FILE && minibuffer_kind != MINIBUFFER_ZIP_EXTRACT)
  {
    return;
  }
  namespace fs = std::filesystem;
  const std::string typed = minibuffer_input;
  const size_t slash = typed.find_last_of("/\\");
  const std::string dir_part =
      slash == std::string::npos ? std::string() : typed.substr(0, slash + 1);
  const std::string stem = slash == std::string::npos ? typed : typed.substr(slash + 1);

  std::error_code ec;
  fs::path base(dir_part);
  if (base.is_relative())
  {
    const fs::path root =
        (root_dir.empty() || root_dir == ".") ? fs::current_path(ec) : fs::path(root_dir);
    base = root / base;
  }
  std::vector<std::string> names;
  for (const auto &entry : fs::directory_iterator(base, ec))
  {
    const std::string name = entry.path().filename().string();
    if (name.empty())
    {
      continue;
    }
    // Dotfiles stay out of the list unless the reader asked for them by typing
    // the dot: a completion that offers `.git` for `g` is noise.
    if (name[0] == '.' && (stem.empty() || stem[0] != '.'))
    {
      continue;
    }
    if (name.rfind(stem, 0) != 0)
    {
      continue;
    }
    names.push_back(name + (entry.is_directory(ec) ? "/" : ""));
  }
  std::sort(names.begin(), names.end());
  if (names.empty())
  {
    set_message("No match for \"" + stem + "\"", true);
    return;
  }

  const auto set_input = [&](const std::string &value)
  {
    minibuffer_input = dir_part + value;
    minibuffer_cursor = (int)minibuffer_input.size();
  };
  minibuffer_matches = names;
  needs_redraw = true;
  if (names.size() == 1)
  {
    minibuffer_selected = 0;
    set_input(names[0]);
    return;
  }
  // Several candidates: extend to what they all share, and once there is
  // nothing left to extend, Tab walks them.
  std::string common = names[0];
  for (const std::string &name : names)
  {
    size_t i = 0;
    while (i < common.size() && i < name.size() && common[i] == name[i])
    {
      i++;
    }
    common.resize(i);
  }
  if (common.size() > stem.size())
  {
    minibuffer_selected = 0;
    set_input(common);
    return;
  }
  if (minibuffer_selected < 0 || minibuffer_selected >= (int)names.size())
  {
    minibuffer_selected = 0;
  }
  set_input(names[(size_t)minibuffer_selected]);
  minibuffer_selected = (minibuffer_selected + 1) % (int)names.size();
}
