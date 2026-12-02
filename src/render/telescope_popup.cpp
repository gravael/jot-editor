// The telescope-style file picker overlay.
//
// Two boxes, not one panel with a divider: the list on the left (query field,
// then file rows) and the selected file on the right, drawn like a small editor
// with line numbers and the file name in its own top border. Files only -- where
// a file lives is the dimmed folder path on its row.
#include "core/editor.h"
#include "core/file_icons.h"
#include "lua/api/api.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <sstream>
#include <string>
#include <unordered_set>

void Editor::render_telescope()
{
  TelescopeLayout layout = telescope_layout_for(
      ui->get_render_width(), ui->get_height(), 1, std::max(1, ui->get_height() - status_height));
  if (!layout.valid)
  {
    return;
  }

  const auto &results = telescope.get_results();
  const int selected = telescope.get_selected_index();
  const int result_count = telescope.get_result_count();
  const bool scan_pending = telescope.scan_pending();
  telescope.ensure_selected_visible(layout.list_h);

  const std::string folder = telescope.get_relative_root();
  const std::string selected_path = telescope.get_selected_path();

  // A registered Lua UI handler renders the whole picker from this state; the
  // native geometry is passed through unchanged so mouse hit-testing (row
  // clicks, wheel regions, query focus) keeps working.
  TelescopeView view;
  view.x = layout.x;
  view.y = layout.y;
  // The handler's float covers the whole region -- both boxes and the column
  // between them -- and draws each box's frame itself (the two borders stay
  // separate because neither is the float's own border).
  view.w = layout.region_w;
  view.h = layout.h;
  view.region_w = layout.region_w;
  view.inner_x = layout.inner_x;
  view.inner_y = layout.inner_y;
  view.inner_w = layout.inner_w;
  view.inner_h = layout.inner_h;
  view.query_x = layout.query_x;
  view.query_y = layout.query_y;
  view.query_w = layout.query_w;
  view.body_y = layout.body_y;
  view.body_h = layout.body_h;
  view.list_x = layout.list_x;
  view.list_y = layout.list_y;
  view.list_w = layout.list_w;
  view.list_h = layout.list_h;
  view.preview_x = layout.preview_x;
  view.preview_y = layout.preview_y;
  view.preview_w = layout.preview_w;
  view.preview_h = layout.preview_h;
  view.preview_inner_x = layout.preview_inner_x;
  view.preview_inner_y = layout.preview_inner_y;
  view.preview_inner_w = layout.preview_inner_w;
  view.preview_inner_h = layout.preview_inner_h;
  view.preview_text_y = layout.preview_text_y;
  view.preview_status_y = layout.preview_status_y;
  view.footer_y = layout.footer_y;
  view.show_preview = layout.show_preview;
  view.query = telescope.get_query();
  view.root = telescope.get_root_dir();
  view.folder = folder;
  view.title = " Find Files ";
  view.selected = selected;
  view.list_scroll = telescope.get_list_scroll_offset();
  view.result_count = result_count;
  view.scan_pending = scan_pending;
  view.scan_error = telescope.scan_error();
  view.focus = telescope.focus() == TelescopeFocus::Query     ? "query"
               : telescope.focus() == TelescopeFocus::Preview ? "preview"
                                                              : "results";
  const int start_idx = telescope.get_list_scroll_offset();
  const int end_idx = std::min((int)results.size(), start_idx + layout.list_h);
  for (int i = start_idx; i < end_idx; i++)
  {
    const FileMatch &match = results[(size_t)i];
    TelescopeResultView rv;
    rv.name = match.name;
    rv.path = match.relative_path;
    rv.is_directory = match.is_directory;
    rv.match = match.match;
    if (!match.is_directory)
    {
      // Per-language file glyph in its brand color, like the sidebar.
      const jot_icons::FileTypeIcon fti = jot_icons::file_type_icon(match.name);
      rv.icon = std::string(fti.glyph);
      rv.icon_fg = fti.color;
    }
    view.results.push_back(std::move(rv));
  }
  if (layout.show_preview && selected >= 0 && selected < (int)results.size())
  {
    auto preview = telescope.get_selected_preview();
    view.preview.title = preview.title;
    view.preview.detail = preview.detail;
    view.preview.is_directory = preview.is_directory;
    view.preview.skipped = preview.skipped;
    view.preview.is_binary = preview.is_binary;
    view.preview.truncated = preview.truncated;
    view.preview.size_bytes = preview.size_bytes;
    view.preview.extension = std::filesystem::path(selected_path).extension().string();
    const int preview_scroll = telescope.get_preview_scroll_offset();
    const int preview_lines_h =
        std::max(0, layout.preview_inner_y + layout.preview_inner_h - layout.preview_text_y);
    view.preview.start_line = preview_scroll;
    for (int i = 0; i < preview_lines_h && preview_scroll + i < (int)preview.lines.size(); i++)
    {
      view.preview.lines.push_back(preview.lines[(size_t)(preview_scroll + i)]);
    }
  }
  lua_api->emit_telescope(view);
}
