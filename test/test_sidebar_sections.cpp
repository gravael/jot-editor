// The left column: one tree under its header, with the sidebar's footer kept on
// the column's last row -- the single geometry the painter, the mouse hit-test
// and the keyboard walk all read.
#include "core/editor.h"
#include "core/sidebar_sections.h"
#include "ui/ui.h"

#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace
{
  Editor &probe_editor()
  {
    static bool seeded = false;
    if (!seeded)
    {
      char cfgdir[] = "/tmp/jot_sidebar_sections_test_XXXXXX";
      mkdtemp(cfgdir);
      setenv("JOT_CONFIG_HOME", cfgdir, 1);
      setenv("JOT_CACHE_HOME", cfgdir, 1);
      seeded = true;
    }
    static Editor e;
    return e;
  }

  // A case that reads the painted frame owns its editor: the shared probe
  // carried the previous case's frame and click history into the next, and a
  // rename reads both.
  Editor &own_editor()
  {
    probe_editor(); // seeds the config home once
    static std::vector<std::unique_ptr<Editor>> editors;
    editors.push_back(std::make_unique<Editor>());
    return *editors.back();
  }

  void write_file(const std::string &path, const std::string &text)
  {
    std::ofstream out(path);
    out << text;
  }

  // One painted row of the grid, read back from the UI's cells: what the eye
  // sees, not what the model holds.
  std::string row_text(Editor &e, int y)
  {
    const UI *ui = e.ui_for_test();
    std::string text;
    for (int x = 0; x < e.ui_width_for_test(); ++x)
    {
      const UICell *cell = ui->cell_at(x, y);
      text += cell ? cell->ch : " ";
    }
    return text;
  }
} // namespace

TEST_CASE("The sidebar is one tree from its top row, the footer on the last row", "[jot]")
{
  // A 20-row column: the tree starts on row 0 (the pinned root row) and the
  // footer takes the last row.
  const auto layout = jot_sidebar::compute(0, 20, /*explorer_open=*/true, /*show_footer=*/true);
  REQUIRE(layout.explorer.y == 0);
  REQUIRE(layout.explorer.h == 19);
  REQUIRE(layout.footer_y == 19);
  REQUIRE(layout.explorer.y + layout.explorer.h == layout.footer_y);

  // The offset is the column's own: a sidebar pushed down by a tab strip keeps
  // its rows in place.
  const auto offset = jot_sidebar::compute(2, 10, true, true);
  REQUIRE(offset.explorer.y == 2);
  REQUIRE(offset.explorer.h == 9);
  REQUIRE(offset.footer_y == 11);

  // A collapsed tree keeps the pinned root row, the row that reopens it, and
  // shows nothing under it.
  const auto collapsed = jot_sidebar::compute(0, 20, /*explorer_open=*/false, true);
  REQUIRE(collapsed.explorer.y == 0);
  REQUIRE(collapsed.explorer.h == 1);
  REQUIRE(collapsed.footer_y == 19);

  // With no footer the tree takes the last row too.
  const auto no_footer = jot_sidebar::compute(0, 20, true, /*show_footer=*/false);
  REQUIRE(no_footer.footer_y == -1);
  REQUIRE(no_footer.explorer.h == 20);

  // The footer owns the last row, so a one-row column is the footer and the
  // tree gets no row at all; the same single row is the tree when there is no
  // footer to take it. A column with no rows lays out nothing.
  const auto footer_only = jot_sidebar::compute(0, 1, true, true);
  REQUIRE(footer_only.explorer.y == -1);
  REQUIRE(footer_only.explorer.h == 0);
  REQUIRE(footer_only.footer_y == 0);
  const auto tree_only = jot_sidebar::compute(0, 1, true, /*show_footer=*/false);
  REQUIRE(tree_only.explorer.y == 0);
  REQUIRE(tree_only.explorer.h == 1);
  REQUIRE(tree_only.footer_y == -1);
  const auto empty = jot_sidebar::compute(0, 0, true, true);
  REQUIRE(empty.explorer.y == -1);
  REQUIRE(empty.footer_y == -1);
}

