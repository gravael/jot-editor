#include "core/editor.h"
#include "core/panes.h" // pane_content_top
#include "render/gutter.h"
#include "ui/ui.h"
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <fstream>

namespace
{
  Editor &probe_editor()
  {
    static bool seeded = false;
    if (!seeded)
    {
      char cfgdir[] = "/tmp/jot_multicursor_test_XXXXXX";
      mkdtemp(cfgdir);
      setenv("JOT_CONFIG_HOME", cfgdir, 1);
      setenv("JOT_CACHE_HOME", cfgdir, 1);
      seeded = true;
    }
    static Editor e;
    return e;
  }

  void reset_probe_lines()
  {
    Editor &e = probe_editor();
    e.host().core.set_buffer_content("foo bar foo\nbaz foo qux\nnothing here");
    e.host().core.set_cursor(0, 0);
    e.host().core.clear_extra_carets();
  }
} // namespace

TEST_CASE("Ctrl+D selects word then next occurrence", "[jot][multicursor]")
{
  reset_probe_lines();
  Editor &e = probe_editor();
  auto &core = e.host().core;
  REQUIRE(core.select_next_occurrence());
  REQUIRE(core.selected_text() == "foo");
  REQUIRE_FALSE(core.multicursor_active());

  REQUIRE(core.select_next_occurrence());
  REQUIRE(core.multicursor_active());
  REQUIRE(core.selected_text() == "foo");

  REQUIRE(core.select_next_occurrence());
}

TEST_CASE("Typing inserts at every caret with one undo step", "[jot][multicursor]")
{
  reset_probe_lines();
  Editor &e = probe_editor();
  auto &core = e.host().core;
  REQUIRE(core.select_next_occurrence());
  REQUIRE(core.select_next_occurrence());
  REQUIRE(core.selected_text() == "foo");
  REQUIRE(core.extra_caret_count() == 1);
  REQUIRE(core.extra_caret_text(0) == "foo");
  e.delete_selection_for_test();
  REQUIRE(core.buffer_content() == " bar \nbaz foo qux\nnothing here");
  e.insert_string_for_test("X");
  REQUIRE(core.buffer_content() == "X bar X\nbaz foo qux\nnothing here");
  core.undo();
  REQUIRE(core.buffer_content() == " bar \nbaz foo qux\nnothing here");
  core.undo();
  REQUIRE(core.buffer_content() == "foo bar foo\nbaz foo qux\nnothing here");
}

TEST_CASE("Alt+Click caret dedupes and Esc clears", "[jot][multicursor]")
{
  reset_probe_lines();
  Editor &e = probe_editor();
  auto &core = e.host().core;
  REQUIRE(core.add_caret_at(1, 0));
  REQUIRE(core.multicursor_active());
  REQUIRE_FALSE(core.add_caret_at(1, 0));
  REQUIRE(core.extra_caret_count() == 1);
  core.clear_extra_carets();
  REQUIRE_FALSE(core.multicursor_active());
}

TEST_CASE("Undo restores extra carets", "[jot][multicursor]")
{
  reset_probe_lines();
  Editor &e = probe_editor();
  auto &core = e.host().core;
  REQUIRE(core.select_next_occurrence());
  REQUIRE(core.select_next_occurrence());
  REQUIRE(core.multicursor_active());
  e.delete_selection_for_test();
  core.undo();
  REQUIRE(core.multicursor_active());
  REQUIRE(core.selected_text() == "foo");
  core.undo();
  REQUIRE_FALSE(core.multicursor_active());
}

TEST_CASE("Backspace deletes one char at every point caret", "[jot][multicursor]")
{
  reset_probe_lines();
  Editor &e = probe_editor();
  auto &core = e.host().core;
  // Carets at (0,4) and (1,4); the click becomes primary, the old caret the
  // extra.
  core.set_cursor(0, 4);
  REQUIRE(core.add_caret_at(1, 4));
  REQUIRE(core.extra_caret_count() == 1);
  e.delete_char_for_test(false);
  // One char before each caret goes: "foo bar foo" -> "foobar foo",
  // "baz foo qux" -> "bazfoo qux". The caret sharing its cell with the
  // cursor is not double-deleted.
  REQUIRE(core.buffer_content() == "foobar foo\nbazfoo qux\nnothing here");
}

