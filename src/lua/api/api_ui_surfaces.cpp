// Lua UI surface bridge: the jot.ui.handler registry (which surface renders
// through Lua) and every emit_* method that serializes native state into a
// payload table for those handlers. Split out of api_core.cpp.
#include "core/editor.h"
#include "lua/api/api.h"
#include "lua/api/api_internal.h"
#include "render/ui_internal.h"
#include "render/viewport_view.h"
#include "ui/components.h"
#include "ui/text.h"
#include <limits>
#include <tuple>
#include <utility>

#include <algorithm>
#include <string>
#include <vector>

extern "C"
{
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>
}

using namespace jot_lua;

bool LuaAPI::register_lua_ui_handler(const std::string &name, lua_State *L, int fn_index)
{
  lua_pushvalue(L, fn_index);
  const int ref = luaL_ref(L, LUA_REGISTRYINDEX);
  auto &handlers = loading_ui_handlers_ ? *loading_ui_handlers_ : lua_ui_handlers_;
  auto it = handlers.find(name);
  if (it != handlers.end())
  {
    luaL_unref(L, LUA_REGISTRYINDEX, it->second);
  }
  if (!loading_ui_handlers_)
    close_surface_floats(name);
  handlers[name] = ref;
  return true;
}

void LuaAPI::clear_lua_ui_handler(const std::string &name, bool clear_bundled)
{
  if (!lua_state)
    return;
  const auto erase = [&](auto &handlers)
  {
    const auto it = handlers.find(name);
    if (it == handlers.end())
      return;
    luaL_unref(static_cast<lua_State *>(lua_state), LUA_REGISTRYINDEX, it->second);
    handlers.erase(it);
  };
  if (loading_ui_handlers_)
    erase(*loading_ui_handlers_);
  else
  {
    erase(lua_ui_handlers_);
    if (clear_bundled)
      erase(bundled_ui_handlers_);
    close_surface_floats(name, clear_bundled ? std::optional<bool>{} : true);
  }
}

bool LuaAPI::has_lua_ui_handler(const std::string &name) const
{
  return lua_ui_handlers_.count(name) || bundled_ui_handlers_.count(name);
}

template <void (Editor::*Draw)()> void LuaAPI::draw_frame_component(LuaAPI &api)
{
  (api.editor->*Draw)();
}

bool LuaAPI::compose_frame(bool redraw)
{
  static const struct
  {
    const char *name;
    void (*draw)(LuaAPI &);
  } components[] = {
      {"home", draw_frame_component<&Editor::render_home_menu>},
      {"menu_bar", draw_frame_component<&Editor::render_menu_bar>},
      {"menu_dropdown", draw_frame_component<&Editor::render_menu_dropdown>},
      {"status_line", draw_frame_component<&Editor::render_status_line>},
      {"prompt", draw_frame_component<&Editor::render_prompt_modal>},
      {"tabline", draw_frame_component<&Editor::render_tabline>},
      {"layout_panes", draw_frame_component<&Editor::update_pane_layout>},
      {"sidebar", draw_frame_component<&Editor::render_sidebar>},
      {"panes", draw_frame_component<&Editor::render_panes>},
      {"sidebar_handle", draw_frame_component<&Editor::render_collapsed_sidebar_handle>},
      {"completion", draw_frame_component<&Editor::render_lsp_completion>},
      {"signature", draw_frame_component<&Editor::render_lsp_signature>},
      {"terminal", draw_frame_component<&Editor::render_integrated_terminal>},
      {"debugger", draw_frame_component<&Editor::render_debugger_panel>},
      {"git_panel", draw_frame_component<&Editor::render_git_panel>},
      {"git_diff", draw_frame_component<&Editor::render_git_diff_panel>},
      {"outline", draw_frame_component<&Editor::render_outline_panel>},
      {"plugin_panel", draw_frame_component<&Editor::render_plugin_panel>},
      {"tree_sitter_playground", draw_frame_component<&Editor::render_tree_sitter_playground_panel>},
      {"graphics", draw_frame_component<&Editor::render_frame_graphics>},
      {"telescope", draw_frame_component<&Editor::render_telescope>},
      {"command_palette", draw_frame_component<&Editor::render_command_palette>},
      {"quick_pick", draw_frame_component<&Editor::render_quick_pick>},
      {"settings", draw_frame_component<&Editor::render_settings_menu>},
      {"tree_sitter_status", draw_frame_component<&Editor::render_tree_sitter_status_modal>},
      {"lsp_status", draw_frame_component<&Editor::render_lsp_status_modal>},
      {"context_menu", draw_frame_component<&Editor::render_context_menu>},
      {"winbar_menu", draw_frame_component<&Editor::render_winbar_menu>},
      {"popup", draw_frame_component<&Editor::render_popup>},
      {"which_key", draw_frame_component<&Editor::render_which_key>},
      {"floating_terminal", draw_frame_component<&Editor::render_floating_terminal>},
      {"minibuffer", draw_frame_component<&Editor::render_minibuffer>},
      {"buffer_cursor", draw_frame_component<&Editor::place_buffer_cursor>},
      {"minibuffer_cursor", draw_frame_component<&Editor::place_minibuffer_cursor>},
      {"settings_cursor", draw_frame_component<&Editor::place_settings_cursor>},
      {"palette_cursor", draw_frame_component<&Editor::place_command_palette_cursor>},
      {"save_cursor", draw_frame_component<&Editor::place_save_prompt_cursor>},
      {"rename_cursor", draw_frame_component<&Editor::place_rename_prompt_cursor>},
      {"sidebar_rename_cursor", draw_frame_component<&Editor::place_sidebar_rename_cursor>},
      {"terminal_cursor", draw_frame_component<&Editor::place_integrated_terminal_cursor>},
      {"floating_terminal_cursor", draw_frame_component<&Editor::place_floating_terminal_cursor>},
      {"search_cursor", [](LuaAPI &api) { api.editor->search.place_cursor(); }},
      {"search", [](LuaAPI &api) { api.editor->search.render_panel(); }},
      {"dim", [](LuaAPI &api)
       {
         auto *ui = api.editor->ui;
         ui->dim_rect({0, 0, ui->get_render_width(), ui->get_height()});
       }},
      {"hide_cursor", [](LuaAPI &api) { api.ui_hide_cursor(); }},
      {"floats", [](LuaAPI &api) { api.render_floats(); }},
      {"floats_below_modal", [](LuaAPI &api)
       {
         api.begin_float_pass();
         api.render_float_layer(std::numeric_limits<int>::min(), kModalFloatZindex - 1);
       }},
      {"floats_at_or_above_modal", [](LuaAPI &api)
       { api.render_float_layer(kModalFloatZindex, std::numeric_limits<int>::max()); }},
  };

  lua_State *L = static_cast<lua_State *>(lua_state);
  const int top = lua_gettop(L);
  lua_rawgeti(L, LUA_REGISTRYINDEX, bundled_ui_handlers_.at("frame"));
  lua_newtable(L);
  lua_push_bool_field(L, "redraw", redraw);
  lua_push_bool_field(L, "top_bar", Editor::kTopBarVisible);
  lua_push_bool_field(L, "home", editor->show_home_menu);
  lua_push_bool_field(L, "sidebar", editor->show_sidebar);
  lua_push_bool_field(L, "terminal_zoom", editor->terminal_zoom_active);
  lua_push_bool_field(L, "telescope", editor->telescope.is_active());
  lua_push_bool_field(L, "telescope_query_focused", editor->telescope.focus() == TelescopeFocus::Query);
  lua_push_bool_field(L, "popup", editor->popup.visible);
  lua_push_bool_field(L, "popup_modal", editor->popup.presentation == POPUP_MODAL);
  lua_push_bool_field(L, "which_key", editor->show_which_key);
  lua_push_bool_field(L, "minibuffer", editor->show_minibuffer);
  lua_push_bool_field(L, "settings", editor->show_settings_menu);
  lua_push_bool_field(L, "palette", editor->show_command_palette);
  lua_push_bool_field(L, "search", editor->search.visible());
  lua_push_bool_field(L, "save", editor->show_save_prompt);
  lua_push_bool_field(L, "rename", editor->show_rename_prompt);
  lua_push_bool_field(L, "quit", editor->show_quit_prompt);
  lua_push_bool_field(L, "floating_terminal", editor->show_floating_terminal);
  lua_push_bool_field(L, "right_panel", editor->show_right_panel);
  lua_push_bool_field(L, "sidebar_focused", editor->focus_state == FOCUS_SIDEBAR);
  lua_push_bool_field(L, "sidebar_renaming", editor->sidebar_renaming);
  lua_push_bool_field(L, "has_pane", !editor->panes.empty());
  lua_push_bool_field(L, "menu_dropdown", editor->show_menu_bar_dropdown);
  lua_push_bool_field(L, "context_menu", editor->show_context_menu);
  lua_push_bool_field(L, "quick_pick", editor->show_quick_pick);
  lua_push_bool_field(L, "tree_sitter_status", editor->show_tree_sitter_status_modal);
  lua_push_bool_field(L, "lsp_status", editor->show_lsp_status_modal);
  const auto *terminal = editor->get_integrated_terminal();
  lua_push_bool_field(L, "terminal_focused", editor->show_integrated_terminal && terminal
                                            && terminal->is_focused());

  if (frame_components_ref_ == LUA_NOREF)
  {
    constexpr auto component_count = sizeof(components) / sizeof(components[0]);
    lua_createtable(L, 0, component_count);
    for (std::size_t i = 0; i < component_count; ++i)
    {
      lua_pushlightuserdata(L, this);
      lua_pushinteger(L, i);
      lua_pushcclosure(L, [](lua_State *state)
      {
        auto &api = *static_cast<LuaAPI *>(lua_touserdata(state, lua_upvalueindex(1)));
        if (!api.composing_frame_)
          return luaL_error(state, "frame drawing outside composition");
        components[lua_tointeger(state, lua_upvalueindex(2))].draw(api);
        return 0;
      }, 2);
      lua_setfield(L, -2, components[i].name);
    }
    frame_components_ref_ = luaL_ref(L, LUA_REGISTRYINDEX);
  }
  lua_rawgeti(L, LUA_REGISTRYINDEX, frame_components_ref_);
  lua_setfield(L, -2, "draw");
  composing_frame_ = true;
  const int result = protected_call(L, 1, 1, "Lua frame composition failed");
  composing_frame_ = false;
  const bool flush_cursor = result == LUA_OK && lua_toboolean(L, -1);
  lua_settop(L, top);
  return flush_cursor;
}