TEST_CASE("A sidebar row maps to the tree index it paints", "[jot]")
{
  const auto layout = jot_sidebar::compute(0, 20, true, true);
  // Row 0 is the pinned root row, not a header: the tree's own index -1.
  REQUIRE(jot_sidebar::index_in_section(layout.explorer, layout.explorer.y) == 0);
  REQUIRE(jot_sidebar::index_in_section(
              layout.explorer, layout.explorer.y + layout.explorer.h - 1)
          == layout.explorer.h - 1);
  REQUIRE(jot_sidebar::index_in_section(layout.explorer, layout.footer_y) == -2);
  REQUIRE(jot_sidebar::index_in_section(layout.explorer, 999) == -2);
}

TEST_CASE("The pinned root row folds and reopens the tree", "[jot]")
{
  Editor &e = probe_editor();
  char tmpl[] = "/tmp/jot_sidebar_header_XXXXXX";
  mkdtemp(tmpl);
  const std::string root = tmpl;
  write_file(root + "/a.txt", "one\n");

  e.host().io.open_workspace(root);
  e.apply_resize_for_test(120, 40);
  e.render_for_test();
  REQUIRE(row_text(e, 0).find("▾") != std::string::npos);

  REQUIRE(e.sidebar_layout_for_test().explorer.y == 0);
  REQUIRE(e.sidebar_sections_for_test().explorer_open);

  // With no header row above it, the tree's own first row is the column's
  // first: clicking it selects the root, and Enter folds the tree to that one
  // row. The same row is the way back.
  e.mouse_event_for_test(10, 0, /*bstate=*/1);
  REQUIRE(e.sidebar_root_selected_for_test());
  e.editor_input_for_test('\n');
  REQUIRE_FALSE(e.sidebar_sections_for_test().explorer_open);
  e.render_for_test();
  REQUIRE(e.sidebar_layout_for_test().explorer.h == 1);

  e.editor_input_for_test('\n');
  REQUIRE(e.sidebar_sections_for_test().explorer_open);
  e.render_for_test();
  REQUIRE(e.sidebar_layout_for_test().explorer.h > 1);
}

TEST_CASE("The sidebar footer speaks for the workspace, not the selected row", "[jot]")
{
  Editor &e = probe_editor();
  char tmpl[] = "/tmp/jot_footer_ws_XXXXXX";
  mkdtemp(tmpl);
  const std::string root = tmpl;
  write_file(root + "/alpha.txt", "alpha\n");
  write_file(root + "/beta.txt", "beta\n");

  e.host().io.open_workspace(root);
  e.apply_resize_for_test(120, 40);
  e.render_for_test();

  // Row 1 is the first tree row (row 0 is the pinned root): a click opens
  // alpha.txt and leaves it selected.
  e.mouse_event_for_test(5, 1, /*bstate=*/1);
  e.render_for_test();
  REQUIRE(fs::path(e.buffer_for_test().filepath).filename().string() == "alpha.txt");
  REQUIRE_FALSE(e.sidebar_root_selected_for_test());
  // The active file is bold. The row does not need a separate edge marker.
  REQUIRE(row_text(e, 1).find("▌") == std::string::npos);

  auto bold_name = [&](const std::string &name, int y)
  {
    for (int x = 0; x < e.ui_width_for_test(); ++x)
    {
      bool matches = true;
      for (int i = 0; i < (int)name.size(); ++i)
      {
        const UICell *cell = e.ui_for_test()->cell_at(x + i, y);
        if (!cell || cell->ch != std::string(1, name[(size_t)i]))
        {
          matches = false;
          break;
        }
      }
      if (matches)
      {
        return e.ui_for_test()->cell_at(x, y)->bold;
      }
    }
    return false;
  };
  REQUIRE(bold_name("alpha.txt", 1));
  REQUIRE_FALSE(bold_name("beta.txt", 2));

  // Selecting the workspace root leaves the active file easy to spot.
  e.mouse_event_for_test(5, 0, /*bstate=*/1);
  e.render_for_test();
  REQUIRE(e.sidebar_root_selected_for_test());
  REQUIRE(bold_name("alpha.txt", 1));

  // The footer is the column's last row. It used to repeat the selected row's
  // glyph and name, which read as a stray file label there; it belongs to the
  // workspace instead. This folder is not a repository, so it stays clean.
  const std::string footer = row_text(e, e.ui_height_for_test() - 2);
  REQUIRE(footer.find("alpha.txt") == std::string::npos);
  REQUIRE(footer.find("beta.txt") == std::string::npos);
}