TEST_CASE("Backspace joins lines at a line-start caret", "[jot][multicursor]")
{
  reset_probe_lines();
  Editor &e = probe_editor();
  auto &core = e.host().core;
  // Caret at (0,4), caret+cursor at (1,0): the join spans line 1 into line 0.
  core.set_cursor(0, 4);
  REQUIRE(core.add_caret_at(1, 0));
  e.delete_char_for_test(false);
  // Line 1 joins onto line 0 at the caret, and (0,4) still deletes its char.
  REQUIRE(core.buffer_content() == "foobar foobaz foo qux\nnothing here");
  // Cursor lands on the join point: the end of the original line 0.
  REQUIRE(core.cursor().first == 0);
  REQUIRE(core.cursor().second == 11);
}

TEST_CASE("Forward delete erases at every point caret and joins at EOL", "[jot][multicursor]")
{
  reset_probe_lines();
  Editor &e = probe_editor();
  auto &core = e.host().core;
  // Caret at (1,3) and caret+cursor at (0,11) (end of line 0).
  core.set_cursor(1, 3);
  REQUIRE(core.add_caret_at(0, 11));
  e.delete_char_for_test(true);
  // (1,3) deletes its next char ("baz foo qux" -> "bazfoo qux"), then
  // (0,11) at end of line joins the next line onto line 0.
  REQUIRE(core.buffer_content() == "foo bar foobazfoo qux\nnothing here");
}

TEST_CASE("Delete with selection + point carets erases spans and chars", "[jot][multicursor]")
{
  reset_probe_lines();
  Editor &e = probe_editor();
  auto &core = e.host().core;
  // Ctrl+D twice selects the first two "foo"s, then an Alt+click point.
  REQUIRE(core.select_next_occurrence());
  REQUIRE(core.select_next_occurrence());
  REQUIRE(core.add_caret_at(2, 4));
  e.delete_char_for_test(false);
  // Both "foo" selections on line 0 vanish ("foo bar foo" -> " bar ");
  // the point caret deletes one char before it ("nothing here" ->
  // "noting here").
  REQUIRE(core.buffer_content() == " bar \nbaz foo qux\nnoting here");
}

TEST_CASE("Separate cursors on adjacent lines, the way helix grows a column", "[jot][multicursor]")
{
  reset_probe_lines();
  Editor &e = probe_editor();
  auto &core = e.host().core;

  // No selection: the caret itself travels, at the same column.
  core.set_cursor(0, 1);
  REQUIRE(e.add_caret_adjacent_for_test(1));
  REQUIRE(e.buffer_for_test().cursor.y == 1);
  REQUIRE(e.buffer_for_test().cursor.x == 1);
  REQUIRE(core.extra_caret_count() == 1);

  // Each press copies the primary's *selection* to the next line, so a rectangle
  // of the same word can be edited at once.
  reset_probe_lines();
  core.set_cursor(0, 0);
  e.buffer_for_test().selection = {{0, 0}, {3, 0}, true};
  e.buffer_for_test().cursor = {3, 0};
  REQUIRE(e.add_caret_adjacent_for_test(1));
  REQUIRE(e.buffer_for_test().cursor.y == 1);
  REQUIRE(core.selected_text() == "baz"); // columns 0..3 of line 1
  REQUIRE(core.extra_caret_text(0) == "foo");

  // Past the last line there is nowhere to go.
  core.set_cursor(2, 0);
  REQUIRE_FALSE(e.add_caret_adjacent_for_test(1));
}