bool LuaAPI::route_modal_key(int key, bool ctrl, bool shift, bool alt, bool frontend)
{
  auto &ed = *editor;
  const bool winbar = ed.winbar_menu_open();
  const bool popup = frontend && ed.popup.visible && ed.popup.presentation == POPUP_MODAL;
  const bool palette = frontend && ed.show_command_palette;
  const bool search = frontend && ed.search.visible();
  const bool telescope = frontend && ed.telescope.is_active();
  if (!popup && !palette && !search && !telescope
      && (frontend || (!ed.show_settings_menu && !ed.show_home_menu)) && !ed.show_menu_bar_dropdown
      && !ed.show_context_menu && !winbar && !ed.show_tree_sitter_status_modal
      && !ed.show_lsp_status_modal && (frontend || !ed.show_quick_pick))
    return false;

  const auto handler = bundled_ui_handlers_.find("modal_key");
  if (handler == bundled_ui_handlers_.end())
    return false;
  lua_State *L = static_cast<lua_State *>(lua_state);
  const int top = lua_gettop(L);
  lua_rawgeti(L, LUA_REGISTRYINDEX, handler->second);
  lua_createtable(L, 0, 13);
  lua_push_bool_field(L, "popup", popup);
  lua_push_bool_field(L, "settings", !frontend && ed.show_settings_menu);
  lua_push_bool_field(L, "home", !frontend && ed.show_home_menu);
  lua_push_bool_field(L, "menu", ed.show_menu_bar_dropdown);
  lua_push_bool_field(L, "context", ed.show_context_menu);
  lua_push_bool_field(L, "winbar", winbar);
  lua_push_bool_field(L, "tree_sitter", ed.show_tree_sitter_status_modal);
  lua_push_bool_field(L, "lsp", ed.show_lsp_status_modal);
  lua_push_bool_field(L, "palette", palette);
  lua_push_bool_field(L, "search", search);
  lua_push_bool_field(L, "telescope", telescope);
  lua_push_bool_field(L, "picker", !frontend && ed.show_quick_pick);
  struct KeyDispatch
  {
    Editor &editor;
    int key;
    bool ctrl;
    bool shift;
    bool alt;
  } event{ed, key, ctrl, shift, alt};
  // Lua can retain closures, so the event is borrowed only until pcall returns.
  auto **slot = static_cast<KeyDispatch **>(lua_newuserdata(L, sizeof(KeyDispatch *)));
  *slot = &event;
  const int slot_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  lua_rawgeti(L, LUA_REGISTRYINDEX, slot_ref);
  lua_pushcclosure(L, [](lua_State *state)
  {
    auto *input = *static_cast<KeyDispatch **>(lua_touserdata(state, lua_upvalueindex(1)));
    if (!input)
      return luaL_error(state, "key dispatch is outside the event");
    auto &editor = input->editor;
    const std::string_view name(luaL_checkstring(state, 1));
    const int ch = input->key;
    // terminal_events normalizes Ctrl+A..Z (1..26) to lowercase letters with
    // ctrl=true; restore control codes for single-int modal handlers so Ctrl+C
    // dismisses modals and Ctrl+N/P navigate instead of typing into search boxes.
    int modal_ch = ch;
    if (input->ctrl && !input->alt)
    {
      if (!input->shift && (ch == 'c' || ch == 'C' || ch == 3))
      {
        modal_ch = 27;
      }
      else if (ch >= 'a' && ch <= 'z')
      {
        modal_ch = ch - 'a' + 1;
      }
      else if (ch >= 'A' && ch <= 'Z')
      {
        modal_ch = ch - 'A' + 1;
      }
    }
    else if (input->alt && ch >= 32 && ch < 127)
    {
      modal_ch = -1;
    }
    bool consumed = true;
    if (name == "popup") editor.handle_popup_input(modal_ch);
    else if (name == "settings") editor.handle_settings_input(modal_ch);
    else if (name == "home")
      consumed = editor.handle_home_menu_input(ch, input->ctrl, input->shift, input->alt);
    else if (name == "menu") editor.handle_menu_bar_input(modal_ch);
    else if (name == "context") editor.handle_context_menu_input(modal_ch);
    else if (name == "winbar") consumed = editor.handle_winbar_menu_input(modal_ch);
    else if (name == "tree_sitter") consumed = editor.handle_tree_sitter_status_input(modal_ch);
    else if (name == "lsp") editor.handle_lsp_status_input(modal_ch);
    else if (name == "palette") editor.handle_command_palette(ch, input->ctrl, input->shift, input->alt);
    else if (name == "search") editor.search.handle_panel_input(ch, input->ctrl, input->shift);
    else if (name == "telescope") editor.handle_telescope(modal_ch);
    else if (name == "picker") editor.handle_quick_pick_input(modal_ch);
    else consumed = false;
    lua_pushboolean(state, consumed);
    return 1;
  }, 1);
  lua_setfield(L, -2, "send");
  const int result = protected_call(L, 1, 1, "Lua modal key routing failed");
  const bool consumed = result == LUA_OK && lua_toboolean(L, -1);
  *slot = nullptr;
  luaL_unref(L, LUA_REGISTRYINDEX, slot_ref);
  lua_settop(L, top);
  return consumed;
}

void LuaAPI::layout_split_panes(int x, int y, int width, int height)
{
  const auto handler = bundled_ui_handlers_.find("split_panes");
  if (handler == bundled_ui_handlers_.end())
    return;
  auto &ed = *editor;
  lua_State *L = static_cast<lua_State *>(lua_state);
  const int top = lua_gettop(L);
  lua_rawgeti(L, LUA_REGISTRYINDEX, handler->second);
  lua_createtable(L, 0, 9);
  lua_push_int_field(L, "x", x);
  lua_push_int_field(L, "y", y);
  lua_push_int_field(L, "width", width);
  lua_push_int_field(L, "height", height);
  lua_push_int_field(L, "root", ed.pane_root + 1);
  const int count = static_cast<int>(ed.panes.size());
  const bool zoomed = ed.pane_zoom_active && count > 1 && ed.current_pane >= 0
                      && ed.current_pane < count;
  lua_push_bool_field(L, "zoomed", zoomed);
  lua_push_int_field(L, "current", ed.current_pane + 1);
  lua_push_int_field(L, "count", count);
  lua_pushcfunction(L, [](lua_State *state) -> int
  {
    const auto extent = static_cast<float>(luaL_checkinteger(state, 1));
    const auto ratio = static_cast<float>(luaL_checknumber(state, 2));
    lua_pushinteger(state, static_cast<int>(extent * ratio));
    return 1;
  });
  lua_setfield(L, -2, "scaled_extent");

  lua_createtable(L, ed.pane_tree.size(), 0);
  int index = 1;
  for (auto &node : ed.pane_tree)
  {
    lua_createtable(L, 0, 5);
    if (node.leaf)
    {
      lua_push_int_field(L, "pane", node.pane_index + 1);
    }
    else
    {
      lua_push_bool_field(L, "vertical", node.vertical);
      lua_push_int_field(L, "first", node.first + 1);
      lua_push_int_field(L, "second", node.second + 1);
      node.ratio = std::clamp(node.ratio, 0.1f, 0.9f);
      lua_pushnumber(L, node.ratio);
      lua_setfield(L, -2, "ratio");
    }
    lua_rawseti(L, -2, index++);
  }
  lua_setfield(L, -2, "nodes");

  if (protected_call(L, 1, 1, "Lua pane layout failed") == LUA_OK && lua_istable(L, -1))
  {
    for (int i = 0; i < count; ++i)
    {
      lua_rawgeti(L, -1, i + 1);
      if (lua_istable(L, -1))
      {
        auto &pane = ed.panes[i];
        const auto integer_at = [&](int position, int fallback)
        {
          lua_rawgeti(L, -1, position);
          const int value = lua_isnumber(L, -1) ? static_cast<int>(lua_tointeger(L, -1)) : fallback;
          lua_pop(L, 1);
          return value;
        };
        pane.x = std::clamp(integer_at(1, pane.x), x, x + width);
        pane.y = std::clamp(integer_at(2, pane.y), y, y + height);
        pane.w = std::clamp(integer_at(3, pane.w), 1, width);
        pane.h = std::clamp(integer_at(4, pane.h), 1, height);
      }
      lua_pop(L, 1);
    }
  }
  lua_settop(L, top);
}

bool LuaAPI::emit_lua_ui(const std::string &name,
                         const std::function<void(lua_State *, int)> &fill_payload)
{
  if (!lua_state || !editor)
  {
    return false;
  }
  const auto custom = lua_ui_handlers_.find(name);
  const auto bundled = bundled_ui_handlers_.find(name);
  if (custom == lua_ui_handlers_.end() && bundled == bundled_ui_handlers_.end())
  {
    return false;
  }
  lua_State *L = static_cast<lua_State *>(lua_state);
  const int top = lua_gettop(L);
  const int custom_ref = custom == lua_ui_handlers_.end() ? LUA_NOREF : custom->second;
  const int bundled_ref = bundled == bundled_ui_handlers_.end() ? LUA_NOREF : bundled->second;
  auto invoke = [&](int ref, bool is_override)
  {
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    if (fill_payload)
    {
      lua_newtable(L);
      fill_payload(L, lua_gettop(L));
    }
    else
    {
      lua_pushnil(L);
    }

    std::vector<std::tuple<int, int, UICell>> previous_cells;
    auto previous_painter = surface_paint_;
    if (is_override && editor->ui)
    {
      surface_paint_ = [&](int x, int y, const UICell &cell)
      {
        if (const auto *before = editor->ui->cell_at(x, y))
        {
          previous_cells.emplace_back(x, y, *before);
          if (previous_painter)
            previous_painter(x, y, cell);
          else
            editor->ui->paint_cell(x, y, cell);
        }
      };
    }
    const std::string previous_surface = std::exchange(current_emit_surface_, name);
    const bool previous_override = std::exchange(current_emit_is_override_, is_override);
    const int result = protected_call(L, 1, 1, "Lua UI handler error");
    current_emit_surface_ = previous_surface;
    current_emit_is_override_ = previous_override;
    surface_paint_ = std::move(previous_painter);
    const bool consumed = result == LUA_OK && lua_toboolean(L, -1);
    if (!consumed)
    {
      for (auto it = previous_cells.rbegin(); it != previous_cells.rend(); ++it)
      {
        const auto &[x, y, cell] = *it;
        editor->ui->paint_cell(x, y, cell);
      }
      close_surface_floats(name, is_override);
    }
    lua_settop(L, top);
    return consumed;
  };
  const bool consumed = custom_ref != LUA_NOREF && invoke(custom_ref, true);
  if (consumed && fill_payload)
  {
    close_surface_floats(name, false);
    return true;
  }
  const bool bundled_consumed = bundled_ref != LUA_NOREF && invoke(bundled_ref, false);
  return consumed || bundled_consumed;
}

namespace
{
  template <class Layout>
  void push_tab_strip(lua_State *L, int payload, const Layout &layout, const Theme &theme,
                      int y, int drop_x, bool dragging)
  {
    constexpr bool pane = std::is_same_v<Layout, PaneTabLayout>;
    const int origin = pane ? layout.x : 0;
    lua_push_bool_field(L, "pane", pane);
    lua_push_bool_field(L, "dragging", dragging);
    lua_push_int_field(L, "x", layout.x);
    lua_push_int_field(L, "y", y);
    lua_push_int_field(L, "w", layout.w);
    lua_push_int_field(L, "drop_x", drop_x);
    lua_push_int_field(L, "left_x", layout.scroll_left_x < 0 ? -1 : origin + layout.scroll_left_x);
    lua_push_int_field(L, "left_width", pane ? 0 : layout.scroll_left_end_x - layout.scroll_left_x);
    lua_push_str_field(L, "left_label", layout.scroll_left_label);
    lua_push_int_field(L, "overflow_x", layout.overflow_x < 0 ? -1 : origin + layout.overflow_x);
    lua_push_str_field(L, "overflow_label", layout.overflow_label);
    if constexpr (pane)
      lua_push_int_field(L, "right_width", 0);
    else
    {
      lua_push_int_field(L, "right_width", layout.overflow_label.empty() ? 0
                                          : layout.scroll_right_end_x - layout.scroll_right_x);
      lua_push_int_field(L, "right_x", layout.scroll_right_x);
    }

    lua_newtable(L);
    lua_push_int_field(L, "active_fg", theme.fg_tab_active);
    lua_push_int_field(L, "active_bg", theme.bg_tab_active);
    lua_push_int_field(L, "inactive_fg", theme.fg_tab_inactive);
    lua_push_int_field(L, "inactive_bg", theme.bg_tab_inactive);
    lua_push_int_field(L, "hover_fg", theme.fg_tab_hover);
    lua_push_int_field(L, "hover_bg", theme.bg_tab_hover);
    lua_push_int_field(L, "close", theme.fg_tab_close);
    lua_push_int_field(L, "comment", theme.fg_comment);
    lua_push_int_field(L, "target", theme.fg_tab_target);
    lua_push_int_field(L, "border", theme.fg_active_border);
    lua_push_int_field(L, "separator", theme.fg_tab_separator);
    lua_push_int_field(L, "drop", theme.fg_tab_drop);
    lua_push_int_field(L, "pin", theme.fg_tab_pin);
    lua_push_int_field(L, "other", theme.fg_tab_alt);
    lua_setfield(L, payload, "colors");

    lua_createtable(L, layout.segments.size(), 0);
    int index = 1;
    for (const auto &tab : layout.segments)
    {
      lua_newtable(L);
      lua_push_int_field(L, "x", origin + tab.x);
      lua_push_int_field(L, "width", std::max(1, tab.end_x - tab.x));
      lua_push_int_field(L, "label_x", origin + tab.label_x);
      lua_push_int_field(L, "close_x", origin + tab.close_x);
      lua_push_bool_field(L, "hidden_close", tab.hidden_close);
      lua_push_bool_field(L, "active", tab.active);
      lua_push_bool_field(L, "hovered", tab.hovered);
      lua_push_bool_field(L, "preview", tab.preview);
      lua_push_str_field(L, "label", tab.label);
      lua_push_str_field(L, "icon", tab.icon);
      lua_push_int_field(L, "icon_fg", tab.icon_fg);
      lua_push_str_field(L, "jump", tab.jump_letter ? std::string(1, tab.jump_letter) : "");
      if constexpr (!pane)
      {
        lua_push_int_field(L, "marker_x", tab.marker_x);
        lua_push_bool_field(L, "pinned", tab.pinned);
        lua_push_bool_field(L, "elsewhere", tab.visible_elsewhere);
        if (!tab.git_status.empty())
        {
          const auto [fg, bg] = ui_internal::git_tab_colors(theme, tab.git_status);
          lua_push_int_field(L, "git_fg", fg);
          lua_push_int_field(L, "git_bg", bg);
        }
      }
      lua_rawseti(L, -2, index++);
    }
    lua_setfield(L, payload, "tabs");
  }
} // namespace

void LuaAPI::emit_tabs(const FileTabLayout &layout, int drop_x, bool dragging)
{
  emit_lua_ui("tabs", [&](lua_State *L, int payload)
  { push_tab_strip(L, payload, layout, editor->theme, layout.y, drop_x, dragging); });
}

