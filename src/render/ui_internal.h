// Internal helpers shared by the render modules (src/render/*.cpp):
// markdown-fence language detection for hover/modals and the marked-text
// drawer used by the palette rows.
#pragma once

#include "core/buffer.h"
#include "core/theme.h"
#include "syntax/manager.h"
#include "syntax/syntax_highlighter.h"
#include "ui/components.h"
#include "ui/text.h"
#include <algorithm>
#include <filesystem>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace ui_internal
{
// The git_file_status map is keyed by absolute, lexically-normal paths, and the
// tab strip looks one up per tab per frame. Resolving that path goes through
// std::filesystem, so borrow the answer from the buffer's memo instead of
// recomputing it on every frame; the memo re-derives itself whenever the
// buffer's path changes (save-as, reload).
inline const std::string &git_status_key_for(FileBuffer &buffer)
{
  if (buffer.git_status_key_path != buffer.filepath)
  {
    buffer.git_status_key_path = buffer.filepath;
    std::error_code ec;
    std::filesystem::path p = std::filesystem::absolute(buffer.filepath, ec);
    if (ec)
    {
      p = std::filesystem::path(buffer.filepath);
    }
    buffer.git_status_key = p.lexically_normal().string();
  }
  return buffer.git_status_key;
}

// The (fg, bg) pair a tab takes from its git status.
inline std::pair<int, int> git_tab_colors(const Theme &theme, const std::string &status)
{
  if (status.find('U') != std::string::npos || status == "AA" || status == "DD")
    return {theme.fg_git_conflict, theme.bg_git_conflict};
  if (status.find('D') != std::string::npos)
    return {theme.fg_git_deleted, theme.bg_git_deleted};
  if (status.find('R') != std::string::npos)
    return {theme.fg_git_renamed, theme.bg_git_renamed};
  if (status.find('A') != std::string::npos)
    return {theme.fg_git_added, theme.bg_git_added};
  if (status.find('?') != std::string::npos)
    return {theme.fg_git_untracked, theme.bg_git_untracked};
  return {theme.fg_git_modified, theme.bg_git_modified};
}

inline void ui_draw_marked_text(UI &ui,
                         int x,
                         int y,
                         const std::string &text,
                         const std::vector<int> &match,
                         int fg,
                         int bg,
                         int match_fg,
                         bool plain_bold = false)
{
  if (match.empty())
  {
    ui.draw_text(x, y, text, fg, bg, plain_bold);
    return;
  }
  std::vector<char> hit(text.size(), 0);
  for (int m : match)
  {
    if (m >= 0 && m < (int)text.size())
    {
      hit[(size_t)m] = 1;
    }
  }
  int cx = x;
  int i = 0;
  while (i < (int)text.size())
  {
    int len = std::max(1, ui_utf8_char_len(text, i));
    bool is_hit = hit[(size_t)i] != 0;
    int run = i + len;
    while (run < (int)text.size())
    {
      int l = std::max(1, ui_utf8_char_len(text, run));
      if ((hit[(size_t)run] != 0) != is_hit)
      {
        break;
      }
      run += l;
    }
    std::string seg = text.substr((size_t)i, (size_t)(run - i));
    ui.draw_text(cx, y, seg, is_hit ? match_fg : fg, bg, is_hit || plain_bold);
    cx += ui_cell_count(seg);
    i = run;
  }
}
} // namespace ui_internal