TEST_CASE("Splitting a multi-line selection gives one cursor per line", "[jot][multicursor]")
{
  reset_probe_lines();
  Editor &e = probe_editor();
  auto &core = e.host().core;

  core.set_cursor(0, 0);
  e.buffer_for_test().selection = {{0, 0}, {0, 2}, true};
  e.buffer_for_test().cursor = {0, 2};
  REQUIRE(e.split_lines_for_test());
  REQUIRE(core.extra_caret_count() == 2);
  REQUIRE(e.buffer_for_test().cursor.y == 2); // the last line becomes primary

  // A single-line selection has nothing to split.
  reset_probe_lines();
  e.buffer_for_test().selection = {{0, 0}, {3, 0}, true};
  e.buffer_for_test().cursor = {3, 0};
  REQUIRE_FALSE(e.split_lines_for_test());
}

TEST_CASE("Select all occurrences covers the file in one step", "[jot][multicursor]")
{
  reset_probe_lines(); // "foo bar foo\nbaz foo qux\nnothing here"
  Editor &e = probe_editor();
  auto &core = e.host().core;

  // From the word under the cursor.
  core.set_cursor(0, 0);
  REQUIRE(e.select_occurrences_for_test());
  REQUIRE(core.extra_caret_count() == 2); // three "foo" in the buffer
  REQUIRE(core.selected_text() == "foo");

  // From a selection, which is the same search.
  reset_probe_lines();
  core.set_cursor(0, 4);
  e.buffer_for_test().selection = {{4, 0}, {7, 0}, true};
  e.buffer_for_test().cursor = {7, 0};
  // One occurrence is a valid answer: the command's job is to make the selection
  // cover every match, and it already does.
  REQUIRE(e.select_occurrences_for_test());
  REQUIRE(core.selected_text() == "bar");
  REQUIRE(core.extra_caret_count() == 0);
}

TEST_CASE("Keeping and rotating the primary selection", "[jot][multicursor]")
{
  reset_probe_lines();
  Editor &e = probe_editor();
  auto &core = e.host().core;

  REQUIRE(core.select_next_occurrence()); // selects "foo"
  REQUIRE(core.select_next_occurrence()); // ...and the next one
  REQUIRE(core.extra_caret_count() == 1);

  // Rotating swaps which selection is primary without losing any: the primary
  // goes to the far end of the list.
  REQUIRE(e.rotate_primary_for_test(1));
  REQUIRE(core.extra_caret_count() == 1);
  REQUIRE(core.selected_text() == "foo");
  REQUIRE(e.rotate_primary_for_test(-1));
  REQUIRE(core.extra_caret_count() == 1);

  // Keeping the primary drops the rest, and a second press has nothing to say.
  e.keep_primary_selection_for_test();
  REQUIRE(core.extra_caret_count() == 0);
  REQUIRE_FALSE(core.multicursor_active());
  e.keep_primary_selection_for_test();
  REQUIRE(core.extra_caret_count() == 0);
}

TEST_CASE("A motion moves every caret and keeps the column", "[jot][multicursor]")
{
  // Lines of different lengths: the short middle line is where a column of
  // carets used to collapse.
  Editor &e = probe_editor();
  auto &core = e.host().core;
  core.set_buffer_content("abcdef\nxyz\nabcdef");
  core.set_cursor(0, 0);
  core.clear_extra_carets();
  e.buffer_for_test().cursor = {5, 0};
  e.buffer_for_test().preferred_x = 5;
  REQUIRE(core.add_caret_at(2, 5)); // the old caret becomes the extra

  // Right: every caret steps, not only the primary.
  e.move_cursor_for_test(1, 0);
  REQUIRE(e.buffer_for_test().cursor == (Cursor{6, 2}));
  REQUIRE(e.buffer_for_test().extra_carets[0].end == (Cursor{6, 0}));

  // Up: the caret on the short middle line clamps to its end, the other stays.
  e.move_cursor_for_test(0, -1);
  REQUIRE(e.buffer_for_test().cursor.y == 1);
  REQUIRE(e.buffer_for_test().cursor.x == 3);
  REQUIRE(e.buffer_for_test().extra_carets[0].end == (Cursor{6, 0}));

  // Down: the clamped caret comes back to the column it was aiming for instead
  // of staying pinned to the short line's end.
  e.move_cursor_for_test(0, 1);
  REQUIRE(e.buffer_for_test().cursor == (Cursor{6, 2}));
}