void LuaAPI::emit_tabs(const PaneTabLayout &layout, int y, int drop_x, bool dragging)
{
  emit_lua_ui("tabs", [&](lua_State *L, int payload)
  { push_tab_strip(L, payload, layout, editor->theme, y, drop_x, dragging); });
}

void LuaAPI::emit_minibuffer()
{
  auto &ed = *editor;
  const auto &theme = ed.theme;
  emit_lua_ui("minibuffer", [&](lua_State *L, int)
  {
    lua_push_int_field(L, "y", ed.ui->get_height() - 1);
    lua_push_int_field(L, "w", ed.ui->get_render_width());
    lua_push_str_field(L, "label", ed.minibuffer_label);
    lua_push_str_field(L, "input", ed.minibuffer_input);
    lua_push_int_field(L, "fg", ed.isearch_failed ? theme.fg_status_error : theme.fg_command);
    lua_push_int_field(L, "bg", theme.bg_command);
    lua_push_int_field(L, "comment", theme.fg_comment);
    lua_push_int_field(L, "matches", ed.minibuffer_kind == MINIBUFFER_FIND_FILE
                                        ? ed.minibuffer_matches.size() : 0);
    lua_push_bool_field(L, "search", ed.minibuffer_kind == MINIBUFFER_ISEARCH);
    lua_push_bool_field(L, "regex", ed.isearch_regex);
  });
}

void LuaAPI::emit_pane_border(const UIRect &rect, const UIBorderEdges &edges, int fg, int bg)
{
  if (!edges.top && !edges.bottom && !edges.left && !edges.right)
    return;
  emit_lua_ui("pane_border", [&](lua_State *L, int)
  {
    lua_push_int_field(L, "x", rect.x);
    lua_push_int_field(L, "y", rect.y);
    lua_push_int_field(L, "w", std::max(1, std::min(rect.w, editor->ui->get_render_width() - rect.x)));
    lua_push_int_field(L, "h", rect.h);
    lua_push_int_field(L, "fg", fg);
    lua_push_int_field(L, "bg", bg);
    lua_push_bool_field(L, "top", edges.top);
    lua_push_bool_field(L, "bottom", edges.bottom);
    lua_push_bool_field(L, "left", edges.left);
    lua_push_bool_field(L, "right", edges.right);
    lua_push_bool_field(L, "join_left", edges.join_left);
    lua_push_bool_field(L, "join_right", edges.join_right);
    lua_push_bool_field(L, "flush_right", edges.flush_right);
  });
}

void LuaAPI::emit_menu_bar(int width, const std::vector<std::string> &labels, int selected)
{
  const auto &theme = editor->theme;
  emit_lua_ui("menu_bar", [&](lua_State *L, int payload)
  {
    lua_push_int_field(L, "w", width);
    lua_push_int_field(L, "selected", selected);
    lua_push_int_field(L, "fg", theme.fg_status);
    lua_push_int_field(L, "bg", theme.bg_status);
    lua_push_int_field(L, "selected_fg", theme.fg_selection);
    lua_push_int_field(L, "selected_bg", theme.bg_selection);
    lua_createtable(L, labels.size(), 0);
    int index = 1;
    for (const auto &label : labels)
    {
      lua_pushlstring(L, label.data(), label.size());
      lua_rawseti(L, -2, index++);
    }
    lua_setfield(L, payload, "labels");
  });
}

void LuaAPI::emit_resize_guide(int x, int y, int w, int h)
{
  emit_lua_ui("resize_guide", [&](lua_State *L, int)
  {
    lua_push_int_field(L, "x", x);
    lua_push_int_field(L, "y", y);
    lua_push_int_field(L, "w", w);
    lua_push_int_field(L, "h", h);
    lua_push_int_field(L, "fg", editor->theme.fg_active_border);
    lua_push_int_field(L, "bg", editor->theme.bg_active_border);
  });
}

void LuaAPI::emit_bottom_panel(const BottomPanelViewState &view)
{
  const auto &theme = editor->theme;
  emit_lua_ui("bottom_panel", [&](lua_State *L, int payload)
  {
    lua_push_int_field(L, "x", view.box.x);
    lua_push_int_field(L, "y", view.box.y);
    lua_push_int_field(L, "w", view.box.w);
    lua_push_int_field(L, "h", view.box.h);
    lua_push_int_field(L, "fg", view.fg);
    lua_push_int_field(L, "bg", view.bg);
    lua_push_int_field(L, "default_bg", theme.bg_default);
    lua_push_int_field(L, "sidebar_bg", theme.bg_sidebar);
    lua_push_int_field(L, "sidebar_w",
                       (!view.zoomed && editor->show_sidebar) ? editor->effective_sidebar_width()
                                                              : 0);
    lua_push_int_field(L, "header_bg", theme.bg_terminal_tab_inactive);
    lua_push_int_field(L, "active_bg", theme.bg_terminal_tab_active);
    lua_push_int_field(L, "accent", theme.fg_active_border);
    lua_push_int_field(L, "separator", theme.fg_terminal_tab_separator);
    lua_push_int_field(L, "border", theme.fg_panel_border);
    lua_push_int_field(L, "focused", theme.fg_terminal_tab_focused);
    lua_push_int_field(L, "focused_bg", theme.bg_terminal_tab_focused);
    lua_push_int_field(L, "active", theme.fg_terminal_tab_active);
    lua_push_int_field(L, "inactive", theme.fg_terminal_tab_inactive);
    lua_push_int_field(L, "add", theme.fg_terminal_tab_plus);
    lua_push_int_field(L, "close", theme.fg_terminal_tab_close);
    lua_push_int_field(L, "header_y", view.header_y);
    lua_push_bool_field(L, "rule", view.rule);
    lua_push_bool_field(L, "right_edge", view.right_edge);
    lua_push_bool_field(L, "zoomed", view.zoomed);
    lua_push_bool_field(L, "terminal_focused", view.terminal_focused);
    lua_push_bool_field(L, "terminal_active", view.terminal_active);
    lua_push_int_field(L, "scroll_offset", view.scroll_offset);
    lua_push_int_field(L, "session_count", view.session_count);
    lua_push_int_field(L, "session_name_x", view.session_name_x);
    lua_push_str_field(L, "session_name", view.session_name);
    lua_push_str_field(L, "session_detail", view.session_detail);

    lua_createtable(L, view.tabs.size(), 0);
    int index = 1;
    for (const auto &tab : view.tabs)
    {
      lua_createtable(L, 0, 4);
      lua_push_int_field(L, "x", tab.x);
      lua_push_str_field(L, "label", tab.label);
      lua_push_bool_field(L, "active", tab.active);
      lua_push_bool_field(L, "hovered", tab.hovered);
      lua_rawseti(L, -2, index++);
    }
    lua_setfield(L, payload, "tabs");

    lua_createtable(L, view.actions.size(), 0);
    index = 1;
    for (const auto &action : view.actions)
    {
      lua_createtable(L, 0, 3);
      lua_push_int_field(L, "x", action.x);
      lua_push_int_field(L, "kind", action.kind);
      lua_push_bool_field(L, "hovered", action.hovered);
      lua_rawseti(L, -2, index++);
    }
    lua_setfield(L, payload, "actions");
  });
}

void LuaAPI::emit_floating_terminal(const TerminalBox &box, int fg, int bg)
{
  const auto &theme = editor->theme;
  const IntegratedTerminal *ft = editor->floating_terminal.get();
  emit_lua_ui("floating_terminal", [&](lua_State *L, int)
  {
    lua_push_int_field(L, "x", box.x);
    lua_push_int_field(L, "y", box.y);
    lua_push_int_field(L, "w", box.w);
    lua_push_int_field(L, "h", box.h);
    lua_push_int_field(L, "fg", fg);
    lua_push_int_field(L, "bg", bg);
    lua_push_int_field(L, "default_bg", theme.bg_default);
    lua_push_int_field(L, "border", theme.fg_panel_border);
    lua_push_int_field(L, "accent", theme.fg_active_border);
    lua_push_int_field(L, "focused", theme.fg_terminal_tab_focused);
    lua_push_int_field(L, "focused_bg", theme.bg_terminal_tab_focused);
    lua_push_int_field(L, "inactive", theme.fg_terminal_tab_inactive);
    lua_push_str_field(L, "title", ft ? ft->get_title() : "");
    lua_push_int_field(L, "scroll_offset", ft ? ft->get_scroll_offset() : 0);
    lua_push_bool_field(L, "altscreen", ft ? ft->is_altscreen() : false);
    lua_push_bool_field(L, "is_focused", ft ? ft->is_focused() : false);
  });
}

void LuaAPI::emit_terminal_sessions(const TerminalSessionListView &view)
{
  const auto &theme = editor->theme;
  emit_lua_ui("terminal_sessions", [&](lua_State *L, int payload)
  {
    lua_push_int_field(L, "x", view.box.x);
    lua_push_int_field(L, "y", view.box.y);
    lua_push_int_field(L, "w", view.box.w);
    lua_push_int_field(L, "h", view.box.h);
    lua_push_int_field(L, "bg", theme.bg_terminal);
    lua_push_int_field(L, "active_bg", theme.bg_terminal_tab_active);
    lua_push_int_field(L, "accent", theme.fg_active_border);
    lua_push_int_field(L, "close", theme.fg_terminal_tab_close);
    lua_push_int_field(L, "separator", theme.fg_terminal_tab_separator);
    lua_push_int_field(L, "active", theme.fg_terminal_tab_active);
    lua_push_int_field(L, "inactive", theme.fg_terminal_tab_inactive);
    lua_push_int_field(L, "focused", theme.fg_terminal_tab_focused);
    lua_createtable(L, view.sessions.size(), 0);
    int index = 1;
    for (const auto &session : view.sessions)
    {
      lua_createtable(L, 0, 4);
      lua_push_str_field(L, "label", session.label);
      lua_push_bool_field(L, "active", session.active);
      lua_push_bool_field(L, "focused", session.focused);
      lua_push_bool_field(L, "alive", session.alive);
      lua_rawseti(L, -2, index++);
    }
    lua_setfield(L, payload, "sessions");
  });
}

void LuaAPI::emit_problems(const ProblemsViewState &view)
{
  const auto &theme = editor->theme;
  emit_lua_ui("problems", [&](lua_State *L, int payload)
  {
    lua_push_int_field(L, "x", view.box.x);
    lua_push_int_field(L, "y", view.box.y);
    lua_push_int_field(L, "w", view.box.w);
    lua_push_int_field(L, "bg", theme.bg_terminal);
    lua_push_int_field(L, "fg", theme.fg_default);
    lua_push_int_field(L, "comment", theme.fg_comment);
    lua_push_int_field(L, "accent", theme.fg_active_border);
    lua_push_int_field(L, "error", theme.fg_diagnostic_error);
    lua_push_int_field(L, "warning", theme.fg_diagnostic_warning);
    lua_push_int_field(L, "info", theme.fg_diagnostic_info);
    lua_push_int_field(L, "hint", theme.fg_diagnostic_hint);
    lua_push_str_field(L, "summary", view.summary);
    lua_createtable(L, view.problems.size(), 0);
    int index = 1;
    for (const auto &problem : view.problems)
    {
      lua_createtable(L, 0, 4);
      lua_push_str_field(L, "label", problem.label);
      lua_push_str_field(L, "location", problem.location);
      lua_push_int_field(L, "severity", problem.severity);
      lua_push_bool_field(L, "selected", problem.selected);
      lua_rawseti(L, -2, index++);
    }
    lua_setfield(L, payload, "problems");
  });
}

