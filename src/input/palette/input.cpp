#include "commands/utils.h"
#include "core/editor.h"

#include <algorithm>
#include <cctype>
#include <sstream>

using namespace CommandLineUtils;

namespace
{
  constexpr int kPaletteTabCount = 7;

  bool query_is_blank_or_colon(const std::string &q)
  {
    const std::string t = trim_copy(q);
    return t.empty() || t == ":";
  }
} // namespace

void Editor::handle_command_palette(int ch, bool is_ctrl, bool is_shift, bool is_alt)
{
  command_palette_cursor =
      std::clamp(command_palette_cursor, 0, static_cast<int>(command_palette_query.size()));

  auto reset_completion_state = [&]()
  {
    command_palette_theme_mode = false;
    command_palette_theme_original.clear();
    command_palette_selected = 0;
    command_palette_scroll = 0;
  };

  auto close_palette = [&]()
  {
    // Remember what the user left in the box so the next Ctrl+P resumes it;
    // closing with an empty box clears the memory for a fresh start.
    command_palette_last_query = command_palette_query;
    show_command_palette = false;
    command_palette_query.clear();
    command_palette_cursor = 0;
    command_palette_results.clear();
    command_palette_tab = 0;
    reset_completion_state();
    needs_redraw = true;
  };

  auto switch_tab = [&](int next_tab)
  {
    if (command_palette_arg_mode)
    {
      return;
    }
    command_palette_tab = ((next_tab % kPaletteTabCount) + kPaletteTabCount) % kPaletteTabCount;
    reset_completion_state();
    refresh_command_palette();
    needs_redraw = true;
  };

  auto build_completed_query = [&](const std::string &seed,
                                   const std::string &chosen,
                                   bool append_arg_space,
                                   bool &switched_to_arg) -> std::string
  {
    switched_to_arg = false;
    const bool has_colon = !seed.empty() && seed[0] == ':';
    const std::string body = has_colon ? seed.substr(1) : seed;
    const size_t body_start = body.find_first_not_of(" \t");
    const std::string parse_body =
        body_start == std::string::npos ? "" : body.substr(body_start);

    std::string cmd;
    std::string raw_arg;
    std::istringstream iss(parse_body);
    iss >> cmd;
    std::getline(iss, raw_arg);

    const size_t cmd_pos = parse_body.find(cmd);
    const size_t after_cmd =
        cmd_pos == std::string::npos ? std::string::npos : cmd_pos + cmd.size();
    const bool has_argument_position =
        after_cmd != std::string::npos && after_cmd < parse_body.size()
        && (parse_body[after_cmd] == ' ' || parse_body[after_cmd] == '\t');
    const bool completing_command = !has_argument_position;

    std::string next_body;
    if (completing_command)
    {
      next_body = chosen;
      if (append_arg_space && command_takes_argument(chosen))
      {
        next_body += " ";
        switched_to_arg = true;
      }
    }
    else if (to_lower_copy(cmd) == "rename")
    {
      std::string rename_args = raw_arg;
      const size_t first_non_space = rename_args.find_first_not_of(" \t");
      if (first_non_space == std::string::npos)
      {
        rename_args.clear();
      }
      else
      {
        rename_args.erase(0, first_non_space);
      }
      const size_t split = rename_args.find_first_of(" \t");
      if (split == std::string::npos)
      {
        next_body = cmd + " " + chosen;
      }
      else
      {
        const std::string left = trim_copy(rename_args.substr(0, split));
        next_body = cmd + " " + left + " " + chosen;
      }
    }
    else
    {
      next_body = cmd + " " + chosen;
    }
    return has_colon ? ":" + next_body : next_body;
  };

  auto cycle_tab_completion = [&](int direction)
  {
    const bool entering = !command_palette_theme_mode;
    if (entering)
    {
      command_palette_theme_mode = true;
      command_palette_theme_original = command_palette_query;
      refresh_command_palette();
    }

    if (command_palette_results.empty())
    {
      set_message("No completion");
      reset_completion_state();
      needs_redraw = true;
      return;
    }

    const int count = static_cast<int>(command_palette_results.size());
    int idx = std::clamp(command_palette_selected, 0, count - 1);

    if (!entering)
    {
      idx = ((idx + direction) % count + count) % count;
    }
    else if (direction < 0)
    {
      idx = (idx == 0) ? (count - 1) : (idx - 1);
    }
    else
    {
      // If the prompt already equals the selected item (e.g. exact match),
      // advance immediately so the first Tab feels responsive.
      const std::string cur_clean = to_lower_copy(trim_copy(
          (!command_palette_query.empty() && command_palette_query[0] == ':')
              ? command_palette_query.substr(1)
              : command_palette_query));
      if (count > 1 && cur_clean == to_lower_copy(command_palette_results[(size_t)idx].insert_text))
      {
        idx = (idx + 1) % count;
      }
    }

    command_palette_selected = idx;
    const std::string chosen = command_palette_results[(size_t)idx].insert_text;
    // Only auto-enter argument mode on Tab when there is an unambiguous single
    // command match; otherwise keep cycling through all command candidates.
    const bool auto_arg = (!command_palette_arg_mode && count == 1);
    bool switched_to_arg = false;
    command_palette_query =
        build_completed_query(command_palette_theme_original, chosen, auto_arg, switched_to_arg);
    command_palette_cursor = static_cast<int>(command_palette_query.size());

    if (switched_to_arg)
    {
      command_palette_theme_mode = false;
      command_palette_theme_original.clear();
      command_palette_selected = 0;
      command_palette_scroll = 0;
      refresh_command_palette();
    }
    needs_redraw = true;
  };

  auto run_or_enter_selected = [&]()
  {
    std::string line = trim_copy(command_palette_query);
    if (!command_palette_results.empty())
    {
      const int sel = std::clamp(
          command_palette_selected, 0, static_cast<int>(command_palette_results.size()) - 1);
      const std::string chosen = command_palette_results[(size_t)sel].insert_text;

      if (!command_palette_arg_mode)
      {
        const std::string bare = to_lower_copy(
            (!line.empty() && line[0] == ':') ? trim_copy(line.substr(1)) : line);
        bool exact_match = false;
        for (const auto &r : command_palette_results)
        {
          if (to_lower_copy(r.insert_text) == bare)
          {
            exact_match = true;
            break;
          }
        }
        if (bare.empty() || !exact_match || sel > 0)
        {
          if (command_takes_argument(chosen))
          {
            const bool has_colon = !command_palette_query.empty() && command_palette_query[0] == ':';
            command_palette_query = (has_colon ? ":" : "") + chosen + " ";
            command_palette_cursor = static_cast<int>(command_palette_query.size());
            reset_completion_state();
            refresh_command_palette();
            needs_redraw = true;
            return;
          }
          line = chosen;
        }
      }
      else
      {
        // In argument mode, complete to the highlighted argument when the user
        // navigated to a candidate or left the argument partial/empty.
        bool switched = false;
        const std::string completed =
            build_completed_query(command_palette_query, chosen, false, switched);
        const std::string seed =
            command_palette_theme_mode ? command_palette_theme_original : command_palette_query;
        const size_t sp = seed.find(' ');
        const std::string typed_arg =
            sp == std::string::npos ? "" : trim_copy(seed.substr(sp + 1));
        if (typed_arg.empty() || sel > 0 || to_lower_copy(typed_arg) != to_lower_copy(chosen))
        {
          line = trim_copy(completed);
        }
      }
    }

    const bool close_prompt = execute_ex_command(line);
    if (close_prompt)
    {
      show_command_palette = false;
      command_palette_query.clear();
      command_palette_cursor = 0;
      command_palette_results.clear();
      command_palette_tab = 0;
      reset_completion_state();
    }
    needs_redraw = true;
  };

  // Dismiss: Esc, Ctrl+C, Ctrl+P.
  if (ch == 27 || ch == 3
      || (is_ctrl && !is_shift && !is_alt && (ch == 'c' || ch == 'C' || ch == 'p' || ch == 'P')))
  {
    close_palette();
  }
  // Tab / Shift+Tab cycling (both forward and reverse, preserving candidate list).
  else if (ch == 1017 || (is_shift && (ch == '\t' || ch == 9)))
  {
    cycle_tab_completion(-1);
  }
  else if (ch == '\t' || ch == 9)
  {
    cycle_tab_completion(1);
  }
  // Category tab shortcuts: Ctrl+L / Ctrl+Right (next), Ctrl+H / Ctrl+Left (prev), Alt+1..7.
  else if (is_ctrl && !is_alt && (ch == 'l' || ch == 'L' || ch == 12 || ch == 1010))
  {
    switch_tab(command_palette_tab + 1);
  }
  else if (is_ctrl && !is_alt && (ch == 'h' || ch == 'H' || ch == 8 || ch == 1011))
  {
    switch_tab(command_palette_tab - 1);
  }
  else if (is_alt && ch >= '1' && ch <= '0' + kPaletteTabCount)
  {
    switch_tab(ch - '1');
  }
  // Vertical list movement: Up/Down, Ctrl+K/Ctrl+J, Ctrl+N (wraps cleanly).
  else if (ch == 1008 || (is_ctrl && !is_alt && (ch == 'k' || ch == 'K' || ch == 11)))
  {
    move_command_palette_selection(-1, 0);
  }
  else if (ch == 1009
           || (is_ctrl && !is_alt
               && (ch == 'j' || ch == 'J' || ch == 10 || ch == 'n' || ch == 'N' || ch == 14)))
  {
    move_command_palette_selection(1, 0);
  }
  // Page jumps: PageUp / Ctrl+B, PageDown / Ctrl+D.
  else if (ch == 1015 || (is_ctrl && !is_alt && (ch == 'b' || ch == 'B' || ch == 2)))
  {
    const int page = std::max(1, build_command_palette_layout().grid_rows - 1);
    if (!command_palette_results.empty())
    {
      command_palette_selected = std::max(0, command_palette_selected - page);
      needs_redraw = true;
    }
  }
  else if (ch == 1016 || (is_ctrl && !is_alt && (ch == 'd' || ch == 'D' || ch == 4)))
  {
    const int page = std::max(1, build_command_palette_layout().grid_rows - 1);
    if (!command_palette_results.empty())
    {
      command_palette_selected = std::min(
          static_cast<int>(command_palette_results.size()) - 1, command_palette_selected + page);
      needs_redraw = true;
    }
  }
  // Home / End: jump to first / last result.
  else if (ch == 1012)
  {
    if (!command_palette_results.empty())
    {
      command_palette_selected = 0;
      needs_redraw = true;
    }
  }
  else if (ch == 1013)
  {
    if (!command_palette_results.empty())
    {
      command_palette_selected = static_cast<int>(command_palette_results.size()) - 1;
      needs_redraw = true;
    }
  }
  // Left / Right: switch tabs when query is blank; move inline caret otherwise.
  else if (ch == 1011)
  {
    if (query_is_blank_or_colon(command_palette_query) && !command_palette_arg_mode)
    {
      switch_tab(command_palette_tab - 1);
    }
    else if (command_palette_cursor > 0)
    {
      command_palette_cursor--;
      needs_redraw = true;
    }
  }
  else if (ch == 1010)
  {
    if (query_is_blank_or_colon(command_palette_query) && !command_palette_arg_mode)
    {
      switch_tab(command_palette_tab + 1);
    }
    else if (command_palette_cursor < static_cast<int>(command_palette_query.size()))
    {
      command_palette_cursor++;
      needs_redraw = true;
    }
  }
  // Inline query editing shortcuts: Ctrl+A (start), Ctrl+E (end), Ctrl+U (clear left), Ctrl+W (delete word).
  else if (is_ctrl && !is_alt && (ch == 'a' || ch == 'A' || ch == 1))
  {
    command_palette_cursor = 0;
    needs_redraw = true;
  }
  else if (is_ctrl && !is_alt && (ch == 'e' || ch == 'E' || ch == 5))
  {
    command_palette_cursor = static_cast<int>(command_palette_query.size());
    needs_redraw = true;
  }
  else if (is_ctrl && !is_alt && (ch == 'u' || ch == 'U' || ch == 21))
  {
    if (command_palette_cursor > 0)
    {
      command_palette_query.erase(0, static_cast<size_t>(command_palette_cursor));
      command_palette_cursor = 0;
      reset_completion_state();
      refresh_command_palette();
      needs_redraw = true;
    }
  }
  else if (is_ctrl && !is_alt && (ch == 'w' || ch == 'W' || ch == 23))
  {
    if (command_palette_cursor > 0)
    {
      int pos = command_palette_cursor;
      while (pos > 0 && std::isspace(static_cast<unsigned char>(command_palette_query[(size_t)(pos - 1)])))
        pos--;
      while (pos > 0 && !std::isspace(static_cast<unsigned char>(command_palette_query[(size_t)(pos - 1)])))
        pos--;
      command_palette_query.erase(static_cast<size_t>(pos),
                                  static_cast<size_t>(command_palette_cursor - pos));
      command_palette_cursor = pos;
      reset_completion_state();
      refresh_command_palette();
      needs_redraw = true;
    }
  }
  // Execute / accept.
  else if (ch == '\n' || ch == 13)
  {
    run_or_enter_selected();
  }
  // Backspace before caret.
  else if (ch == 127 || ch == 8)
  {
    if (command_palette_cursor > 0)
    {
      command_palette_query.erase(static_cast<size_t>(command_palette_cursor - 1), 1);
      command_palette_cursor--;
      reset_completion_state();
      refresh_command_palette();
      needs_redraw = true;
    }
  }
  // Forward Delete at caret.
  else if (ch == 1014)
  {
    if (command_palette_cursor < static_cast<int>(command_palette_query.size()))
    {
      command_palette_query.erase(static_cast<size_t>(command_palette_cursor), 1);
      reset_completion_state();
      refresh_command_palette();
      needs_redraw = true;
    }
  }
  // Printable character insertion at caret.
  else if (ch >= 32 && ch < 127 && !is_alt && !is_ctrl)
  {
    command_palette_query.insert(static_cast<size_t>(command_palette_cursor), 1, static_cast<char>(ch));
    command_palette_cursor++;
    reset_completion_state();
    refresh_command_palette();
    needs_redraw = true;
  }
  else if (is_alt && ch >= 32 && ch < 127)
  {
    // Unbound Alt+<char> (or Esc merged with next key): dismiss cleanly.
    close_palette();
  }
}

