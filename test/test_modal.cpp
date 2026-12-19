// Modal editing: Normal, Insert, Visual, Visual-Line, Ctrl+C exit, and mode-aware Lua keymaps.
#include "core/editor.h"

#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <fstream>
#include <string>
#include <unistd.h>

namespace
{
  void seed_config_home()
  {
    char home[] = "/tmp/jot_modal_test_XXXXXX";
    mkdtemp(home);
    setenv("JOT_CONFIG_HOME", home, 1);
    setenv("JOT_CACHE_HOME", home, 1);
  }

  std::string write_temp_file(const std::string &text)
  {
    static int counter = 0;
    const std::string path = "/tmp/jot_modal_" + std::to_string(::getpid()) + "_"
                             + std::to_string(counter++) + ".txt";
    std::ofstream out(path);
    out << text;
    return path;
  }

  void open_text(Editor &e, const std::string &text)
  {
    e.load_file(write_temp_file(text));
    e.apply_resize_for_test(100, 30);
    e.set_home_menu_visible(false);
    e.set_mode_for_test(EditorMode::Normal);
    e.scroll_cursor_to_for_test(0, 0);
  }
} // namespace

TEST_CASE("Modal editing starts in Normal and Ctrl+C returns to Normal", "[jot][modal]")
{
  seed_config_home();
  Editor e;
  open_text(e, "alpha beta\ngamma delta\n");

  REQUIRE(e.mode_for_test() == EditorMode::Normal);

  // Enter Insert with 'i', type text, return to Normal with Ctrl+C.
  e.terminal_key_for_test('i');
  REQUIRE(e.mode_for_test() == EditorMode::Insert);
  e.terminal_key_for_test('h');
  e.terminal_key_for_test('i');
  e.terminal_key_for_test(' ');
  REQUIRE(e.buffer_for_test().line(0) == "hi alpha beta");

  e.terminal_key_for_test('c', true); // Ctrl+C -> Normal
  REQUIRE(e.mode_for_test() == EditorMode::Normal);

  // Bare keys in Normal move without inserting text.
  e.terminal_key_for_test('j');
  REQUIRE(e.buffer_for_test().cursor.y == 1);
  REQUIRE(e.buffer_for_test().line(1) == "gamma delta");
}

TEST_CASE("Normal operators, motions, counts, text objects, undo/redo", "[jot][modal]")
{
  seed_config_home();
  Editor e;

  open_text(e, "one two three\nfour five\nsix seven\n");
  e.terminal_key_for_test('d');
  e.terminal_key_for_test('w');
  REQUIRE(e.buffer_for_test().line(0) == "two three");

  e.terminal_key_for_test('u');
  REQUIRE(e.buffer_for_test().line(0) == "one two three");

  e.terminal_key_for_test('r', true); // Ctrl+R redo
  REQUIRE(e.buffer_for_test().line(0) == "two three");

  // Count + dd deletes multiple lines, p pastes them back below.
  open_text(e, "line1\nline2\nline3\n");
  e.terminal_key_for_test('2');
  e.terminal_key_for_test('d');
  e.terminal_key_for_test('d');
  REQUIRE(e.buffer_for_test().line_count() == 1);
  REQUIRE(e.buffer_for_test().line(0) == "line3");

  e.terminal_key_for_test('p');
  REQUIRE(e.buffer_for_test().line_count() == 3);
  REQUIRE(e.buffer_for_test().line(1) == "line1");
  REQUIRE(e.buffer_for_test().line(2) == "line2");

  // ci" changes inside quotes and leaves editor in Insert mode.
  open_text(e, "say(\"hello\")\n");
  e.terminal_key_for_test('f');
  e.terminal_key_for_test('"');
  e.terminal_key_for_test('l');
  e.terminal_key_for_test('c');
  e.terminal_key_for_test('i');
  e.terminal_key_for_test('"');
  REQUIRE(e.mode_for_test() == EditorMode::Insert);
  e.terminal_key_for_test('o');
  e.terminal_key_for_test('k');
  e.terminal_key_for_test('c', true);
  REQUIRE(e.mode_for_test() == EditorMode::Normal);
  REQUIRE(e.buffer_for_test().line(0) == "say(\"ok\")");
}

TEST_CASE("Visual and Visual-Line modes select, act, and exit on Ctrl+C", "[jot][modal]")
{
  seed_config_home();
  Editor e;
  open_text(e, "abcdef\nsecond\n");

  e.terminal_key_for_test('v');
  REQUIRE(e.mode_for_test() == EditorMode::Visual);
  e.terminal_key_for_test('l');
  e.terminal_key_for_test('l');
  e.terminal_key_for_test('d');
  REQUIRE(e.mode_for_test() == EditorMode::Normal);
  REQUIRE(e.buffer_for_test().line(0) == "def");

  e.terminal_key_for_test('V');
  REQUIRE(e.mode_for_test() == EditorMode::VisualLine);
  e.terminal_key_for_test('c', true);
  REQUIRE(e.mode_for_test() == EditorMode::Normal);
  REQUIRE_FALSE(e.buffer_for_test().selection.active);

  e.terminal_key_for_test('V');
  e.terminal_key_for_test('y');
  REQUIRE(e.mode_for_test() == EditorMode::Normal);
  e.terminal_key_for_test('p');
  REQUIRE(e.buffer_for_test().line_count() == 3);
  REQUIRE(e.buffer_for_test().line(0) == "def");
  REQUIRE(e.buffer_for_test().line(1) == "def");
}

TEST_CASE("Vertical cursor motion preserves goal column across short, empty, and tabbed lines",
          "[jot][modal]")
{
  seed_config_home();
  Editor e;
  open_text(e, "0123456789\n\nab\nabcdefghij\n\tfoo\n    bar\n");

  for (int i = 0; i < 8; i++)
    e.terminal_key_for_test('l');
  REQUIRE(e.buffer_for_test().cursor.x == 8);

  e.terminal_key_for_test('j');
  REQUIRE(e.buffer_for_test().cursor == Cursor{0, 1});
  e.terminal_key_for_test('j');
  REQUIRE(e.buffer_for_test().cursor == Cursor{1, 2});
  e.terminal_key_for_test('j');
  REQUIRE(e.buffer_for_test().cursor == Cursor{8, 3});

  e.terminal_key_for_test('k');
  e.terminal_key_for_test('k');
  e.terminal_key_for_test('k');
  REQUIRE(e.buffer_for_test().cursor == Cursor{8, 0});

  // '$' sticks to end of each line on vertical motion until horizontal motion resets it.
  e.terminal_key_for_test('2');
  e.terminal_key_for_test('j');
  e.terminal_key_for_test('$');
  REQUIRE(e.buffer_for_test().cursor == Cursor{1, 2});
  e.terminal_key_for_test('j');
  REQUIRE(e.buffer_for_test().cursor == Cursor{9, 3});

  // Tabs to spaces preserve visual column (default tab_size = 2).
  open_text(e, "\tfoo\n  bar\n");
  e.terminal_key_for_test('l'); // on 'f' (byte 1, visual col 2)
  REQUIRE(e.buffer_for_test().cursor == Cursor{1, 0});
  e.terminal_key_for_test('j');
  REQUIRE(e.buffer_for_test().cursor == Cursor{2, 1});
  e.terminal_key_for_test('k');
  REQUIRE(e.buffer_for_test().cursor == Cursor{1, 0});
}