void LuaAPI::emit_terminal_rows(const TerminalView &view, int fg, int bg,
                                int start_row, int start_col, int end_row, int end_col)
{
  auto &ed = *editor;
  const int height = std::max(1, view.h);
  const auto rows = view.term->get_recent_output_rows(height);
  emit_lua_ui("terminal_rows", [&](lua_State *L, int payload)
  {
    lua_push_int_field(L, "x", view.x);
    lua_push_int_field(L, "y", view.y);
    lua_push_int_field(L, "w", std::max(1, view.w));
    lua_push_int_field(L, "h", height);
    lua_push_int_field(L, "fg", fg);
    lua_push_int_field(L, "bg", bg);
    lua_push_int_field(L, "top_row", view.term->get_top_visible_row(height));
    lua_push_int_field(L, "selection_bg", ed.theme.bg_selection);
    lua_push_int_field(L, "link_fg", ed.theme.fg_function);
    const bool inactive = !view.term->is_active()
        && std::all_of(rows.begin(), rows.end(), [](const auto &row)
           { return row.text.empty() && row.cells.empty(); });
    lua_push_bool_field(L, "inactive", inactive);

    if (end_row >= 0)
    {
      lua_newtable(L);
      lua_push_int_field(L, "top", start_row);
      lua_push_int_field(L, "bottom", end_row);
      lua_push_int_field(L, "left", start_col);
      lua_push_int_field(L, "right", end_col);
      lua_setfield(L, payload, "selection");
    }
    if (ed.terminal_link_hover_active && ed.terminal_link_hover_in_float == view.floating)
    {
      lua_newtable(L);
      lua_push_int_field(L, "row", ed.terminal_link_hover_row);
      lua_push_int_field(L, "left", ed.terminal_link_hover_start);
      lua_push_int_field(L, "right", ed.terminal_link_hover_end);
      lua_setfield(L, payload, "link");
    }

    const int count = std::min(height, static_cast<int>(rows.size()));
    lua_createtable(L, count, 0);
    for (int row_index = 0; row_index < count; ++row_index)
    {
      const auto &row = rows[row_index];
      lua_createtable(L, 2, 0);
      lua_pushlstring(L, row.text.data(), row.text.size());
      lua_rawseti(L, -2, 1);
      if (!row.cells.empty())
      {
        lua_createtable(L, row.cells.size() * 4, 0);
        int index = 1;
        for (const auto &cell : row.cells)
        {
          const auto colors = IntegratedTerminal::resolve_cell_colors(cell, fg, bg);
          const int attrs = (cell.bold ? 1 : 0) | (cell.italic ? 2 : 0)
                            | (cell.underline == 1 ? 4 : (cell.underline == 2 ? 8 : 0));
          lua_pushlstring(L, cell.ch.data(), cell.ch.size());
          lua_rawseti(L, -2, index++);
          lua_pushinteger(L, colors.fg);
          lua_rawseti(L, -2, index++);
          lua_pushinteger(L, colors.bg);
          lua_rawseti(L, -2, index++);
          lua_pushinteger(L, attrs);
          lua_rawseti(L, -2, index++);
        }
        lua_rawseti(L, -2, 2);
      }
      lua_rawseti(L, -2, row_index + 1);
    }
    lua_setfield(L, payload, "rows");
  });
}

void LuaAPI::emit_image_view(int x, int y, int w, int h)
{
  const auto &image = editor->image_viewer;
  const auto &theme = editor->theme;
  emit_lua_ui("image_view", [&](lua_State *L, int payload)
  {
    lua_push_int_field(L, "x", x);
    lua_push_int_field(L, "y", y);
    lua_push_int_field(L, "w", w);
    lua_push_int_field(L, "h", h);
    lua_push_int_field(L, "fg", theme.fg_default);
    lua_push_int_field(L, "bg", theme.bg_default);
    lua_push_int_field(L, "panel_bg", theme.bg_image_border);
    lua_push_int_field(L, "comment", theme.fg_comment);
    const int width = image.get_view_w();
    const int height = image.get_view_h();
    if (width <= 2 || height <= 2)
      return;

    lua_newtable(L);
    const int panel = lua_gettop(L);
    lua_push_int_field(L, "x", image.get_view_x());
    lua_push_int_field(L, "y", image.get_view_y());
    lua_push_int_field(L, "w", width);
    lua_push_int_field(L, "h", height);
    lua_push_str_field(L, "status", image.get_status_text());
    lua_newtable(L);
    if (!image.real_graphics_shown())
    {
      const auto &lines = image.get_preview_lines();
      const auto &pixels = image.get_color_preview_bg();
      const int end = image.get_preview_scroll() + height - 2;
      int index = 1;
      for (int row = image.get_preview_scroll(); row < end; ++row)
      {
        if (row < static_cast<int>(lines.size()))
        {
          const auto &line = lines[row];
          lua_pushlstring(L, line.data(), std::min(line.size(), static_cast<size_t>(width - 2)));
        }
        else
        {
          const int pixel_row = row - static_cast<int>(lines.size()) - 1;
          if (image.has_color_preview_data() && pixel_row >= 0 && pixel_row < static_cast<int>(pixels.size()))
          {
            const auto &colors = pixels[pixel_row];
            const int count = std::min(static_cast<int>(colors.size()), width - 2);
            lua_createtable(L, count, 0);
            for (int col = 0; col < count; ++col)
            {
              lua_pushinteger(L, colors[col]);
              lua_rawseti(L, -2, col + 1);
            }
          }
          else
            lua_pushliteral(L, "");
        }
        lua_rawseti(L, -2, index++);
      }
    }
    lua_setfield(L, panel, "preview");
    lua_setfield(L, payload, "view");
  });
}

void LuaAPI::emit_viewport_text(const std::vector<ViewportTextRun> &runs)
{
  if (runs.empty())
    return;
  // Fast path: when no user plugin overrides viewport_text, paint runs directly
  // instead of marshaling 11*N values through Lua and back into jot.screen.write.
  if (lua_ui_handlers_.count("viewport_text") == 0 && editor && editor->ui)
  {
    UI *ui = editor->ui;
    for (const auto &run : runs)
    {
      ui->draw_text(run.x,
                    run.y,
                    run.text,
                    run.fg,
                    run.bg,
                    run.bold,
                    run.italic,
                    run.underline,
                    run.underline_fg,
                    run.fg_rgb,
                    run.bg_rgb,
                    run.dim);
    }
    return;
  }
  emit_lua_ui("viewport_text", [&](lua_State *L, int payload)
  {
    lua_createtable(L, static_cast<int>(runs.size() * 11), 0);
    int index = 1;
    const auto integer = [&](lua_Integer value)
    {
      lua_pushinteger(L, value);
      lua_rawseti(L, -2, index++);
    };
    for (const auto &run : runs)
    {
      integer(run.x);
      integer(run.y);
      lua_pushlstring(L, run.text.data(), run.text.size());
      lua_rawseti(L, -2, index++);
      integer(run.fg);
      integer(run.bg);
      integer((run.bold ? 1 : 0) + (run.italic ? 2 : 0));
      integer(run.underline);
      integer(run.underline_fg);
      integer(run.fg_rgb == kNoRgb ? -1 : static_cast<lua_Integer>(run.fg_rgb));
      integer(run.bg_rgb == kNoRgb ? -1 : static_cast<lua_Integer>(run.bg_rgb));
      integer(run.dim ? 1 : 0);
    }
    lua_setfield(L, payload, "runs");
  });
}

void LuaAPI::emit_viewport_selection(const ViewportSelectionView &view)
{
  const auto &theme = editor->theme;
  emit_lua_ui("viewport_selection", [&](lua_State *L, int payload)
  {
    lua_push_int_field(L, "x", view.x);
    lua_push_int_field(L, "y", view.y);
    lua_push_int_field(L, "width", view.width);
    lua_push_int_field(L, "cursor_x", view.cursor_x);
    lua_push_int_field(L, "fg", theme.fg_default);
    lua_push_int_field(L, "bg", theme.bg_default);
    lua_push_int_field(L, "cursor_fg", theme.fg_cursor);
    lua_push_int_field(L, "cursor_bg", theme.bg_cursor);
    lua_push_int_field(L, "selection_fg", theme.fg_selection);
    lua_push_int_field(L, "selection_bg", theme.bg_selection);
    lua_createtable(L, 0, view.point_carets.size());
    for (int x : view.point_carets)
    {
      lua_pushboolean(L, true);
      lua_rawseti(L, -2, x);
    }
    lua_setfield(L, payload, "point_carets");
  });
}

void LuaAPI::emit_fold_suffix(int x, int y, int available, int count, int bg)
{
  emit_lua_ui("fold_suffix", [&](lua_State *L, int)
  {
    lua_push_int_field(L, "x", x);
    lua_push_int_field(L, "y", y);
    lua_push_int_field(L, "available", available);
    lua_push_int_field(L, "count", count);
    lua_push_int_field(L, "fg", editor->theme.fg_comment);
    lua_push_int_field(L, "bg", bg);
  });
}

void LuaAPI::emit_viewport(const ViewportView &view)
{
  emit_lua_ui("viewport", [&](lua_State *L, int payload)
  {
    lua_push_int_field(L, "x", view.x);
    lua_push_int_field(L, "y", view.y);
    lua_push_int_field(L, "w", view.w);
    lua_push_int_field(L, "h", view.h);
    lua_push_int_field(L, "content_width", view.content_width);
    lua_push_int_field(L, "gutter_width", view.gutter_width);
    lua_push_int_field(L, "cursor_line", view.cursor_line);
    lua_push_bool_field(L, "relative_numbers", view.relative_numbers);
    lua_push_bool_field(L, "highlight_cursor_line", view.highlight_cursor_line);
    lua_push_bool_field(L, "unsupported", view.unsupported);
    lua_push_bool_field(L, "placeholder", view.placeholder);
    const Theme &theme = editor->theme;
    lua_push_int_field(L, "fg", theme.fg_default);
    lua_push_int_field(L, "bg", theme.bg_default);
    lua_push_int_field(L, "number_fg", theme.fg_line_num);
    lua_push_int_field(L, "number_bg", theme.bg_line_num);
    lua_push_int_field(L, "cursor_number_fg", theme.fg_cursor_line_num);
    lua_push_int_field(L, "cursor_line_bg", theme.bg_cursor_line);
    lua_push_int_field(L, "comment", theme.fg_comment);
    lua_createtable(L, view.rows.size() * 3, 0);
    int index = 1;
    for (const auto &row : view.rows)
    {
      lua_pushinteger(L, row.line);
      lua_rawseti(L, -2, index++);
      lua_pushinteger(L, row.band_background);
      lua_rawseti(L, -2, index++);
      lua_pushinteger(L, row.diagnostic_foreground);
      lua_rawseti(L, -2, index++);
    }
    lua_setfield(L, payload, "rows");
  });
}

void LuaAPI::emit_minimap(int x, int y, int w, int h, int buffer_id)
{
  if (buffer_id < 0 || buffer_id >= static_cast<int>(editor->buffers.size()) || w <= 0 || h <= 0)
    return;

  const auto &buf = editor->get_buffer(buffer_id);
  emit_lua_ui("minimap", [&](lua_State *L, int payload)
  {
    lua_push_int_field(L, "x", x);
    lua_push_int_field(L, "y", y);
    lua_push_int_field(L, "w", w);
    lua_push_int_field(L, "h", h);
    lua_push_int_field(L, "lines", buf.line_count());
    lua_push_int_field(L, "scroll", buf.scroll_offset);
    lua_push_int_field(L, "viewport_height", editor->get_pane().h);
    lua_push_int_field(L, "fg", editor->theme.fg_minimap);
    lua_push_int_field(L, "bg", editor->theme.bg_minimap);
    lua_push_int_field(L, "selection_bg", editor->theme.bg_selection);

    lua_pushlightuserdata(L, this);
    lua_pushinteger(L, buffer_id);
    lua_pushinteger(L, w);
    lua_pushinteger(L, h);
    lua_pushcclosure(L, [](lua_State *state)
    {
      auto &api = *static_cast<LuaAPI *>(lua_touserdata(state, lua_upvalueindex(1)));
      const int id = lua_tointeger(state, lua_upvalueindex(2));
      if (!api.composing_frame_ || id < 0 || id >= static_cast<int>(api.editor->buffers.size()))
        return luaL_error(state, "minimap sampled outside the frame");
      const int width = lua_tointeger(state, lua_upvalueindex(3));
      const int height = lua_tointeger(state, lua_upvalueindex(4));
      luaL_checktype(state, 1, LUA_TTABLE);
      auto &buffer = api.editor->get_buffer(id);
      const int size = std::min(static_cast<int>(lua_rawlen(state, 1)), height);
      lua_createtable(state, size, 0);
      for (int row = 1; row <= size; ++row)
      {
        lua_rawgeti(state, 1, row);
        const lua_Integer line = luaL_checkinteger(state, -1);
        lua_pop(state, 1);
        lua_createtable(state, 2, 0);
        if (line < 0 || line >= static_cast<lua_Integer>(buffer.line_count()))
        {
          lua_pushliteral(state, "");
          lua_rawseti(state, -2, 1);
        }
        else
        {
          const int columns = width * 4;
          const std::string &text = buffer.line(line);
          const int length = std::min(static_cast<int>(text.size()), columns);
          lua_pushlstring(state, text.data(), length);
          lua_rawseti(state, -2, 1);
          const auto &colors = api.editor->get_line_syntax_colors(buffer, line, std::max(16, columns + 8));
          const int color_count = std::min(length, static_cast<int>(colors.size()));
          lua_createtable(state, color_count, 0);
          for (int col = 0; col < color_count; ++col)
          {
            lua_pushinteger(state, colors[col].second);
            lua_rawseti(state, -2, col + 1);
          }
          lua_rawseti(state, -2, 2);
        }
        lua_rawseti(state, -2, row);
      }
      return 1;
    }, 4);
    lua_setfield(L, payload, "sample");
  });
}

bool LuaAPI::emit_lua_ui_close(const std::string &name)
{
  return emit_lua_ui(name, nullptr);
}