TEST_CASE("Ctrl+U drops the caret added last", "[jot][multicursor]")
{
  reset_probe_lines();
  Editor &e = probe_editor();
  auto &core = e.host().core;
  core.set_cursor(0, 0);

  REQUIRE_FALSE(e.drop_last_caret_for_test());
  REQUIRE(core.add_caret_at(1, 0));
  REQUIRE(core.add_caret_at(2, 0));
  REQUIRE(core.extra_caret_count() == 2);

  // The most recent caret is the primary: dropping it hands the caret back to
  // the one before it.
  REQUIRE(e.drop_last_caret_for_test());
  REQUIRE(core.extra_caret_count() == 1);
  REQUIRE(e.buffer_for_test().cursor.y == 1);
  REQUIRE(e.drop_last_caret_for_test());
  REQUIRE(core.extra_caret_count() == 0);
  REQUIRE_FALSE(e.drop_last_caret_for_test());
}

TEST_CASE("Tab indents every caret's line and Shift+Tab gives it back", "[jot][multicursor]")
{
  Editor &e = probe_editor();
  auto &core = e.host().core;
  core.set_buffer_content("a\nb\nc");
  core.set_cursor(0, 0);
  core.clear_extra_carets();
  REQUIRE(core.add_caret_at(1, 0));
  REQUIRE(core.add_caret_at(2, 0));

  // The session's indent width is 2 (the shipped default), and one Tab is one
  // level on every caret's line, not one level only on the primary's.
  e.modeless_input_for_test('\t');
  REQUIRE(core.buffer_content() == "  a\n  b\n  c");
  REQUIRE(e.buffer_for_test().cursor.x == 2);
  REQUIRE(e.buffer_for_test().extra_carets[0].end.x == 2);

  e.modeless_input_for_test(1017); // Shift+Tab
  REQUIRE(core.buffer_content() == "a\nb\nc");
  // Every caret moved back with its own line.
  REQUIRE(e.buffer_for_test().cursor.x == 0);
  REQUIRE(e.buffer_for_test().extra_carets[0].end.x == 0);
}

TEST_CASE("Ctrl+Backspace deletes a word at every caret", "[jot][multicursor]")
{
  Editor &e = probe_editor();
  auto &core = e.host().core;
  core.set_buffer_content("one two\nthree four");
  core.set_cursor(0, 0);
  core.clear_extra_carets();
  e.buffer_for_test().cursor = {7, 0}; // end of \"one two\"
  REQUIRE(core.add_caret_at(1, 10));   // end of \"four\"

  e.delete_word_backward_for_test();
  REQUIRE(core.buffer_content() == "one \nthree ");
  // Each caret lands where its own word started.
  REQUIRE(e.buffer_for_test().cursor == (Cursor{6, 1}));
  REQUIRE(e.buffer_for_test().extra_carets[0].end == (Cursor{4, 0}));
}

TEST_CASE("A pasted block lands at every caret", "[jot][multicursor]")
{
  Editor &e = probe_editor();
  auto &core = e.host().core;
  core.set_buffer_content("a\nb");
  core.set_cursor(0, 0);
  core.clear_extra_carets();
  REQUIRE(core.add_caret_at(1, 0));

  e.paste_text_for_test("X\nY");
  // Both carets sit at column 0, so what followed each one moved to the last row
  // of that caret's own copy. Bottom-up: line 1 got its copy first, and the rows
  // line 0's copy added pushed it down with them.
  REQUIRE(core.buffer_content() == "X\nYa\nX\nYb");
  REQUIRE(e.buffer_for_test().cursor == (Cursor{1, 3}));
  REQUIRE(e.buffer_for_test().extra_carets[0].end == (Cursor{1, 1}));
}