void Editor::move_command_palette_selection(int delta_rows, int delta_cols)
{
  if (command_palette_results.empty())
  {
    return;
  }
  if (delta_cols != 0 && !command_palette_arg_mode)
  {
    command_palette_tab =
        ((command_palette_tab + delta_cols) % kPaletteTabCount + kPaletteTabCount)
        % kPaletteTabCount;
    command_palette_theme_mode = false;
    command_palette_theme_original.clear();
    command_palette_selected = 0;
    command_palette_scroll = 0;
    refresh_command_palette();
    needs_redraw = true;
    return;
  }

  const int count = static_cast<int>(command_palette_results.size());
  const int sel = std::clamp(command_palette_selected, 0, count - 1);
  if (delta_rows == 1 || delta_rows == -1)
  {
    // Single-step movement wraps cleanly at list boundaries.
    command_palette_selected = ((sel + delta_rows) % count + count) % count;
  }
  else
  {
    command_palette_selected = std::clamp(sel + delta_rows, 0, count - 1);
  }
  needs_redraw = true;
}

bool Editor::handle_palette_mouse(
    int x, int y, bool is_click, bool is_scroll_up, bool is_scroll_down)
{
  if (!show_command_palette || !ui)
  {
    return false;
  }
  const CommandPaletteLayout layout = build_command_palette_layout();
  const bool inside =
      (x >= layout.x && x < layout.x + layout.w && y >= layout.y && y < layout.y + layout.h);

  if (!inside)
  {
    if (is_click)
    {
      // Click outside modal dismisses it cleanly.
      show_command_palette = false;
      command_palette_last_query = command_palette_query;
      command_palette_query.clear();
      command_palette_cursor = 0;
      command_palette_results.clear();
      command_palette_tab = 0;
      command_palette_theme_mode = false;
      command_palette_theme_original.clear();
      command_palette_selected = 0;
      command_palette_scroll = 0;
      needs_redraw = true;
      return true;
    }
    return false;
  }

  if (is_scroll_up || is_scroll_down)
  {
    move_command_palette_selection(is_scroll_up ? -3 : 3, 0);
    return true;
  }

  // Click on category tab bar switches active tab.
  if (y == layout.tab_y && !layout.arg_mode && is_click)
  {
    for (size_t i = 0; i < layout.tab_spans.size(); i++)
    {
      if (x >= layout.tab_spans[i].first && x < layout.tab_spans[i].second)
      {
        command_palette_tab = static_cast<int>(i);
        command_palette_theme_mode = false;
        command_palette_theme_original.clear();
        command_palette_selected = 0;
        command_palette_scroll = 0;
        refresh_command_palette();
        needs_redraw = true;
        return true;
      }
    }
    return true;
  }

  // Inside result list rows.
  if (y >= layout.grid_y && y < layout.grid_y + layout.grid_rows && layout.grid_rows > 0)
  {
    const int idx = layout.grid_first_row + (y - layout.grid_y);
    if (idx >= 0 && idx < layout.result_count)
    {
      if (!is_click)
      {
        if (command_palette_selected != idx)
        {
          command_palette_selected = idx;
          needs_redraw = true;
        }
        return true;
      }
      command_palette_selected = idx;
      handle_command_palette('\n', false, false, false);
      return true;
    }
  }

  return true;
}