void LuaAPI::push_ui_colors(lua_State *L, int t)
{
  const Theme &th = editor ? editor->get_theme() : Theme{};
  lua_newtable(L);
  const int c = lua_gettop(L);
  lua_set_int_field(L, c, "fg", th.fg_command);
  lua_set_int_field(L, c, "bg", th.bg_command);
  lua_set_int_field(L, c, "default_fg", th.fg_default);
  lua_set_int_field(L, c, "default_bg", th.bg_default);
  // Sidebar / home + status line slots.
  lua_set_int_field(L, c, "sidebar_fg", th.fg_sidebar);
  lua_set_int_field(L, c, "sidebar_bg", th.bg_sidebar);
  lua_set_int_field(L, c, "sidebar_dir", th.fg_sidebar_directory);
  lua_set_int_field(L, c, "sidebar_sel_fg", th.fg_sidebar_selected);
  lua_set_int_field(L, c, "sidebar_sel_bg", th.bg_sidebar_selected);
  lua_set_int_field(L, c, "sidebar_sel_inactive_fg", th.fg_sidebar_selected_inactive);
  lua_set_int_field(L, c, "sidebar_sel_inactive_bg", th.bg_sidebar_selected_inactive);
  lua_set_int_field(L, c, "sidebar_border", th.fg_sidebar_border);
  lua_set_int_field(L, c, "active_border", th.fg_active_border);
  lua_set_int_field(L, c, "diag_error", th.fg_diagnostic_error);
  lua_set_int_field(L, c, "diag_warning", th.fg_diagnostic_warning);
  lua_set_int_field(L, c, "diag_info", th.fg_diagnostic_info);
  lua_set_int_field(L, c, "diag_hint", th.fg_diagnostic_hint);
  lua_set_int_field(L, c, "status_fg", th.fg_status);
  lua_set_int_field(L, c, "status_bg", th.bg_status);
  lua_set_int_field(L, c, "status_file_fg", th.fg_status_file);
  lua_set_int_field(L, c, "status_file_bg", th.bg_status_file);
  lua_set_int_field(L, c, "status_message", th.fg_status_message);
  lua_set_int_field(L, c, "status_muted_fg", th.fg_status_muted);
  lua_set_int_field(L, c, "status_muted_bg", th.bg_status_muted);
  lua_set_int_field(L, c, "status_logo_fg", th.fg_status_logo);
  lua_set_int_field(L, c, "status_logo_bg", th.bg_status_logo);
  lua_set_int_field(L, c, "status_info_bg", th.bg_status_info);
  lua_set_int_field(L, c, "status_warning_bg", th.bg_status_warning);
  lua_set_int_field(L, c, "status_error_bg", th.bg_status_error);
  lua_set_int_field(L, c, "panel_bg", th.bg_panel_border);
  lua_set_int_field(L, c, "border", th.fg_panel_border);
  lua_set_int_field(L, c, "selection_fg", th.fg_selection);
  lua_set_int_field(L, c, "selection_bg", th.bg_selection);
  // Tab strips (the right dock's panel tabs and the git/debugger view tabs) draw
  // the same pairs the native strips do. Without them the Lua sides fall back to
  // accent over selection_bg, which collide in any theme where the two are equal
  // (a scheme that inks both with one colour), painting the active tab
  // invisible.
  lua_set_int_field(L, c, "fg_terminal_tab_focused", th.fg_terminal_tab_focused);
  lua_set_int_field(L, c, "bg_terminal_tab_focused", th.bg_terminal_tab_focused);
  lua_set_int_field(L, c, "fg_terminal_tab_inactive", th.fg_terminal_tab_inactive);
  lua_set_int_field(L, c, "bg_terminal_tab_inactive", th.bg_terminal_tab_inactive);
  lua_set_int_field(L, c, "comment", th.fg_comment);
  // The breadcrumb winbar (render/winbar.cpp).
  lua_set_int_field(L, c, "winbar_fg", th.fg_winbar);
  lua_set_int_field(L, c, "winbar_bg", th.bg_winbar);
  lua_set_int_field(L, c, "winbar_crumb_fg", th.fg_winbar_crumb);
  lua_set_int_field(L, c, "winbar_separator", th.fg_winbar_separator);
  lua_set_int_field(L, c, "winbar_hover_fg", th.fg_winbar_hover);
  lua_set_int_field(L, c, "winbar_hover_bg", th.bg_winbar_hover);
  lua_set_int_field(L, c, "accent", th.fg_keyword);
  lua_set_int_field(L, c, "error", th.fg_status_error);
  lua_set_int_field(L, c, "warning", th.fg_status_warning);
  lua_set_int_field(L, c, "info", th.fg_status_info);
  // Telescope slots.
  lua_set_int_field(L, c, "t_fg", th.fg_telescope);
  lua_set_int_field(L, c, "t_bg", th.bg_telescope);
  lua_set_int_field(L, c, "t_sel_fg", th.fg_telescope_selected);
  lua_set_int_field(L, c, "t_sel_bg", th.bg_telescope_selected);
  lua_set_int_field(L, c, "t_prev_fg", th.fg_telescope_preview);
  lua_set_int_field(L, c, "t_prev_bg", th.bg_telescope_preview);
  lua_set_int_field(L, c, "t_query_fg", th.fg_telescope_query);
  lua_set_int_field(L, c, "t_query_bg", th.bg_telescope_query);
  lua_set_int_field(L, c, "line_nr", th.fg_line_num);
  // Syntax colors (token kind name -> theme color), matching the hover payload
  // so code previews highlight with the same colors as the editor.
  lua_set_int_field(L, c, "keyword", th.fg_keyword);
  lua_set_int_field(L, c, "string", th.fg_string);
  lua_set_int_field(L, c, "comment", th.fg_comment);
  lua_set_int_field(L, c, "number", th.fg_number);
  lua_set_int_field(L, c, "type", th.fg_type);
  lua_set_int_field(L, c, "function", th.fg_function);
  lua_set_int_field(L, c, "variable", th.fg_variable);
  lua_set_int_field(L, c, "constant", th.fg_constant);
  lua_set_int_field(L, c, "builtin", th.fg_builtin);
  lua_set_int_field(L, c, "operator", th.fg_operator);
  lua_set_int_field(L, c, "punctuation", th.fg_punctuation);
  lua_set_int_field(L, c, "tag", th.fg_tag);
  lua_set_int_field(L, c, "attribute", th.fg_attribute);
  lua_set_int_field(L, c, "namespace", th.fg_namespace);
  lua_set_int_field(L, c, "module", th.fg_module);
  lua_set_int_field(L, c, "parameter", th.fg_parameter);
  lua_set_int_field(L, c, "field", th.fg_field);
  lua_set_int_field(L, c, "keyword_control", th.fg_keyword_control);
  lua_set_int_field(L, c, "keyword_storage", th.fg_keyword_storage);
  lua_set_int_field(L, c, "keyword_preproc", th.fg_keyword_preproc);
  lua_set_int_field(L, c, "function_method", th.fg_function_method);
  lua_set_int_field(L, c, "function_constructor", th.fg_function_constructor);
  lua_set_int_field(L, c, "type_builtin", th.fg_type_builtin);
  lua_set_int_field(L, c, "constant_macro", th.fg_constant_macro);
  lua_set_int_field(L, c, "string_escape", th.fg_string_escape);
  lua_set_int_field(L, c, "punctuation_bracket", th.fg_punctuation_bracket);
  lua_set_int_field(L, c, "punctuation_delimiter", th.fg_punctuation_delimiter);
  lua_setfield(L, t, "colors");
}

bool LuaAPI::emit_command_palette(const PaletteView &view)
{
  return emit_lua_ui("command_palette",
                     [&](lua_State *L, int t)
                     {
                       lua_set_str_field(L, t, "query", view.query);
                       lua_set_int_field(L, t, "cursor", view.cursor);
                       lua_set_int_field(L, t, "selected", view.selected);
                       lua_set_int_field(L, t, "active_tab", view.active_tab);
                       lua_set_bool_field(L, t, "arg_mode", view.arg_mode);
                       lua_set_bool_field(L, t, "tab_cycling", view.tab_cycling);
                       lua_set_str_field(L, t, "arg_cmd", view.arg_cmd);
                       lua_set_int_field(L, t, "total_count", view.total_count);
                       lua_set_int_field(L, t, "x", view.x);
                       lua_set_int_field(L, t, "y", view.y);
                       lua_set_int_field(L, t, "w", view.w);
                       lua_set_int_field(L, t, "h", view.h);
                       lua_set_int_field(L, t, "screen_w", view.screen_w);
                       lua_set_int_field(L, t, "screen_h", view.screen_h);
                       lua_set_int_field(L, t, "prompt_y", view.prompt_y);
                       lua_set_int_field(L, t, "input_x", view.input_x);
                       lua_set_int_field(L, t, "tab_y", view.tab_y);
                       lua_set_int_field(L, t, "detail_y", view.detail_y);
                       lua_set_int_field(L, t, "footer_y", view.footer_y);
                       lua_set_int_field(L, t, "grid_x", view.grid_x);
                       lua_set_int_field(L, t, "grid_y", view.grid_y);
                       lua_set_int_field(L, t, "grid_cols", view.grid_cols);
                       lua_set_int_field(L, t, "grid_col_w", view.grid_col_w);
                       lua_set_int_field(L, t, "grid_rows", view.grid_rows);
                       lua_set_int_field(L, t, "grid_first_row", view.grid_first_row);
                       lua_set_int_field(L, t, "rows_per_col", view.rows_per_col);
                       lua_set_int_field(L, t, "help_x", view.help_x);
                       lua_set_int_field(L, t, "help_y", view.help_y);
                       lua_set_int_field(L, t, "help_w", view.help_w);
                       lua_set_int_field(L, t, "help_h", view.help_h);
                       lua_set_int_field(L, t, "help_for", view.help_for);
                       lua_set_int_field(L, t, "help_fg", view.help_fg);
                       lua_set_int_field(L, t, "help_bg", view.help_bg);
                       lua_set_int_field(L, t, "help_border_fg", view.help_border_fg);
                       lua_newtable(L);
                       for (size_t i = 0; i < view.tab_names.size(); i++)
                       {
                         lua_pushstring(L, view.tab_names[i].c_str());
                         lua_rawseti(L, -2, (lua_Integer)i + 1);
                       }
                       lua_setfield(L, t, "tab_names");
                       lua_newtable(L);
                       for (size_t i = 0; i < view.tab_counts.size(); i++)
                       {
                         lua_pushinteger(L, view.tab_counts[i]);
                         lua_rawseti(L, -2, (lua_Integer)i + 1);
                       }
                       lua_setfield(L, t, "tab_counts");
                       lua_newtable(L);
                       for (size_t i = 0; i < view.help_lines.size(); i++)
                       {
                         lua_pushstring(L, view.help_lines[i].c_str());
                         lua_rawseti(L, -2, (lua_Integer)i + 1);
                       }
                       lua_setfield(L, t, "help_lines");
                       lua_newtable(L);
                       const int arr = lua_gettop(L);
                       for (size_t i = 0; i < view.results.size(); i++)
                       {
                         const PaletteItemView &item = view.results[i];
                         lua_newtable(L);
                         const int it = lua_gettop(L);
                         lua_set_str_field(L, it, "label", item.label);
                         lua_set_str_field(L, it, "category", item.category);
                         lua_set_str_field(L, it, "detail", item.detail);
                         lua_set_str_field(L, it, "help", item.help);
                         lua_set_str_field(L, it, "aliases", item.aliases);
                         lua_set_str_field(L, it, "args", item.args);
                         lua_newtable(L);
                         const int m = lua_gettop(L);
                         for (size_t k = 0; k < item.match.size(); k++)
                         {
                           lua_pushinteger(L, item.match[k]);
                           lua_rawseti(L, m, (lua_Integer)k + 1);
                         }
                         lua_setfield(L, it, "match");
                         lua_rawseti(L, arr, (lua_Integer)i + 1);
                       }
                       lua_setfield(L, t, "results");
                       push_ui_colors(L, t);
                     });
}

bool LuaAPI::emit_quick_pick(const QuickPickView &view)
{
  return emit_lua_ui("quick_pick",
                     [&](lua_State *L, int t)
                     {
                       lua_set_str_field(L, t, "title", view.title);
                       lua_set_str_field(L, t, "query", view.query);
                       lua_set_int_field(L, t, "selected", view.selected);
                       lua_set_int_field(L, t, "scroll", view.scroll);
                       lua_set_int_field(L, t, "all_count", view.all_count);
                       lua_set_int_field(L, t, "x", view.x);
                       lua_set_int_field(L, t, "y", view.y);
                       lua_set_int_field(L, t, "w", view.w);
                       lua_set_int_field(L, t, "h", view.h);
                       lua_newtable(L);
                       const int arr = lua_gettop(L);
                       for (size_t i = 0; i < view.items.size(); i++)
                       {
                         const QuickPickItemView &item = view.items[i];
                         lua_newtable(L);
                         const int it = lua_gettop(L);
                         lua_set_str_field(L, it, "label", item.label);
                         lua_set_str_field(L, it, "detail", item.detail);
                         lua_set_str_field(L, it, "preview", item.preview);
                         lua_set_int_field(L, it, "severity", item.severity);
                         lua_set_int_field(L, it, "fg", item.fg);
                         lua_rawseti(L, arr, (lua_Integer)i + 1);
                       }
                       lua_setfield(L, t, "items");
                       push_ui_colors(L, t);
                     });
}