TEST_CASE("Ctrl+/ comments every caret's line", "[jot][multicursor]")
{
  Editor &e = probe_editor();
  auto &core = e.host().core;
  core.set_buffer_content("int a;\nint b;\nint c;");
  e.buffer_for_test().filepath = "/tmp/jot_multicursor_comment.cpp";
  core.set_cursor(0, 0);
  core.clear_extra_carets();
  REQUIRE(core.add_caret_at(1, 0));
  REQUIRE(core.add_caret_at(2, 0));

  e.toggle_comment_for_test();
  REQUIRE(core.buffer_content() == "//int a;\n//int b;\n//int c;");
  // A second toggle takes them back, per line.
  e.toggle_comment_for_test();
  REQUIRE(core.buffer_content() == "int a;\nint b;\nint c;");
}

TEST_CASE("Typing at point carets does not eat the characters around them", "[jot][multicursor]")
{
  Editor &e = probe_editor();
  auto &core = e.host().core;
  core.set_buffer_content("abc\ndef");
  core.set_cursor(0, 1);
  REQUIRE(core.add_caret_at(1, 1));

  e.insert_string_for_test("X");
  REQUIRE(core.buffer_content() == "aXbc\ndXef");
  REQUIRE(e.buffer_for_test().cursor == (Cursor{2, 1}));
  REQUIRE(e.buffer_for_test().extra_carets[0].end == (Cursor{2, 0}));

  // The insert at both carets is one undo step of its own, not an empty one
  // behind it for a selection that was never there.
  core.undo();
  REQUIRE(core.buffer_content() == "abc\ndef");
}

TEST_CASE("The caret just added becomes the primary", "[jot][multicursor]")
{
  Editor &e = probe_editor();
  auto &core = e.host().core;
  core.set_buffer_content("abc\ndef");
  core.set_cursor(0, 1);
  REQUIRE(core.add_caret_at(1, 3));
  // The key that follows acts at the newest caret, and the one before it stays
  // on the list.
  REQUIRE(e.buffer_for_test().cursor == (Cursor{3, 1}));
  REQUIRE(core.extra_caret_count() == 1);
  REQUIRE(e.buffer_for_test().extra_carets[0].end == (Cursor{1, 0}));
}

TEST_CASE("A one-line paste lands at every caret on the same line", "[jot][multicursor]")
{
  Editor &e = probe_editor();
  auto &core = e.host().core;
  core.set_buffer_content("abcdef");
  core.set_cursor(0, 1);
  REQUIRE(core.add_caret_at(0, 4));

  e.paste_text_for_test("XY");
  REQUIRE(core.buffer_content() == "aXYbcdXYef");
  // The caret at column 4 pasted first and moved with its own text; the insert
  // to its left then shifted it again.
  REQUIRE(e.buffer_for_test().cursor.x == 8);
  REQUIRE(e.buffer_for_test().cursor.y == 0);
  REQUIRE(e.buffer_for_test().extra_carets[0].end.x == 3);
  REQUIRE(e.buffer_for_test().extra_carets[0].end.y == 0);
}

TEST_CASE("Enter splits the line at every caret", "[jot][multicursor]")
{
  Editor &e = probe_editor();
  auto &core = e.host().core;
  core.set_buffer_content("ab\ncd");
  core.set_cursor(0, 1);
  REQUIRE(core.add_caret_at(1, 1));

  e.modeless_input_for_test('\n');
  REQUIRE(core.buffer_content() == "a\nb\nc\nd");
  // Each caret sits on the line it opened, before the text that followed it.
  // The primary is the caret added last, on line 1; the line 0 split above it
  // pushed it down one row.
  REQUIRE(e.buffer_for_test().cursor.x == 0);
  REQUIRE(e.buffer_for_test().cursor.y == 3);
  REQUIRE(e.buffer_for_test().extra_carets[0].end.x == 0);
  REQUIRE(e.buffer_for_test().extra_carets[0].end.y == 1);

  core.undo();
  REQUIRE(core.buffer_content() == "ab\ncd");
}

