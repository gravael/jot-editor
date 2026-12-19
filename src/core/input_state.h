#ifndef JOT_STATE_INPUT_STATE_H
#define JOT_STATE_INPUT_STATE_H

#include "core/buffer.h" // Cursor
#include "core/input.h"  // MouseSelectionMode
#include <vector>

// What the input path remembers between events: the live mouse selection, the
// click/hover tracking that turns a second press into a double-click and a
// resting pointer into a highlight, and the keystroke bookkeeping (the recent
// keys the keymap chords are matched against, and the press counter).
//
// Split out of editor_state.h (which is now the umbrella over src/core/);
// the members and their comments moved verbatim.
struct InputState
{
  bool mouse_selecting = false;
  MouseSelectionMode mouse_selection_mode = MOUSE_SELECT_CHAR;
  Cursor mouse_start;
  Cursor mouse_anchor_end;
  int mouse_press_screen_x = 0;
  int mouse_press_screen_y = 0;
  int mouse_press_buf_x = 0;
  int mouse_press_buf_y = 0;
  bool mouse_drag_started = false;
  // Alt+drag box selection: live from the press that started it until the
  // button comes back up, with the cell the drag started on. A box needs the
  // pointer to move before it means anything; a plain Alt+click stays one caret.
  bool mouse_box_selecting = false;
  Cursor mouse_box_anchor{0, 0};

  // Double-click detection per surface: the last press time/position, and how
  // many presses landed in a row (2 = word, 3 = line).
  long long last_left_click_ms;
  Cursor last_left_click_pos;
  int last_left_click_count = 0;

  long long last_sidebar_click_ms;
  int last_sidebar_click_row = 0;
  long long last_git_panel_click_ms = 0;
  int last_git_panel_click_row = -1;
  // Mouse hover tracking (motion events): the model row under the pointer in
  // the git panel, its view tab, and the hovered right-dock tab, -1 when none.
  // Purely visual -- selection is never overwritten by hover.
  int git_panel_hover_row = -1;
  int git_panel_hover_tab = -1;
  int right_panel_hover_tab = -1;
  long long last_tab_click_ms;
  int last_tab_clicked_index = 0;

  std::vector<int> recent_keys;
  long long keyboard_press_count;

  EditorMode mode = EditorMode::Normal;
  int modal_count = 0;
  char modal_operator = 0;
  char modal_textobj_mod = 0;
  char modal_find_char = 0;
  bool modal_find_forward = true;
  bool modal_find_till = false;
  bool clipboard_linewise = false;
  Cursor visual_anchor{0, 0};
  std::string which_key_mode = "n";
  // Visual goal column preserved across consecutive vertical motions (j/k, arrows, page moves).
  int vertical_goal_buf = -1;
  int vertical_goal_line = -1;
  int vertical_goal_col = -1;
  int vertical_goal_visual = -1;
};

#endif