bool LuaAPI::emit_settings(const SettingsView &view)
{
  return emit_lua_ui("settings",
                     [&](lua_State *L, int t)
                     {
                       lua_set_int_field(L, t, "x", view.x);
                       lua_set_int_field(L, t, "y", view.y);
                       lua_set_int_field(L, t, "w", view.w);
                       lua_set_int_field(L, t, "h", view.h);
                       lua_set_int_field(L, t, "selected", view.selected);
                       lua_set_int_field(L, t, "scroll", view.scroll);
                       lua_set_int_field(L, t, "all_count", view.all_count);
                       lua_set_int_field(L, t, "match_count", view.match_count);
                       lua_set_str_field(L, t, "query", view.query);
                       lua_set_int_field(L, t, "search_x", view.search_x);
                       lua_set_int_field(L, t, "search_y", view.search_y);
                       lua_set_bool_field(L, t, "dropdown_open", view.dropdown_open);
                       lua_set_int_field(L, t, "dropdown_x", view.dropdown_x);
                       lua_set_int_field(L, t, "dropdown_y", view.dropdown_y);
                       lua_set_int_field(L, t, "dropdown_w", view.dropdown_w);
                       lua_set_int_field(L, t, "dropdown_h", view.dropdown_h);
                       lua_set_int_field(L, t, "dropdown_index", view.dropdown_index);
                       lua_set_int_field(L, t, "dropdown_scroll", view.dropdown_scroll);
                       lua_set_str_field(L, t, "dropdown_value", view.dropdown_value);
                       lua_newtable(L);
                       for (size_t i = 0; i < view.dropdown_options.size(); i++)
                       {
                         lua_pushstring(L, view.dropdown_options[i].c_str());
                         lua_rawseti(L, -2, (lua_Integer)i + 1);
                       }
                       lua_setfield(L, t, "dropdown_options");
                       lua_newtable(L);
                       const int arr = lua_gettop(L);
                       for (size_t i = 0; i < view.items.size(); i++)
                       {
                         const SettingsItemView &item = view.items[i];
                         lua_newtable(L);
                         const int it = lua_gettop(L);
                         lua_set_bool_field(L, it, "header", item.header);
                         lua_set_str_field(L, it, "label", item.label);
                         lua_set_str_field(L, it, "value", item.value);
                         lua_set_str_field(L, it, "type", item.type);
                         lua_set_bool_field(L, it, "selected", item.selected);
                         lua_set_bool_field(L, it, "editing", item.editing);
                         lua_set_str_field(L, it, "edit_input", item.edit_input);
                         lua_set_int_field(L, it, "option_index", item.option_index);
                         lua_set_int_field(L, it, "value_x", item.value_x);
                         lua_set_int_field(L, it, "value_w", item.value_w);
                         lua_set_int_field(L, it, "step_down_x", item.step_down_x);
                         lua_set_int_field(L, it, "step_up_x", item.step_up_x);
                         lua_set_int_field(L, it, "row_y", item.row_y);
                         lua_newtable(L);
                         for (size_t o = 0; o < item.options.size(); o++)
                         {
                           lua_pushstring(L, item.options[o].c_str());
                           lua_rawseti(L, -2, (lua_Integer)o + 1);
                         }
                         lua_setfield(L, it, "options");
                         lua_rawseti(L, arr, (lua_Integer)i + 1);
                       }
                       lua_setfield(L, t, "items");
                       push_ui_colors(L, t);
                     });
}

bool LuaAPI::emit_popup(const PopupView &view)
{
  return emit_lua_ui(view.hover ? "hover_popup" : "popup",
                     [&](lua_State *L, int t)
                     {
                       lua_set_str_field(L, t, "title", view.title);
                       lua_set_int_field(L, t, "content_lines", view.content_lines);
                       lua_set_int_field(L, t, "scroll", view.scroll);
                       lua_set_int_field(L, t, "x", view.x);
                       lua_set_int_field(L, t, "y", view.y);
                       lua_set_int_field(L, t, "w", view.w);
                       lua_set_int_field(L, t, "h", view.h);
                       lua_newtable(L);
                       const int arr = lua_gettop(L);
                       for (size_t i = 0; i < view.lines.size(); i++)
                       {
                         lua_pushlstring(L, view.lines[i].data(), view.lines[i].size());
                         lua_rawseti(L, arr, (lua_Integer)i + 1);
                       }
                       lua_setfield(L, t, "lines");
                       push_ui_colors(L, t);
                     });
}

bool LuaAPI::emit_which_key(const std::vector<std::string> &path,
                            const std::string &title,
                            const std::vector<PluginKeymapChild> &children,
                            int selected,
                            int count)
{
  return emit_lua_ui("which_key",
                     [&](lua_State *L, int t)
                     {
                       const int sw = (editor && editor->ui) ? editor->ui->get_render_width() : 80;
                       const int sh = (editor && editor->ui) ? editor->ui->get_height() : 24;
                       const int sth = editor ? editor->status_height : 1;
                       lua_set_str_field(L, t, "title", title);
                       lua_set_int_field(L, t, "selected", selected);
                       lua_set_int_field(L, t, "count", count);
                       lua_set_int_field(L, t, "screen_w", sw);
                       lua_set_int_field(L, t, "screen_h", sh);
                       lua_set_int_field(L, t, "status_h", sth);
                       lua_newtable(L);
                       const int parr = lua_gettop(L);
                       for (size_t i = 0; i < path.size(); i++)
                       {
                         lua_pushlstring(L, path[i].data(), path[i].size());
                         lua_rawseti(L, parr, (lua_Integer)i + 1);
                       }
                       lua_setfield(L, t, "path");
                       lua_newtable(L);
                       const int arr = lua_gettop(L);
                       for (size_t i = 0; i < children.size(); i++)
                       {
                         lua_newtable(L);
                         const int item = lua_gettop(L);
                         lua_set_str_field(L, item, "key", children[i].key);
                         lua_set_str_field(L, item, "detail", children[i].detail);
                         lua_pushboolean(L, children[i].group ? 1 : 0);
                         lua_setfield(L, item, "group");
                         lua_rawseti(L, arr, (lua_Integer)i + 1);
                       }
                       lua_setfield(L, t, "items");
                       push_ui_colors(L, t);
                     });
}

bool LuaAPI::emit_prompt(const std::string &name, const PromptView &view)
{
  return emit_lua_ui(name,
                     [&](lua_State *L, int t)
                     {
                       lua_set_str_field(L, t, "input", view.input);
                       lua_set_int_field(L, t, "x", view.x);
                       lua_set_int_field(L, t, "y", view.y);
                       lua_set_int_field(L, t, "w", view.w);
                       lua_set_int_field(L, t, "h", view.h);
                       push_ui_colors(L, t);
                     });
}

bool LuaAPI::emit_tree_sitter_status(const TsStatusView &view)
{
  return emit_lua_ui("tree_sitter_status",
                     [&](lua_State *L, int t)
                     {
                       lua_set_int_field(L, t, "scroll", view.scroll);
                       lua_set_int_field(L, t, "hover", view.hover);
                       lua_set_int_field(L, t, "x", view.x);
                       lua_set_int_field(L, t, "y", view.y);
                       lua_set_int_field(L, t, "w", view.w);
                       lua_set_int_field(L, t, "h", view.h);
                       lua_newtable(L);
                       const int arr = lua_gettop(L);
                       for (size_t i = 0; i < view.rows.size(); i++)
                       {
                         const TsStatusRowView &row = view.rows[i];
                         lua_newtable(L);
                         const int it = lua_gettop(L);
                         lua_set_bool_field(L, it, "section", row.section);
                         lua_set_str_field(L, it, "label", row.label);
                         lua_set_str_field(L, it, "detail", row.detail);
                         lua_set_int_field(L, it, "color", row.color);
                         lua_rawseti(L, arr, (lua_Integer)i + 1);
                       }
                       lua_setfield(L, t, "rows");
                       push_ui_colors(L, t);
                     });
}

bool LuaAPI::emit_lsp_status(const TsStatusView &view)
{
  return emit_lua_ui("lsp_status",
                     [&](lua_State *L, int t)
                     {
                       lua_set_int_field(L, t, "scroll", view.scroll);
                       lua_set_int_field(L, t, "hover", view.hover);
                       lua_set_int_field(L, t, "x", view.x);
                       lua_set_int_field(L, t, "y", view.y);
                       lua_set_int_field(L, t, "w", view.w);
                       lua_set_int_field(L, t, "h", view.h);
                       lua_newtable(L);
                       const int arr = lua_gettop(L);
                       for (size_t i = 0; i < view.rows.size(); i++)
                       {
                         const TsStatusRowView &row = view.rows[i];
                         lua_newtable(L);
                         const int it = lua_gettop(L);
                         lua_set_bool_field(L, it, "section", row.section);
                         lua_set_str_field(L, it, "label", row.label);
                         lua_set_str_field(L, it, "detail", row.detail);
                         lua_set_int_field(L, it, "color", row.color);
                         lua_rawseti(L, arr, (lua_Integer)i + 1);
                       }
                       lua_setfield(L, t, "rows");
                       push_ui_colors(L, t);
                     });
}

bool LuaAPI::emit_telescope(const TelescopeView &view)
{
  return emit_lua_ui("telescope",
                     [&](lua_State *L, int t)
                     {
                       lua_set_int_field(L, t, "x", view.x);
                       lua_set_int_field(L, t, "y", view.y);
                       lua_set_int_field(L, t, "w", view.w);
                       lua_set_int_field(L, t, "h", view.h);
                       lua_set_int_field(L, t, "inner_x", view.inner_x);
                       lua_set_int_field(L, t, "inner_y", view.inner_y);
                       lua_set_int_field(L, t, "inner_w", view.inner_w);
                       lua_set_int_field(L, t, "inner_h", view.inner_h);
                       lua_set_int_field(L, t, "query_x", view.query_x);
                       lua_set_int_field(L, t, "query_y", view.query_y);
                       lua_set_int_field(L, t, "query_w", view.query_w);
                       lua_set_int_field(L, t, "body_y", view.body_y);
                       lua_set_int_field(L, t, "body_h", view.body_h);
                       lua_set_int_field(L, t, "list_x", view.list_x);
                       lua_set_int_field(L, t, "list_y", view.list_y);
                       lua_set_int_field(L, t, "list_w", view.list_w);
                       lua_set_int_field(L, t, "list_h", view.list_h);
                       lua_set_int_field(L, t, "preview_x", view.preview_x);
                       lua_set_int_field(L, t, "preview_y", view.preview_y);
                       lua_set_int_field(L, t, "preview_w", view.preview_w);
                       lua_set_int_field(L, t, "preview_h", view.preview_h);
                       lua_set_int_field(L, t, "preview_inner_x", view.preview_inner_x);
                       lua_set_int_field(L, t, "preview_inner_y", view.preview_inner_y);
                       lua_set_int_field(L, t, "preview_inner_w", view.preview_inner_w);
                       lua_set_int_field(L, t, "preview_inner_h", view.preview_inner_h);
                       lua_set_int_field(L, t, "preview_text_y", view.preview_text_y);
                       lua_set_int_field(L, t, "preview_status_y", view.preview_status_y);
                       lua_set_int_field(L, t, "region_w", view.region_w);
                       lua_set_int_field(L, t, "footer_y", view.footer_y);
                       lua_set_bool_field(L, t, "show_preview", view.show_preview);
                       lua_set_str_field(L, t, "query", view.query);
                       lua_set_str_field(L, t, "root", view.root);
                       lua_set_str_field(L, t, "folder", view.folder);
                       lua_set_str_field(L, t, "title", view.title);
                       lua_set_int_field(L, t, "selected", view.selected);
                       lua_set_int_field(L, t, "list_scroll", view.list_scroll);
                       lua_set_int_field(L, t, "result_count", view.result_count);
                       lua_set_bool_field(L, t, "scan_pending", view.scan_pending);
                       lua_set_str_field(L, t, "scan_error", view.scan_error);
                       lua_set_str_field(L, t, "focus", view.focus);
                       lua_newtable(L);
                       const int arr = lua_gettop(L);
                       for (size_t i = 0; i < view.results.size(); i++)
                       {
                         const TelescopeResultView &r = view.results[i];
                         lua_newtable(L);
                         const int it = lua_gettop(L);
                         lua_set_str_field(L, it, "name", r.name);
                         lua_set_str_field(L, it, "path", r.path);
                         lua_set_bool_field(L, it, "is_directory", r.is_directory);
                         lua_set_bool_field(L, it, "opened", r.opened);
                         lua_set_str_field(L, it, "icon", r.icon);
                         lua_set_int_field(L, it, "icon_fg", r.icon_fg);
                         lua_newtable(L);
                         const int m = lua_gettop(L);
                         for (size_t k = 0; k < r.match.size(); k++)
                         {
                           lua_pushinteger(L, r.match[k]);
                           lua_rawseti(L, m, (lua_Integer)k + 1);
                         }
                         lua_setfield(L, it, "match");
                         lua_rawseti(L, arr, (lua_Integer)i + 1);
                       }
                       lua_setfield(L, t, "results");
                       lua_newtable(L); // preview
                       const int pv = lua_gettop(L);
                       lua_set_str_field(L, pv, "title", view.preview.title);
                       lua_set_str_field(L, pv, "detail", view.preview.detail);
                       lua_set_int_field(L, pv, "start_line", view.preview.start_line);
                       lua_set_str_field(L, pv, "extension", view.preview.extension);
                       lua_set_bool_field(L, pv, "is_directory", view.preview.is_directory);
                       lua_set_bool_field(L, pv, "skipped", view.preview.skipped);
                       lua_set_bool_field(L, pv, "is_binary", view.preview.is_binary);
                       lua_set_bool_field(L, pv, "truncated", view.preview.truncated);
                       lua_pushinteger(L, (lua_Integer)view.preview.size_bytes);
                       lua_setfield(L, pv, "size_bytes");
                       lua_newtable(L);
                       const int pl = lua_gettop(L);
                       for (size_t i = 0; i < view.preview.lines.size(); i++)
                       {
                         lua_pushlstring(
                             L, view.preview.lines[i].data(), view.preview.lines[i].size());
                         lua_rawseti(L, pl, (lua_Integer)i + 1);
                       }
                       lua_setfield(L, pv, "lines");
                       lua_setfield(L, t, "preview");
                       push_ui_colors(L, t);
                     });
}