TEST_CASE("Explorer creates files and folders in the inline name field", "[jot]")
{
  Editor &e = own_editor();
  char tmpl[] = "/tmp/jot_sidebar_create_XXXXXX";
  const char *created = mkdtemp(tmpl);
  REQUIRE(created != nullptr);
  const std::string root = created;
  write_file(root + "/existing.txt", "keep this file\n");

  e.host().io.open_workspace(root);
  e.apply_resize_for_test(120, 40);
  e.render_for_test();

  e.mouse_event_for_test(10, 0, /*bstate=*/1);
  e.editor_input_for_test('a');
  REQUIRE(e.sidebar_inline_edit_active_for_test());
  e.paste_event_for_test("設定.txt\nignored.txt");
  e.editor_input_for_test('\n');
  REQUIRE(fs::is_regular_file(root + "/設定.txt"));
  REQUIRE(fs::path(e.buffer_for_test().filepath).filename() == "設定.txt");

  e.mouse_event_for_test(10, 0, /*bstate=*/1);
  e.editor_input_for_test('A');
  e.paste_event_for_test("新しいフォルダー");
  e.editor_input_for_test('\n');
  REQUIRE(fs::is_directory(root + "/新しいフォルダー"));

  e.mouse_event_for_test(10, 0, /*bstate=*/1);
  e.editor_input_for_test('a');
  e.paste_event_for_test("existing.txt");
  e.editor_input_for_test('\n');
  REQUIRE(e.sidebar_inline_edit_active_for_test());
  e.editor_input_for_test(27);
  REQUIRE_FALSE(e.sidebar_inline_edit_active_for_test());
  std::ifstream existing(root + "/existing.txt");
  std::string contents;
  std::getline(existing, contents);
  REQUIRE(contents == "keep this file");

  e.mouse_event_for_test(10, 0, /*bstate=*/1);
  e.editor_input_for_test('a');
  e.paste_event_for_test("cancelled.txt");
  e.editor_input_for_test(27);
  REQUIRE_FALSE(fs::exists(root + "/cancelled.txt"));
}

TEST_CASE("Explorer context menu creates a file inline", "[jot]")
{
  Editor &e = own_editor();
  char tmpl[] = "/tmp/jot_sidebar_context_create_XXXXXX";
  const char *created = mkdtemp(tmpl);
  REQUIRE(created != nullptr);
  const std::string root = created;
  e.host().io.open_workspace(root);
  e.apply_resize_for_test(120, 40);
  e.render_for_test();

  REQUIRE(e.open_context_menu_for_test(10, 0));
  e.editor_input_for_test('\n');
  REQUIRE(e.sidebar_inline_edit_active_for_test());
  e.paste_event_for_test("from-menu.txt");
  e.editor_input_for_test('\n');
  REQUIRE(fs::is_regular_file(root + "/from-menu.txt"));
}

