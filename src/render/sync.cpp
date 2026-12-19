// Push native UI state into the Lua layer once per frame so Lua-rendered
// surfaces (palette, side panels, ...) always see fresh editor state.
#include "core/editor.h"
#include "lua/api/api.h"
#include "ui/components.h"
#include <string>

void Editor::paint_viewport(const ViewportView &view)
{
  lua_api->emit_viewport(view);
}

void Editor::layout_split_panes(int x, int y, int width, int height)
{
  if (lua_api)
    lua_api->layout_split_panes(x, y, width, height);
}

bool Editor::route_modal_key(int key, bool ctrl, bool shift, bool alt)
{
  return lua_api && lua_api->route_modal_key(key, ctrl, shift, alt);
}

void Editor::paint_viewport_selection(const ViewportSelectionView &view)
{
  lua_api->emit_viewport_selection(view);
}

void Editor::paint_viewport_text(const std::vector<ViewportTextRun> &runs)
{
  lua_api->emit_viewport_text(runs);
}

void Editor::paint_fold_suffix(int x, int y, int available, int count, int bg)
{
  lua_api->emit_fold_suffix(x, y, available, count, bg);
}

void Editor::paint_pane_tabs(const PaneTabLayout &layout, int y, int drop_x)
{
  lua_api->emit_tabs(layout, y, drop_x, pane_tab_drag_active);
}

void Editor::paint_terminal_rows(const TerminalView &view, int fg, int bg,
                                 int start_row, int start_col, int end_row, int end_col)
{
  lua_api->emit_terminal_rows(view, fg, bg, start_row, start_col, end_row, end_col);
}

void Editor::paint_bottom_panel(const BottomPanelViewState &view)
{
  lua_api->emit_bottom_panel(view);
}

void Editor::paint_floating_terminal(const TerminalBox &box, int fg, int bg)
{
  lua_api->emit_floating_terminal(box, fg, bg);
}

void Editor::paint_terminal_sessions(const TerminalSessionListView &view)
{
  lua_api->emit_terminal_sessions(view);
}

void Editor::paint_problems(const ProblemsViewState &view)
{
  lua_api->emit_problems(view);
}

void Editor::paint_pane_border(const UIRect &rect, const UIBorderEdges &edges, int fg, int bg)
{
  lua_api->emit_pane_border(rect, edges, fg, bg);
}