bool LuaAPI::emit_lsp_completion(const CompletionView &view)
{
  return emit_lua_ui("lsp_completion",
                     [&](lua_State *L, int t)
                     {
                       lua_set_int_field(L, t, "x", view.x);
                       lua_set_int_field(L, t, "y", view.y);
                       lua_set_int_field(L, t, "w", view.w);
                       lua_set_int_field(L, t, "h", view.h);
                       lua_set_int_field(L, t, "max_items", view.max_items);
                       lua_set_int_field(L, t, "start", view.start);
                       lua_set_int_field(L, t, "selected", view.selected);
                       lua_set_int_field(L, t, "total", view.total);
                       lua_set_int_field(L, t, "all_total", view.all_total);
                       lua_set_bool_field(L, t, "filtered", view.filtered);
                       lua_set_str_field(L, t, "prefix", view.prefix);
                       lua_set_str_field(L, t, "server", view.server);
                       lua_set_str_field(L, t, "docs_signature", view.docs_signature);
                       lua_newtable(L);
                       const int docs = lua_gettop(L);
                       for (size_t i = 0; i < view.docs_lines.size(); i++)
                       {
                         lua_pushlstring(L,
                                         view.docs_lines[i].data(),
                                         view.docs_lines[i].size());
                         lua_rawseti(L, docs, (lua_Integer)i + 1);
                       }
                       lua_setfield(L, t, "docs");
                       lua_newtable(L);
                       const int arr = lua_gettop(L);
                       for (size_t i = 0; i < view.items.size(); i++)
                       {
                         const CompletionItemView &it = view.items[i];
                         lua_newtable(L);
                         const int ii = lua_gettop(L);
                         lua_set_str_field(L, ii, "label", it.label);
                         lua_set_int_field(L, ii, "kind", it.kind);
                         lua_set_str_field(L, ii, "kind_name", it.kind_name);
                         lua_set_str_field(L, ii, "kind_icon", it.kind_icon);
                         lua_set_bool_field(L, ii, "deprecated", it.deprecated);
                         lua_set_str_field(L, ii, "detail", it.detail);
                         lua_set_str_field(L, ii, "documentation", it.documentation);
                         lua_set_str_field(L, ii, "label_detail", it.label_detail);
                         lua_set_str_field(L, ii, "label_description", it.label_description);
                         lua_newtable(L);
                         const int mi = lua_gettop(L);
                         for (size_t k = 0; k < it.match.size(); k++)
                         {
                           lua_pushinteger(L, it.match[k]);
                           lua_rawseti(L, mi, (lua_Integer)k + 1);
                         }
                         lua_setfield(L, ii, "match");
                         lua_rawseti(L, arr, (lua_Integer)i + 1);
                       }
                       lua_setfield(L, t, "items");
                       push_ui_colors(L, t);
                     });
}

bool LuaAPI::emit_lsp_signature(const SignatureView &view)
{
  return emit_lua_ui("lsp_signature",
                     [&](lua_State *L, int t)
                     {
                       lua_set_int_field(L, t, "x", view.x);
                       lua_set_int_field(L, t, "y", view.y);
                       lua_set_int_field(L, t, "w", view.w);
                       lua_set_int_field(L, t, "h", view.h);
                       lua_set_int_field(L, t, "active_signature", view.active_signature);
                       lua_set_int_field(L, t, "signature_total", view.signature_total);
                       lua_set_int_field(L, t, "label_hl_start", view.label_hl_start);
                       lua_set_int_field(L, t, "label_hl_len", view.label_hl_len);
                       lua_newtable(L);
                       const int arr = lua_gettop(L);
                       for (size_t i = 0; i < view.lines.size(); i++)
                       {
                         const SignatureLineView &ln = view.lines[i];
                         lua_newtable(L);
                         const int li = lua_gettop(L);
                         lua_set_str_field(L, li, "text", ln.text);
                         lua_set_int_field(L, li, "role", ln.role);
                         lua_rawseti(L, arr, (lua_Integer)i + 1);
                       }
                       lua_setfield(L, t, "lines");
                       push_ui_colors(L, t);
                     });
}

bool LuaAPI::emit_context_menu(const ContextMenuView &view)
{
  return emit_lua_ui("context_menu",
                     [&](lua_State *L, int t)
                     {
                       lua_set_int_field(L, t, "x", view.x);
                       lua_set_int_field(L, t, "y", view.y);
                       lua_set_int_field(L, t, "w", view.w);
                       lua_set_int_field(L, t, "h", view.h);
                       lua_set_int_field(L, t, "selected", view.selected);
                       lua_newtable(L);
                       const int arr = lua_gettop(L);
                       for (size_t i = 0; i < view.items.size(); i++)
                       {
                         const ContextMenuItemView &it = view.items[i];
                         lua_newtable(L);
                         const int ii = lua_gettop(L);
                         lua_set_str_field(L, ii, "label", it.label);
                         lua_set_bool_field(L, ii, "enabled", it.enabled);
                         lua_rawseti(L, arr, (lua_Integer)i + 1);
                       }
                       lua_setfield(L, t, "items");
                       push_ui_colors(L, t);
                     });
}

bool LuaAPI::emit_menu_dropdown(const MenuDropdownView &view)
{
  return emit_lua_ui("menu_dropdown",
                     [&](lua_State *L, int t)
                     {
                       lua_set_str_field(L, t, "menu_label", view.menu_label);
                       lua_set_int_field(L, t, "x", view.x);
                       lua_set_int_field(L, t, "y", view.y);
                       lua_set_int_field(L, t, "w", view.w);
                       lua_set_int_field(L, t, "h", view.h);
                       lua_set_int_field(L, t, "selected", view.selected);
                       lua_newtable(L);
                       const int arr = lua_gettop(L);
                       for (size_t i = 0; i < view.items.size(); i++)
                       {
                         const MenuItemView &it = view.items[i];
                         lua_newtable(L);
                         const int ii = lua_gettop(L);
                         lua_set_str_field(L, ii, "label", it.label);
                         lua_set_bool_field(L, ii, "enabled", it.enabled);
                         lua_rawseti(L, arr, (lua_Integer)i + 1);
                       }
                       lua_setfield(L, t, "items");
                       push_ui_colors(L, t);
                     });
}

bool LuaAPI::emit_winbar(const WinbarView &view)
{
  return emit_lua_ui("winbar",
                     [&](lua_State *L, int t)
                     {
                       lua_newtable(L);
                       const int rows = lua_gettop(L);
                       for (size_t r = 0; r < view.rows.size(); r++)
                       {
                         const WinbarRowView &row = view.rows[r];
                         lua_newtable(L);
                         const int rt = lua_gettop(L);
                         lua_set_int_field(L, rt, "x", row.x);
                         lua_set_int_field(L, rt, "y", row.y);
                         lua_set_int_field(L, rt, "w", row.w);
                         lua_set_int_field(L, rt, "pane", row.pane);
                         lua_set_str_field(L, rt, "filepath", row.filepath);
                         lua_set_bool_field(L, rt, "truncated", row.truncated);
                         lua_newtable(L);
                         const int arr = lua_gettop(L);
                         for (size_t i = 0; i < row.crumbs.size(); i++)
                         {
                           const WinbarCrumbView &crumb = row.crumbs[i];
                           lua_newtable(L);
                           const int ci = lua_gettop(L);
                           lua_set_str_field(L, ci, "label", crumb.label);
                           lua_set_str_field(L, ci, "kind", crumb.kind);
                           lua_set_str_field(L, ci, "symbol_kind", crumb.symbol_kind);
                           lua_set_str_field(L, ci, "icon", crumb.icon);
                           lua_set_int_field(L, ci, "icon_fg", crumb.icon_fg);
                           lua_set_int_field(L, ci, "x", crumb.x);
                           lua_set_int_field(L, ci, "icon_x", crumb.icon_x);
                           lua_set_int_field(L, ci, "label_x", crumb.label_x);
                           lua_set_int_field(L, ci, "end_x", crumb.end_x);
                           lua_set_bool_field(L, ci, "current", crumb.current);
                           lua_set_bool_field(L, ci, "hovered", crumb.hovered);
                           lua_set_bool_field(L, ci, "active", crumb.active);
                           lua_set_bool_field(L, ci, "ellipsis", crumb.ellipsis);
                           lua_rawseti(L, arr, (lua_Integer)i + 1);
                         }
                         lua_setfield(L, rt, "crumbs");
                         lua_rawseti(L, rows, (lua_Integer)r + 1);
                       }
                       lua_setfield(L, t, "rows");
                       push_ui_colors(L, t);
                     });
}

bool LuaAPI::emit_winbar_menu(const WinbarMenuView &view)
{
  return emit_lua_ui("winbar_menu",
                     [&](lua_State *L, int t)
                     {
                       lua_newtable(L);
                       const int levels = lua_gettop(L);
                       for (size_t li = 0; li < view.levels.size(); li++)
                       {
                         const WinbarMenuLevelView &level = view.levels[li];
                         lua_newtable(L);
                         const int lt = lua_gettop(L);
                         lua_set_int_field(L, lt, "x", level.x);
                         lua_set_int_field(L, lt, "y", level.y);
                         lua_set_int_field(L, lt, "w", level.w);
                         lua_set_int_field(L, lt, "h", level.h);
                         lua_set_str_field(L, lt, "title", level.title);
                         lua_set_int_field(L, lt, "selected", level.selected);
                         lua_set_int_field(L, lt, "scroll", level.scroll);
                         lua_set_int_field(L, lt, "total", level.total);
                         lua_newtable(L);
                         const int arr = lua_gettop(L);
                         for (size_t i = 0; i < level.entries.size(); i++)
                         {
                           const WinbarMenuEntryView &entry = level.entries[i];
                           lua_newtable(L);
                           const int ei = lua_gettop(L);
                           lua_set_str_field(L, ei, "label", entry.label);
                           lua_set_str_field(L, ei, "icon", entry.icon);
                           lua_set_str_field(L, ei, "kind", entry.kind);
                           lua_set_int_field(L, ei, "index", entry.index);
                           lua_set_bool_field(L, ei, "is_dir", entry.is_dir);
                           lua_set_bool_field(L, ei, "current", entry.current);
                           lua_rawseti(L, arr, (lua_Integer)i + 1);
                         }
                         lua_setfield(L, lt, "entries");
                         lua_rawseti(L, levels, (lua_Integer)li + 1);
                       }
                       lua_setfield(L, t, "levels");
                       push_ui_colors(L, t);
                     });
}