TEST_CASE("An empty expanded explorer explains why its tree is blank", "[jot]")
{
  Editor &e = own_editor();
  char tmpl[] = "/tmp/jot_sidebar_empty_XXXXXX";
  REQUIRE(mkdtemp(tmpl) != nullptr);
  e.host().io.open_workspace(tmpl);
  e.apply_resize_for_test(100, 30);
  e.clear_lua_ui_handler_for_test("sidebar");
  e.render_for_test();

  REQUIRE(row_text(e, 0).find("▾") != std::string::npos);
  REQUIRE(row_text(e, 1).find("No visible items") != std::string::npos);

  e.mouse_event_for_test(5, 0, /*bstate=*/1);
  e.editor_input_for_test('\n');
  e.render_for_test();
  REQUIRE(row_text(e, 0).find("▸") != std::string::npos);
  REQUIRE(row_text(e, 1).find("No visible items") == std::string::npos);
}

TEST_CASE("The explorer's expanded folders come back open", "[jot]")
{
  char home[] = "/tmp/jot_explorer_expanded_XXXXXX";
  mkdtemp(home);
  setenv("JOT_CONFIG_HOME", home, 1);
  setenv("JOT_CACHE_HOME", home, 1);
  const std::string root = std::string(home) + "/ws";
  fs::create_directories(root + "/pkg");
  fs::create_directories(root + "/closed");
  write_file(root + "/pkg/inside.txt", "one\n");
  write_file(root + "/closed/shut.txt", "two\n");
  write_file(root + "/top.txt", "three\n");

  // Left behind with pkg open: a click on the first tree row opens it (folders
  // sort before files), and closed is never touched.
  {
    Editor e;
    e.host().io.open_workspace(root);
    e.apply_resize_for_test(120, 40);
    e.render_for_test();
    int pkg_row = -1;
    const SidebarRenderCache &cache = e.sidebar_render_cache();
    for (int i = 0; i < (int)cache.rows.size(); i++)
    {
      if (cache.rows[i].name == "pkg")
      {
        pkg_row = i;
      }
    }
    REQUIRE(pkg_row >= 0);
    // Row 0 is the pinned root, so the tree's own rows start on row 1.
    e.mouse_event_for_test(5, 1 + pkg_row, /*bstate=*/1);
    e.render_for_test();
    bool opened = false;
    for (const SidebarRenderRow &row : e.sidebar_render_cache().rows)
    {
      opened = opened || row.name == "inside.txt";
    }
    REQUIRE(opened);
    e.save_workspace_session_for_test();
  }

  // The next session opens the same workspace, which is what restores it.
  {
    Editor e2;
    e2.host().io.open_workspace(root);
    bool opened = false;
    bool shut = false;
    for (const SidebarRenderRow &row : e2.sidebar_render_cache().rows)
    {
      opened = opened || row.name == "inside.txt";
      shut = shut || row.name == "shut.txt";
    }
    REQUIRE(opened);
    REQUIRE_FALSE(shut);
  }
}

TEST_CASE("A fresh workspace's click is not the last one's second click", "[jot]")
{
  Editor &e = own_editor();
  char first[] = "/tmp/jot_click_ws_a_XXXXXX";
  mkdtemp(first);
  const std::string root_a = first;
  write_file(root_a + "/one.txt", "one\n");

  char second[] = "/tmp/jot_click_ws_b_XXXXXX";
  mkdtemp(second);
  const std::string root_b = second;
  write_file(root_b + "/two.txt", "two\n");

  e.host().io.open_workspace(root_a);
  e.apply_resize_for_test(120, 40);
  e.render_for_test();
  e.mouse_event_for_test(5, 1, /*bstate=*/1);
  REQUIRE(e.buffer_for_test().is_preview);

  // The same row again, inside the double-click window: that is a double
  // click, and it opens the file for good.
  e.mouse_event_for_test(5, 1, /*bstate=*/1);
  REQUIRE_FALSE(e.buffer_for_test().is_preview);

  // The next workspace's row 1 holds a different entry, so its first press is
  // a single click even though it lands on the same screen row.
  e.host().io.open_workspace(root_b);
  e.apply_resize_for_test(120, 40);
  e.render_for_test();
  e.mouse_event_for_test(5, 1, /*bstate=*/1);
  REQUIRE(e.buffer_for_test().is_preview);
}