TEST_CASE("The status line says how many carets are live", "[jot][multicursor]")
{
  reset_probe_lines();
  Editor &e = probe_editor();
  auto &core = e.host().core;
  e.set_home_menu_visible(false);
  e.apply_resize_for_test(120, 32);

  auto status_row = [&]()
  {
    UI *ui = e.ui_for_test();
    std::string row;
    const int y = e.ui_height_for_test() - 1;
    for (int x = 0; x < e.ui_width_for_test(); x++)
    {
      const UICell *cell = ui->cell_at(x, y);
      row += cell ? cell->ch : " ";
    }
    return row;
  };

  // One caret is the ordinary state, so it gets no chip at all.
  e.render_for_test();
  REQUIRE(status_row().find("cursors") == std::string::npos);

  REQUIRE(core.add_caret_at(1, 0));
  e.render_for_test();
  REQUIRE(status_row().find("2 cursors") != std::string::npos);
}

TEST_CASE("A tab at each caret stops at that caret's own column", "[jot][multicursor]")
{
  Editor &e = probe_editor();
  auto &core = e.host().core;
  core.set_buffer_content("a\nbb");
  core.set_cursor(0, 1);
  REQUIRE(core.add_caret_at(1, 2));

  e.modeless_input_for_test('\t');
  // Column 1 needs one space to reach the stop at 2; column 2 is already on it.
  REQUIRE(core.buffer_content() == "a \nbb  ");
  REQUIRE(e.buffer_for_test().cursor.x == 4);
  REQUIRE(e.buffer_for_test().cursor.y == 1);
  REQUIRE(e.buffer_for_test().extra_carets[0].end.x == 2);
  REQUIRE(e.buffer_for_test().extra_carets[0].end.y == 0);
}

TEST_CASE("A multi-line insert lands at every caret too", "[jot][multicursor]")
{
  Editor &e = probe_editor();
  auto &core = e.host().core;
  core.set_buffer_content("a\nb");
  core.set_cursor(0, 1);
  REQUIRE(core.add_caret_at(1, 1));

  // What a snippet or a Lua insert hands the editor: one block, not one line.
  e.insert_string_for_test("X\nY");
  REQUIRE(core.buffer_content() == "aX\nY\nbX\nY");
  REQUIRE(e.buffer_for_test().cursor.x == 1);
  REQUIRE(e.buffer_for_test().cursor.y == 3);
  REQUIRE(e.buffer_for_test().extra_carets[0].end.x == 1);
  REQUIRE(e.buffer_for_test().extra_carets[0].end.y == 1);
}

TEST_CASE("Ctrl+Backspace at the top of the file leaves it alone", "[jot][multicursor]")
{
  Editor &e = probe_editor();
  auto &core = e.host().core;
  core.set_buffer_content("ab\ncd");
  core.set_cursor(0, 0);
  REQUIRE(core.add_caret_at(1, 2));

  // The caret at the file start has no word behind it; the other one still eats
  // its own word.
  e.delete_word_backward_for_test();
  REQUIRE(core.buffer_content() == "ab\n");
  REQUIRE(e.buffer_for_test().extra_carets[0].end.x == 0);
  REQUIRE(e.buffer_for_test().extra_carets[0].end.y == 0);
}

TEST_CASE("A box drag makes one caret per row", "[jot][multicursor][box]")
{
  Editor &e = probe_editor();
  auto &core = e.host().core;
  core.set_buffer_content("abcd\nabcdef\nab");
  core.set_cursor(0, 0);
  core.clear_extra_carets();

  e.select_box_for_test(1, 0, 3, 1);
  // Every row is cut at the same visual columns, and the pointer's row is the
  // primary caret.
  REQUIRE(core.selected_text() == "bcd");
  REQUIRE(core.extra_caret_count() == 1);
  REQUIRE(core.extra_caret_text(0) == "bcd");
  REQUIRE(e.buffer_for_test().cursor.x == 4);
  REQUIRE(e.buffer_for_test().cursor.y == 1);

  // The box is a selection like any other: one erase clears every row.
  e.delete_selection_for_test();
  REQUIRE(core.buffer_content() == "a\naef\nab");
}