bool LuaAPI::emit_home(const HomeView &view)
{
  return emit_lua_ui("home_screen",
                     [&](lua_State *L, int t)
                     {
                       lua_set_int_field(L, t, "panel_x", view.panel_x);
                       lua_set_int_field(L, t, "panel_y", view.panel_y);
                       lua_set_int_field(L, t, "panel_w", view.panel_w);
                       lua_set_int_field(L, t, "panel_h", view.panel_h);
                       lua_set_str_field(L, t, "wordmark", view.wordmark);
                       lua_newtable(L); // wordmark_art: one row of letters each
                       const int art = lua_gettop(L);
                       for (size_t r = 0; r < view.wordmark_art.size(); r++)
                       {
                         lua_newtable(L);
                         const int art_row = lua_gettop(L);
                         for (size_t i = 0; i < view.wordmark_art[r].size(); i++)
                         {
                           lua_pushstring(L, view.wordmark_art[r][i].c_str());
                           lua_rawseti(L, art_row, (lua_Integer)i + 1);
                         }
                         lua_rawseti(L, art, (lua_Integer)r + 1);
                       }
                       lua_setfield(L, t, "wordmark_art");
                       lua_set_str_field(L, t, "tagline", view.tagline);
                       lua_set_str_field(L, t, "context", view.context);
                       lua_set_str_field(L, t, "context_icon", view.context_icon);
                       lua_set_str_field(L, t, "filter", view.filter);
                       lua_set_str_field(L, t, "hint", view.hint);
                       lua_newtable(L);
                       const int arr = lua_gettop(L);
                       for (size_t i = 0; i < view.rows.size(); i++)
                       {
                         const HomeEntryView &r = view.rows[i];
                         lua_newtable(L);
                         const int ri = lua_gettop(L);
                         lua_set_str_field(L, ri, "icon", r.icon);
                         lua_set_str_field(L, ri, "label", r.label);
                         lua_set_str_field(L, ri, "secondary", r.secondary);
                         lua_set_str_field(L, ri, "key", r.key);
                         lua_set_int_field(L, ri, "x", r.x);
                         lua_set_int_field(L, ri, "y", r.y);
                         lua_set_int_field(L, ri, "w", r.w);
                         lua_set_int_field(L, ri, "icon_fg", r.icon_fg);
                         lua_set_int_field(L, ri, "fg", r.fg);
                         lua_set_bool_field(L, ri, "section", r.section);
                         lua_set_bool_field(L, ri, "selected", r.selected);
                         lua_rawseti(L, arr, (lua_Integer)i + 1);
                       }
                       lua_setfield(L, t, "rows");
                       push_ui_colors(L, t);
                     });
}

bool LuaAPI::emit_search(const SearchView &view)
{
  return emit_lua_ui("search_panel",
                     [&](lua_State *L, int t)
                     {
                       lua_set_int_field(L, t, "x", view.x);
                       lua_set_int_field(L, t, "y", view.y);
                       lua_set_int_field(L, t, "w", view.w);
                       lua_set_int_field(L, t, "h", view.h);
                       lua_set_str_field(L, t, "query", view.query);
                       lua_set_str_field(L, t, "replace_text", view.replace_text);
                       lua_set_str_field(L, t, "count", view.count);
                       lua_set_bool_field(L, t, "replace_visible", view.replace_visible);
                       lua_set_bool_field(L, t, "focus_replace", view.focus_replace);
                       lua_set_bool_field(L, t, "case_sensitive", view.case_sensitive);
                       lua_set_bool_field(L, t, "whole_word", view.whole_word);
                       lua_set_bool_field(L, t, "regex", view.regex);
                       lua_set_bool_field(L, t, "scoped_to_selection", view.scoped_to_selection);
                       push_ui_colors(L, t);
                     });
}

bool LuaAPI::emit_status(const StatusView &view)
{
  return emit_lua_ui("status_line",
                     [&](lua_State *L, int t)
                     {
                       lua_set_int_field(L, t, "x", view.x);
                       lua_set_int_field(L, t, "y", view.y);
                       lua_set_int_field(L, t, "w", view.w);
                       lua_set_int_field(L, t, "h", view.h);
                       lua_set_str_field(L, t, "message", view.message);
                       lua_set_str_field(L, t, "context", view.context);
                       lua_set_bool_field(L, t, "has_selection", view.has_selection);
                       lua_set_int_field(L, t, "sel_lines", view.sel_lines);
                       lua_set_int_field(L, t, "sel_cols", view.sel_cols);
                       lua_newtable(L);
                       const int arr = lua_gettop(L);
                       for (size_t i = 0; i < view.segments.size(); i++)
                       {
                         const StatusSegmentView &s = view.segments[i];
                         lua_newtable(L);
                         const int si = lua_gettop(L);
                         lua_set_str_field(L, si, "text", s.text);
                         lua_set_int_field(L, si, "fg", s.fg);
                         lua_set_int_field(L, si, "bg", s.bg);
                         lua_set_bool_field(L, si, "bold", s.bold);
                         lua_set_bool_field(L, si, "optional", s.optional);
                         lua_set_int_field(L, si, "priority", s.priority);
                         lua_set_str_field(L, si, "side", s.side);
                         lua_set_str_field(L, si, "symbol", s.symbol);
                         lua_set_int_field(L, si, "symbol_fg", s.symbol_fg);
                         lua_rawseti(L, arr, (lua_Integer)i + 1);
                       }
                       lua_setfield(L, t, "segments");
                       push_ui_colors(L, t);
                     });
}

bool LuaAPI::emit_sidebar(const SidebarPanelView &view)
{
  return emit_lua_ui("sidebar",
                     [&](lua_State *L, int t)
                     {
                       lua_set_int_field(L, t, "x", view.x);
                       lua_set_int_field(L, t, "y", view.y);
                       lua_set_int_field(L, t, "w", view.w);
                       lua_set_int_field(L, t, "h", view.h);
                       lua_set_int_field(L, t, "content_x", view.content_x);
                       lua_set_int_field(L, t, "content_w", view.content_w);
                       lua_set_int_field(L, t, "rail_w", view.rail_w);
                       lua_set_int_field(L, t, "border_fg", view.border_fg);
                       lua_set_int_field(L, t, "bg", view.bg);
                       lua_set_bool_field(L, t, "git_view", view.git_view);
                       lua_set_bool_field(L, t, "git_panel_active", view.git_panel_active);
                       lua_set_bool_field(L, t, "resizing", view.resizing);
                       lua_set_int_field(L, t, "rail_explorer_row", view.rail_explorer_row);
                       lua_set_int_field(L, t, "rail_git_row", view.rail_git_row);
                       lua_set_str_field(L, t, "header", view.header);
                       lua_set_int_field(L, t, "header_x", view.header_x);
                       lua_set_int_field(L, t, "header_y", view.header_y);
                       lua_set_int_field(L, t, "header_fg", view.header_fg);
                       lua_set_int_field(L, t, "header_bg", view.header_bg);
                       lua_set_str_field(L, t, "footer", view.footer);
                       lua_set_int_field(L, t, "footer_x", view.footer_x);
                       lua_set_int_field(L, t, "footer_y", view.footer_y);
                       lua_set_int_field(L, t, "footer_fg", view.footer_fg);
                       lua_newtable(L);
                       const int arr = lua_gettop(L);
                       for (size_t i = 0; i < view.rows.size(); i++)
                       {
                         const SidebarPanelRowView &r = view.rows[i];
                         lua_newtable(L);
                         const int ri = lua_gettop(L);
                         lua_set_int_field(L, ri, "x", r.x);
                         lua_set_int_field(L, ri, "y", r.y);
                         lua_set_int_field(L, ri, "w", r.w);
                         lua_set_str_field(L, ri, "text", r.text);
                         lua_set_int_field(L, ri, "text_x", r.text_x);
                         lua_set_str_field(L, ri, "symbol", r.symbol);
                         lua_set_int_field(L, ri, "symbol_x", r.symbol_x);
                         lua_set_int_field(L, ri, "symbol_fg", r.symbol_fg);
                         lua_set_bool_field(L, ri, "symbol_bold", r.symbol_bold);
                         lua_set_str_field(L, ri, "icon", r.icon);
                         lua_set_int_field(L, ri, "icon_x", r.icon_x);
                         lua_set_int_field(L, ri, "icon_fg", r.icon_fg);
                         lua_set_str_field(L, ri, "guide", r.guide);
                         lua_set_int_field(L, ri, "guide_x", r.guide_x);
                         lua_set_int_field(L, ri, "guide_fg", r.guide_fg);
                         lua_set_int_field(L, ri, "fg", r.fg);
                         lua_set_int_field(L, ri, "bg", r.bg);
                         lua_set_int_field(L, ri, "text_bg", r.text_bg);
                         lua_set_bool_field(L, ri, "bold", r.bold);
                         lua_set_bool_field(L, ri, "section", r.section);
                         lua_set_bool_field(L, ri, "section_open", r.section_open);
                         lua_set_str_field(L, ri, "detail", r.detail);
                         lua_set_int_field(L, ri, "detail_x", r.detail_x);
                         lua_set_int_field(L, ri, "detail_fg", r.detail_fg);
                         lua_set_int_field(L, ri, "badge_x", r.badge_x);
                         lua_set_str_field(L, ri, "badge", r.badge);
                         lua_set_int_field(L, ri, "badge_fg", r.badge_fg);
                         lua_set_int_field(L, ri, "badge2_x", r.badge2_x);
                         lua_set_str_field(L, ri, "badge2", r.badge2);
                         lua_set_int_field(L, ri, "badge2_fg", r.badge2_fg);
                         lua_rawseti(L, arr, (lua_Integer)i + 1);
                       }
                       lua_setfield(L, t, "rows");
                       push_ui_colors(L, t);
                     });
}

bool LuaAPI::emit_side_panel(const SidePanelView &view)
{
  return emit_lua_ui("side_panel",
                     [&](lua_State *L, int t)
                     {
                       lua_set_int_field(L, t, "x", view.x);
                       lua_set_int_field(L, t, "y", view.y);
                       lua_set_int_field(L, t, "w", view.w);
                       lua_set_int_field(L, t, "h", view.h);
                       lua_set_str_field(L, t, "title", view.title);
                       lua_set_str_field(L, t, "mode", view.mode);
                       lua_set_str_field(L, t, "header", view.header);
                       lua_set_int_field(L, t, "header_fg", view.header_fg);
                       lua_set_str_field(L, t, "header_icon", view.header_icon);
                       lua_set_int_field(L, t, "header_icon_fg", view.header_icon_fg);
                       lua_set_str_field(L, t, "header_detail", view.header_detail);
                       lua_set_int_field(L, t, "header_detail_fg", view.header_detail_fg);
                       lua_set_str_field(L, t, "note", view.note);
                       lua_set_int_field(L, t, "note_fg", view.note_fg);
                       lua_set_str_field(L, t, "error", view.error);
                       lua_set_str_field(L, t, "footer", view.footer);
                       lua_newtable(L);
                       const int panel_tabs = lua_gettop(L);
                       for (size_t i = 0; i < view.panel_tabs.size(); i++)
                       {
                         lua_newtable(L);
                         const int ti = lua_gettop(L);
                         lua_set_str_field(L, ti, "label", view.panel_tabs[i].label);
                         lua_set_bool_field(L, ti, "active", view.panel_tabs[i].active);
                         lua_rawseti(L, panel_tabs, (lua_Integer)i + 1);
                       }
                       lua_setfield(L, t, "panel_tabs");
                       lua_newtable(L);
                       const int tabs = lua_gettop(L);
                       for (size_t i = 0; i < view.tabs.size(); i++)
                       {
                         lua_newtable(L);
                         const int ti = lua_gettop(L);
                         lua_set_str_field(L, ti, "label", view.tabs[i].label);
                         lua_set_bool_field(L, ti, "active", view.tabs[i].active);
                         lua_rawseti(L, tabs, (lua_Integer)i + 1);
                       }
                       lua_setfield(L, t, "tabs");
                       lua_newtable(L);
                       const int arr = lua_gettop(L);
                       for (size_t i = 0; i < view.rows.size(); i++)
                       {
                         const SidePanelRowView &r = view.rows[i];
                         lua_newtable(L);
                         const int ri = lua_gettop(L);
                         lua_set_str_field(L, ri, "text", r.text);
                         lua_set_str_field(L, ri, "detail", r.detail);
                         lua_set_int_field(L, ri, "fg", r.fg);
                         lua_set_int_field(L, ri, "bg", r.bg);
                         lua_set_bool_field(L, ri, "bold", r.bold);
                         lua_set_bool_field(L, ri, "selected", r.selected);
                         lua_set_bool_field(L, ri, "hovered", r.hovered);
                         lua_set_str_field(L, ri, "kind", r.kind);
                         lua_set_str_field(L, ri, "icon", r.icon);
                         lua_set_int_field(L, ri, "icon_fg", r.icon_fg);
                         lua_set_int_field(L, ri, "lead_fg", r.lead_fg);
                         lua_set_int_field(L, ri, "lead_len", r.lead_len);
                         lua_rawseti(L, arr, (lua_Integer)i + 1);
                       }
                       lua_setfield(L, t, "rows");
                       push_ui_colors(L, t);
                     });
}

void LuaAPI::ui_set_cursor(int x, int y)
{
  if (editor && editor->ui)
  {
    editor->ui->set_cursor(x, y);
  }
}

void LuaAPI::ui_hide_cursor()
{
  if (editor && editor->ui)
  {
    editor->ui->hide_cursor();
  }
}