TEST_CASE("Renaming a file types in its own tree row", "[jot]")
{
  Editor &e = own_editor();
  char tmpl[] = "/tmp/jot_inline_rename_XXXXXX";
  mkdtemp(tmpl);
  const std::string root = tmpl;
  write_file(root + "/alpha.txt", "one\n");

  e.host().io.open_workspace(root);
  e.apply_resize_for_test(120, 40);
  e.render_for_test();

  // Row 1 is the file (row 0 is the pinned root). `r` starts the rename on it,
  // and the caret lives in the row instead of a prompt.
  e.mouse_event_for_test(5, 1, /*bstate=*/1);
  e.render_for_test();
  e.editor_input_for_test('r');
  e.render_for_test();
  REQUIRE_FALSE(e.ui_for_test()->cursor_is_hidden());

  // The field starts with the current name and the caret at its end: erase it
  // and type the new one, which lands in the row (the tree commands below it
  // never see these keys).
  for (int i = 0; i < 9; i++)
  {
    e.editor_input_for_test(127);
  }
  for (const char *ch = "beta.txt"; *ch; ++ch)
  {
    e.editor_input_for_test(*ch);
  }
  e.render_for_test();
  // The row paints the name being typed, not the file's name on disk.
  REQUIRE(row_text(e, 1).find("beta.txt") != std::string::npos);
  REQUIRE_FALSE(fs::exists(root + "/beta.txt"));

  e.editor_input_for_test('\n');
  e.render_for_test();
  REQUIRE(fs::exists(root + "/beta.txt"));
  REQUIRE_FALSE(fs::exists(root + "/alpha.txt"));

  // The cursor stayed with the row it renamed.
  const SidebarRenderCache &cache = e.sidebar_render_cache();
  REQUIRE(e.sidebar_root_selected_for_test() == false);
  REQUIRE(cache.rows.size() == 1);
  REQUIRE(cache.rows[0].name == "beta.txt");
}

TEST_CASE("Esc drops an inline rename without touching the file", "[jot]")
{
  Editor &e = own_editor();
  char tmpl[] = "/tmp/jot_inline_rename_esc_XXXXXX";
  mkdtemp(tmpl);
  const std::string root = tmpl;
  write_file(root + "/keep.txt", "one\n");

  e.host().io.open_workspace(root);
  e.apply_resize_for_test(120, 40);
  e.render_for_test();

  e.mouse_event_for_test(5, 1, /*bstate=*/1);
  e.editor_input_for_test('r');
  for (const char *ch = "zzz"; *ch; ++ch)
  {
    e.editor_input_for_test(*ch);
  }
  e.editor_input_for_test(27);
  e.render_for_test();

  REQUIRE(fs::exists(root + "/keep.txt"));
  REQUIRE(row_text(e, 1).find("zzz") == std::string::npos);
  REQUIRE(row_text(e, 1).find("keep.txt") != std::string::npos);
}

TEST_CASE("Renaming a folder happens in its row and moves the tree under it", "[jot]")
{
  Editor &e = own_editor();
  char tmpl[] = "/tmp/jot_inline_rename_dir_XXXXXX";
  mkdtemp(tmpl);
  const std::string root = tmpl;
  fs::create_directories(root + "/pkg");
  write_file(root + "/pkg/inside.txt", "one\n");
  write_file(root + "/top.txt", "two\n");

  e.host().io.open_workspace(root);
  e.apply_resize_for_test(120, 40);
  e.render_for_test();

  // Folders sort first, so row 1 is pkg.
  e.mouse_event_for_test(5, 1, /*bstate=*/1);
  e.editor_input_for_test('r');
  for (int i = 0; i < 3; i++)
  {
    e.editor_input_for_test(127);
  }
  for (const char *ch = "lib"; *ch; ++ch)
  {
    e.editor_input_for_test(*ch);
  }
  e.editor_input_for_test('\n');
  e.render_for_test();

  REQUIRE(fs::exists(root + "/lib"));
  REQUIRE(fs::exists(root + "/lib/inside.txt"));
  REQUIRE_FALSE(fs::exists(root + "/pkg"));
  REQUIRE(e.sidebar_render_cache().rows[0].name == "lib");
}