void Editor::sync_lua_ui_surfaces()
{
  if (!lua_api)
  {
    lua_ui_prev_command_palette = false;
    lua_ui_prev_quick_pick = false;
    lua_ui_prev_popup = false;
    lua_ui_prev_hover_popup = false;
    lua_ui_prev_save_prompt = false;
    lua_ui_prev_rename_prompt = false;
    lua_ui_prev_quit_prompt = false;
    lua_ui_prev_tree_sitter_status = false;
    lua_ui_prev_telescope = false;
    lua_ui_prev_lsp_completion = false;
    lua_ui_prev_lsp_signature = false;
    lua_ui_prev_context_menu = false;
    lua_ui_prev_menu_dropdown = false;
    lua_ui_prev_search = false;
    lua_ui_prev_home = false;
    lua_ui_prev_sidebar = false;
    lua_ui_prev_side_panel = false;
    lua_ui_prev_settings = false;
    lua_ui_prev_winbar = false;
    lua_ui_prev_winbar_menu = false;
    return;
  }
  auto sync = [&](bool visible, bool &prev, const char *name)
  {
    if (prev && !visible)
    {
      lua_api->emit_lua_ui_close(name);
    }
    prev = visible;
  };
  sync(show_command_palette, lua_ui_prev_command_palette, "command_palette");
  sync(show_quick_pick, lua_ui_prev_quick_pick, "quick_pick");
  sync(popup.visible && popup.presentation == POPUP_MODAL, lua_ui_prev_popup, "popup");
  sync(popup.visible && popup.presentation != POPUP_MODAL, lua_ui_prev_hover_popup, "hover_popup");
  sync(show_save_prompt, lua_ui_prev_save_prompt, "save_prompt");
  sync(show_rename_prompt, lua_ui_prev_rename_prompt, "rename_prompt");
  sync(show_quit_prompt, lua_ui_prev_quit_prompt, "quit_prompt");
  sync(show_tree_sitter_status_modal, lua_ui_prev_tree_sitter_status, "tree_sitter_status");
  sync(show_lsp_status_modal, lua_ui_prev_lsp_status, "lsp_status");
  sync(telescope.is_active(), lua_ui_prev_telescope, "telescope");
  sync(lsp_completion_visible && !lsp_completion_items.empty(),
       lua_ui_prev_lsp_completion,
       "lsp_completion");
  sync(lsp_signature_visible && !lsp_signature_result.signatures.empty(),
       lua_ui_prev_lsp_signature,
       "lsp_signature");
  sync(show_context_menu, lua_ui_prev_context_menu, "context_menu");
  sync(show_menu_bar_dropdown, lua_ui_prev_menu_dropdown, "menu_dropdown");
  sync(search.visible(), lua_ui_prev_search, "search_panel");
  sync(show_home_menu, lua_ui_prev_home, "home_screen");
  // A zoomed terminal owns the pane area and the home menu owns the entire
  // frame (frame.cpp paints only the owning surface, the status line and
  // standalone floats on those paths), so the editor chrome floats are torn
  // down with either of them: a sidebar float left over from the last
  // workspace frame would otherwise keep painting the explorer over the menu
  // -- the "duplicate left pane" -- and swallow its mouse events, since
  // float_mouse() is hit-tested before the home handler. They come back on
  // their own: render_sidebar() and the dock renderers re-emit every frame
  // once the owning surface closes.
  const bool frame_owned = terminal_zoom_active || show_home_menu;
  sync(show_sidebar && !frame_owned, lua_ui_prev_sidebar, "sidebar");
  // The dock's Lua surface follows the tab as well as the dock. Every dock tab
  // but the tree-sitter playground hands the Lua kit a `side_panel` view and
  // the kit paints it in its own float; the playground draws itself natively
  // and never emits one, so a Lua float left over from the tab before it went
  // on being painted over the playground: the strip showed both tabs, the
  // playground was the active one, and the screen kept showing the plugin
  // panel it replaced. Closing the surface the moment the active tab is the one
  // without a Lua renderer is what lets the two be open side by side.
  const bool dock_lua_panel =
      show_right_panel;
  sync(dock_lua_panel && !frame_owned, lua_ui_prev_side_panel, "side_panel");
  sync(lsp_completion_visible && !lsp_completion_items.empty() && !frame_owned,
       lua_ui_prev_lsp_completion,
       "lsp_completion");
  sync(lsp_signature_visible && !lsp_signature_result.signatures.empty() && !frame_owned,
       lua_ui_prev_lsp_signature,
       "lsp_signature");
  // The settings float must be torn down when the menu closes (Esc, click
  // outside, :settings toggle): without the close emit the panel stays on
  // screen even though the scrim is gone.
  sync(show_settings_menu, lua_ui_prev_settings, "settings");
  // The winbar row and the cascade its crumbs open are Lua surfaces too, and
  // the same rule holds: a panel whose state is gone but whose close emit was
  // never sent stays painted over the pane -- a box with nothing behind it, so
  // nothing in it answers a click and nothing dismisses it. That is exactly
  // what an unclosed menu looks like.
  bool any_winbar = false;
  for (const SplitPane &pane : panes)
  {
    if (pane_has_winbar(pane))
    {
      any_winbar = true;
      break;
    }
  }
  sync(any_winbar && !frame_owned, lua_ui_prev_winbar, "winbar");
  sync(winbar_menu_open() && !frame_owned, lua_ui_prev_winbar_menu, "winbar_menu");
}