TEST_CASE("A box drag up and left puts the caret on the box's left edge", "[jot][multicursor][box]")
{
  Editor &e = probe_editor();
  auto &core = e.host().core;
  core.set_buffer_content("abcd\nabcdef\nab");
  core.set_cursor(0, 0);
  core.clear_extra_carets();

  // Anchored on the short last row, so the corner column clamps there and the
  // rows above keep the anchor's columns.
  e.select_box_for_test(3, 2, 1, 0);
  REQUIRE(core.selected_text() == "bc");
  REQUIRE(core.extra_caret_count() == 2);
  REQUIRE(core.extra_caret_text(0) == "bc");
  REQUIRE(core.extra_caret_text(1) == "b");
  REQUIRE(e.buffer_for_test().cursor.x == 1);
  REQUIRE(e.buffer_for_test().cursor.y == 0);
}

TEST_CASE("A box drag cuts at visual columns, not bytes", "[jot][multicursor][box]")
{
  Editor &e = probe_editor();
  auto &core = e.host().core;
  // A tab is two cells wide here, and one byte in the line: the box's left
  // edge is two cells in, which is after the tab on the first row but two
  // characters into the second.
  core.set_buffer_content("\tab\nxxxx\nyy");
  core.set_cursor(0, 0);
  core.clear_extra_carets();

  e.select_box_for_test(1, 0, 4, 1);
  REQUIRE(core.selected_text() == "xx");
  REQUIRE(core.extra_caret_count() == 1);
  REQUIRE(core.extra_caret_text(0) == "ab");
  REQUIRE(e.buffer_for_test().extra_carets[0].start.x == 1);
}

TEST_CASE("Alt+drag through the mouse path grows a box", "[jot][multicursor][box]")
{
  Editor &e = probe_editor();
  auto &core = e.host().core;
  const std::string path = "/tmp/jot_multicursor_box.cpp";
  {
    std::ofstream out(path);
    out << "abcd\nabcdef\nab\n";
  }
  e.load_file(path);
  e.apply_resize_for_test(100, 30);
  e.render_for_test();

  const SplitPane &pane = e.pane_for_test();
  const int x = pane.x + 1 + gutter::width(e.buffer_for_test().line_count());
  // The pane's chrome is the renderer's business: find the row that holds line
  // 0 by clicking it, the way the link tests do.
  int top = pane_content_top(pane);
  for (int row = top; row < top + 8; row++)
  {
    e.reset_mouse_clicks_for_test();
    e.mouse_event_for_test(x, row, 1);
    e.mouse_event_for_test(x, row, 2);
    if (e.buffer_for_test().cursor.y == 0)
    {
      top = row;
      break;
    }
  }
  core.set_cursor(0, 0);
  core.clear_extra_carets();

  // Press on the second column of the first row, drag two rows down and two
  // columns right, release.
  e.mouse_alt_event_for_test(x + 1, top, 1);
  e.mouse_alt_event_for_test(x + 3, top + 2, 32);
  e.mouse_alt_event_for_test(x + 3, top + 2, 2);

  // The pointer ends on the short last row, so its column clamps there and the
  // rectangle is cut two cells wide on every row.
  REQUIRE(core.extra_caret_count() == 2);
  REQUIRE(core.selected_text() == "b");
  REQUIRE(core.extra_caret_text(0) == "bc");
  REQUIRE(core.extra_caret_text(1) == "bc");

  // A press and release on the same cell is still the plain Alt+click: the
  // caret it added stays, and no box grows around it.
  core.clear_extra_carets();
  core.set_cursor(0, 0);
  e.mouse_alt_event_for_test(x + 2, top, 1);
  e.mouse_alt_event_for_test(x + 2, top, 2);
  REQUIRE(core.extra_caret_count() == 1);
  REQUIRE_FALSE(e.buffer_for_test().selection.active);
}