TEST_CASE("The rename field handles the clipboard chords", "[jot]")
{
  Editor &e = own_editor();
  char tmpl[] = "/tmp/jot_inline_rename_clip_XXXXXX";
  mkdtemp(tmpl);
  const std::string root = tmpl;
  write_file(root + "/alpha.txt", "one\n");

  e.host().io.open_workspace(root);
  e.apply_resize_for_test(120, 40);
  e.render_for_test();

  e.mouse_event_for_test(5, 1, /*bstate=*/1);
  e.editor_input_for_test('r');

  // Ctrl+A selects the whole name, so typing starts it over.
  e.editor_input_for_test(1, /*ctrl=*/true);
  for (const char *ch = "gamma.txt"; *ch; ++ch)
  {
    e.editor_input_for_test(*ch);
  }
  e.render_for_test();
  REQUIRE(row_text(e, 1).find("gamma.txt") != std::string::npos);
  REQUIRE(row_text(e, 1).find("alpha") == std::string::npos);

  // Ctrl+C copies the field; after replacing it, Ctrl+V puts the name back.
  e.editor_input_for_test(3, /*ctrl=*/true);
  e.editor_input_for_test(1, /*ctrl=*/true);
  for (const char *ch = "scratch"; *ch; ++ch)
  {
    e.editor_input_for_test(*ch);
  }
  e.render_for_test();
  REQUIRE(row_text(e, 1).find("scratch") != std::string::npos);

  e.editor_input_for_test(1, /*ctrl=*/true);
  e.editor_input_for_test(22, /*ctrl=*/true);
  e.render_for_test();
  REQUIRE(row_text(e, 1).find("gamma.txt") != std::string::npos);

  e.editor_input_for_test('\n');
  e.render_for_test();
  REQUIRE(fs::exists(root + "/gamma.txt"));
  REQUIRE_FALSE(fs::exists(root + "/alpha.txt"));
}

TEST_CASE("Ctrl+A paints the rename name as a selected band", "[jot]")
{
  // Its own editor: the band is read off the painted cells, and a field left
  // open by a case above (they share probe_editor) would put those cells
  // somewhere else.
  probe_editor();
  Editor e;
  char tmpl[] = "/tmp/jot_inline_rename_hl_XXXXXX";
  mkdtemp(tmpl);
  const std::string root = tmpl;
  write_file(root + "/alpha.txt", "one\n");

  e.host().io.open_workspace(root);
  e.apply_resize_for_test(120, 40);
  e.render_for_test();

  e.mouse_event_for_test(5, 1, /*bstate=*/1);
  e.editor_input_for_test('r');
  e.render_for_test();
  REQUIRE_FALSE(e.ui_for_test()->cursor_is_hidden());

  const std::string row = row_text(e, 1);
  const int start = (int)row.find("alpha.txt");
  REQUIRE(start >= 0);
  const UICell *name_cell = e.ui_for_test()->cell_at(start, 1);
  const UICell *rest_cell = e.ui_for_test()->cell_at(start + 11, 1);
  REQUIRE(name_cell != nullptr);
  REQUIRE(rest_cell != nullptr);
  // The unselected field sits on the row's own band.
  REQUIRE(name_cell->bg == rest_cell->bg);
  const int row_fg = rest_cell->fg;
  const int row_bg = rest_cell->bg;

  e.editor_input_for_test(1, /*ctrl=*/true);
  e.render_for_test();

  const UICell *selected = e.ui_for_test()->cell_at(start, 1);
  REQUIRE(selected != nullptr);
  // The selection is the row's own ink and band swapped, so it reads as
  // selected: the theme's selection band is only a shade off the sidebar's
  // selected row, which is why painting it that way showed no highlight.
  REQUIRE(selected->bg == row_fg);
  REQUIRE(selected->fg == row_bg);
}
