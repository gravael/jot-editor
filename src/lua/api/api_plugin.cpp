// LuaAPI plugin surface: commands, keymaps, autocmds, plugin panels and
// pickers - everything user scripts register and the editor dispatches.
#include "core/editor.h"
#include "core/host_api.h"
#include "core/pattern.h"
#include "lua/api/api.h"
#include "lua/api/api_internal.h"

extern "C"
{
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>
}

using namespace jot_lua;

namespace fs = std::filesystem;

#include <algorithm>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

void LuaAPI::register_command(const std::string &n,
                              const std::string &c,
                              const std::string &d,
                              int buffer)
{
  if (n.empty() || c.empty())
    return;
  if (buffer == -2)
    buffer = editor ? editor->current_buffer : -1;
  const std::string lname = lower(n);
  for (auto &x : plugin_commands)
    if (x.name == lname && x.buffer == buffer)
    {
      if (!x.callback.empty() && x.callback != c)
        drop_callback(x.callback);
      x.callback = c;
      x.detail = d;
      return;
    }
  plugin_commands.push_back({lname, c, d, buffer});
}
void LuaAPI::remove_command(const std::string &n, int buffer)
{
  if (n.empty())
    return;
  if (buffer == -2)
    buffer = editor ? editor->current_buffer : -1;
  const std::string lname = lower(n);
  for (auto it = plugin_commands.begin(); it != plugin_commands.end();)
  {
    if (it->name == lname && it->buffer == buffer)
    {
      if (!it->callback.empty())
        drop_callback(it->callback);
      it = plugin_commands.erase(it);
      continue;
    }
    ++it;
  }
}
void LuaAPI::push_command_list(lua_State *L)
{
  const int cur_buf = editor ? editor->current_buffer : -1;
  lua_newtable(L);
  int idx = 0;
  for (const auto &x : plugin_commands)
  {
    if (x.buffer >= 0 && x.buffer != cur_buf)
      continue;
    lua_newtable(L);
    lua_pushstring(L, x.name.c_str());
    lua_setfield(L, -2, "name");
    lua_pushstring(L, x.detail.c_str());
    lua_setfield(L, -2, "desc");
    if (x.buffer >= 0)
      lua_pushinteger(L, x.buffer + 1);
    else
      lua_pushnil(L);
    lua_setfield(L, -2, "buffer");
    lua_rawseti(L, -2, ++idx);
  }
}
bool LuaAPI::run_plugin_command(const std::string &n, const std::string &a)
{
  const int cur_buf = editor ? editor->current_buffer : -1;
  const PluginCommand *buf_match = nullptr;
  const PluginCommand *global_match = nullptr;
  for (const auto &x : plugin_commands)
  {
    if (x.name != n)
      continue;
    if (x.buffer >= 0)
    {
      if (x.buffer == cur_buf && !buf_match)
        buf_match = &x;
    }
    else if (!global_match)
    {
      global_match = &x;
    }
  }
  const PluginCommand *chosen = buf_match ? buf_match : global_match;
  if (!chosen)
    return false;
  call_callback_string(chosen->callback, a);
  return true;
}
void LuaAPI::set_update_handler_ref(int ref)
{
  auto it = lua_callbacks.find("update.cmd");
  if (it != lua_callbacks.end())
  {
    if (lua_state)
    {
      luaL_unref(static_cast<lua_State *>(lua_state), LUA_REGISTRYINDEX, it->second);
    }
    lua_callbacks.erase(it);
  }
  lua_callbacks["update.cmd"] = ref;
}
bool LuaAPI::run_update_command(const std::string &arg)
{
  return call_callback_string("update.cmd", arg);
}
bool LuaAPI::restart_editor(bool force)
{
  return editor && editor->restart_editor(force);
}
namespace
{
  std::string normalize_keymap_mode(const std::string &raw)
  {
    std::string m = lower(raw);
    if (m.empty() || m == "global" || m == "all" || m == "*")
      return "global";
    if (m == "editor")
      return "editor";
    if (m == "normal")
      return "n";
    if (m == "insert")
      return "i";
    if (m == "visual" || m == "visual_line" || m == "x")
      return "v";
    if (m == "operator" || m == "operator_pending")
      return "o";
    return m;
  }

  bool keymap_mode_is_wildcard(const std::string &binding_mode)
  {
    return binding_mode.empty() || binding_mode == "global" || binding_mode == "editor";
  }

  bool keymap_mode_matches(const std::string &binding_mode_raw, const std::string &active_mode_raw)
  {
    const std::string active = normalize_keymap_mode(active_mode_raw);
    const std::string binding = normalize_keymap_mode(binding_mode_raw);
    if (keymap_mode_is_wildcard(binding))
      return true;
    if (active == "global" || active == "editor")
      return true;
    if (binding == active)
      return true;
    if (active.size() == 1
        && (active[0] == 'n' || active[0] == 'i' || active[0] == 'v' || active[0] == 'o'))
    {
      return binding.find(active[0]) != std::string::npos;
    }
    return false;
  }
  // Bare single-letter keys normalize case-insensitively ("s" matches "S" from
  // chord_name) while keeping explicit Shift+ chords ("Shift+S") distinct.
  bool same_keymap_key(const std::string &a, const std::string &b)
  {
    if (a == b)
      return true;
    if (a.size() == 1 && b.size() == 1 && std::isalpha((unsigned char)a[0])
        && std::isalpha((unsigned char)b[0]))
      return std::tolower((unsigned char)a[0]) == std::tolower((unsigned char)b[0]);
    return false;
  }
} // namespace

bool LuaAPI::run_plugin_keymap(const std::string &k, const std::string &m)
{
  const std::string canon = key_name(k);
  const int cur_buf = editor ? editor->current_buffer : -1;
  const PluginKeymap *buf_exact = nullptr;
  const PluginKeymap *buf_fallback = nullptr;
  const PluginKeymap *fallback = nullptr;
  const PluginKeymap *exact = nullptr;
  for (const auto &x : plugin_keymaps)
  {
    if (x.buffer >= 0 && x.buffer != cur_buf)
      continue;
    if (!same_keymap_key(x.key, canon) || !keymap_mode_matches(x.mode, m))
      continue;
    if (x.callback.empty() && x.command.empty())
      continue;
    const bool exact_mode = !keymap_mode_is_wildcard(normalize_keymap_mode(x.mode));
    if (x.buffer >= 0)
    {
      if (exact_mode)
      {
        if (!buf_exact)
          buf_exact = &x;
      }
      else if (!buf_fallback)
      {
        buf_fallback = &x;
      }
    }
    else if (exact_mode)
    {
      if (!exact)
        exact = &x;
    }
    else if (!fallback)
    {
      fallback = &x;
    }
  }
  const PluginKeymap *chosen =
      buf_exact ? buf_exact : (buf_fallback ? buf_fallback : (exact ? exact : fallback));
  if (!chosen)
    return false;
  if (!chosen->command.empty() && editor)
  {
    if (chosen->command[0] == ':')
      editor->execute_ex_command(chosen->command);
    else if (editor->host_api)
      editor->host_api->io.execute_command(chosen->command);
  }
  else
  {
    call_callback_string(chosen->callback, "");
  }
  return true;
}

bool LuaAPI::run_operator_keymap(const std::string &lhs,
                                 char op,
                                 int count,
                                 Cursor &out_start,
                                 Cursor &out_end,
                                 bool &out_inclusive,
                                 bool &out_linewise,
                                 bool &out_has_range)
{
  out_has_range = false;
  if (!lua_state || !editor || lhs.empty())
    return false;
  const std::string canon = key_name(lhs);
  const int cur_buf = editor->current_buffer;
  const PluginKeymap *buf_match = nullptr;
  const PluginKeymap *global_match = nullptr;
  for (const auto &x : plugin_keymaps)
  {
    if (x.buffer >= 0 && x.buffer != cur_buf)
      continue;
    const std::string bmode = normalize_keymap_mode(x.mode);
    if (bmode.find('o') == std::string::npos)
      continue;
    if (!same_keymap_key(x.key, canon) && x.key != lhs && lower(x.key) != lower(lhs))
      continue;
    if (x.callback.empty() && x.command.empty())
      continue;
    if (x.buffer >= 0)
    {
      if (!buf_match)
        buf_match = &x;
    }
    else if (!global_match)
    {
      global_match = &x;
    }
  }
  const PluginKeymap *chosen = buf_match ? buf_match : global_match;
  if (!chosen)
    return false;

  if (!chosen->command.empty())
  {
    if (chosen->command[0] == ':')
      editor->execute_ex_command(chosen->command);
    else if (editor->host_api)
      editor->host_api->io.execute_command(chosen->command);
    return true;
  }

  auto it = lua_callbacks.find(chosen->callback);
  if (it == lua_callbacks.end())
    return false;

  lua_State *L = static_cast<lua_State *>(lua_state);
  const int top = lua_gettop(L);
  lua_rawgeti(L, LUA_REGISTRYINDEX, it->second);
  lua_newtable(L);
  const std::string op_s(1, op);
  lua_pushstring(L, op_s.c_str());
  lua_setfield(L, -2, "op");
  lua_pushinteger(L, count);
  lua_setfield(L, -2, "count");
  lua_pushstring(L, lhs.c_str());
  lua_setfield(L, -2, "lhs");
  if (cur_buf >= 0 && cur_buf < (int)editor->buffers.size())
  {
    const FileBuffer &fb = editor->buffers[(size_t)cur_buf];
    lua_pushinteger(L, fb.cursor.y + 1);
    lua_setfield(L, -2, "line");
    lua_pushinteger(L, fb.cursor.x + 1);
    lua_setfield(L, -2, "col");
  }
  if (protected_call(L, 1, 1, "Lua operator keymap error") != LUA_OK)
  {
    lua_settop(L, top);
    return true;
  }
  if (lua_istable(L, -1))
  {
    auto read_int_field = [&](const char *k1, const char *k2, int arr_idx, int def_val) -> int
    {
      lua_getfield(L, -1, k1);
      if (lua_isnumber(L, -1))
      {
        const int v = static_cast<int>(lua_tointeger(L, -1));
        lua_pop(L, 1);
        return v;
      }
      lua_pop(L, 1);
      if (k2)
      {
        lua_getfield(L, -1, k2);
        if (lua_isnumber(L, -1))
        {
          const int v = static_cast<int>(lua_tointeger(L, -1));
          lua_pop(L, 1);
          return v;
        }
        lua_pop(L, 1);
      }
      lua_rawgeti(L, -1, arr_idx);
      if (lua_isnumber(L, -1))
      {
        const int v = static_cast<int>(lua_tointeger(L, -1));
        lua_pop(L, 1);
        return v;
      }
      lua_pop(L, 1);
      return def_val;
    };

    const int sl = read_int_field("start_line", "line1", 1, -1);
    const int sc = read_int_field("start_col", "col1", 2, 1);
    const int el = read_int_field("end_line", "line2", 3, -1);
    const int ec = read_int_field("end_col", "col2", 4, 1);
    if (sl >= 1 && el >= 1)
    {
      out_start = {std::max(0, sc - 1), sl - 1};
      out_end = {std::max(0, ec - 1), el - 1};
      out_inclusive = table_bool(L, -1, "inclusive", false);
      out_linewise = table_bool(L, -1, "linewise", false);
      out_has_range = true;
    }
  }
  lua_settop(L, top);
  return true;
}

void LuaAPI::set_fold_expr_from_lua(lua_State *L)
{
  if (!editor)
    return;
  int buf_idx = editor->current_buffer;
  if (lua_gettop(L) >= 2)
  {
    if (lua_isboolean(L, 2))
    {
      buf_idx = lua_toboolean(L, 2) ? editor->current_buffer : -1;
    }
    else if (lua_isnumber(L, 2))
    {
      const int v = static_cast<int>(lua_tointeger(L, 2));
      if (v < 0)
        buf_idx = -1;
      else if (v == 0)
        buf_idx = editor->current_buffer;
      else
        buf_idx = v - 1;
    }
  }

  auto old = fold_expr_refs_.find(buf_idx);
  if (old != fold_expr_refs_.end())
  {
    luaL_unref(L, LUA_REGISTRYINDEX, old->second);
    fold_expr_refs_.erase(old);
  }

  if (!lua_isnoneornil(L, 1))
  {
    luaL_checktype(L, 1, LUA_TFUNCTION);
    lua_pushvalue(L, 1);
    fold_expr_refs_[buf_idx] = luaL_ref(L, LUA_REGISTRYINDEX);
  }

  if (buf_idx >= 0 && buf_idx < (int)editor->buffers.size())
  {
    editor->refresh_fold_ranges(editor->buffers[(size_t)buf_idx]);
    editor->buffers[(size_t)buf_idx].folds_dirty = false;
  }
  else if (buf_idx == -1)
  {
    for (auto &b : editor->buffers)
    {
      editor->refresh_fold_ranges(b);
      b.folds_dirty = false;
    }
  }
  editor->needs_redraw = true;
}

void LuaAPI::clear_fold_expr_from_lua(lua_State *L)
{
  if (!editor)
    return;
  int buf_idx = editor->current_buffer;
  if (lua_gettop(L) >= 1 && lua_isnumber(L, 1))
  {
    const int v = static_cast<int>(lua_tointeger(L, 1));
    buf_idx = (v < 0) ? -1 : ((v == 0) ? editor->current_buffer : (v - 1));
  }
  auto it = fold_expr_refs_.find(buf_idx);
  if (it != fold_expr_refs_.end())
  {
    luaL_unref(L, LUA_REGISTRYINDEX, it->second);
    fold_expr_refs_.erase(it);
  }
  if (buf_idx >= 0 && buf_idx < (int)editor->buffers.size())
  {
    editor->refresh_fold_ranges(editor->buffers[(size_t)buf_idx]);
    editor->buffers[(size_t)buf_idx].folds_dirty = false;
  }
  editor->needs_redraw = true;
}

void LuaAPI::refresh_folds_from_lua(lua_State *L)
{
  if (!editor)
    return;
  int buf_idx = editor->current_buffer;
  if (lua_gettop(L) >= 1 && lua_isnumber(L, 1))
  {
    const int v = static_cast<int>(lua_tointeger(L, 1));
    if (v >= 1 && v <= (int)editor->buffers.size())
      buf_idx = v - 1;
  }
  if (buf_idx >= 0 && buf_idx < (int)editor->buffers.size())
  {
    editor->refresh_fold_ranges(editor->buffers[(size_t)buf_idx]);
    editor->buffers[(size_t)buf_idx].folds_dirty = false;
    editor->needs_redraw = true;
  }
}

bool LuaAPI::compute_lua_fold_ranges(FileBuffer &buf, int buf_idx, std::vector<FoldRange> &out)
{
  if (!lua_state || fold_expr_refs_.empty())
    return false;
  auto it = fold_expr_refs_.find(buf_idx);
  if (it == fold_expr_refs_.end())
    it = fold_expr_refs_.find(-1);
  if (it == fold_expr_refs_.end())
    return false;

  lua_State *L = static_cast<lua_State *>(lua_state);
  const int top = lua_gettop(L);
  const int n = static_cast<int>(buf.line_count());
  out.clear();
  if (n <= 0)
    return true;

  std::vector<int> levels(static_cast<size_t>(n), 0);
  int prev_level = 0;

  for (int i = 0; i < n; i++)
  {
    lua_rawgeti(L, LUA_REGISTRYINDEX, it->second);
    lua_pushinteger(L, i + 1);
    const std::string &line = buf.line(i);
    lua_pushlstring(L, line.data(), line.size());
    lua_pushinteger(L, buf_idx + 1);
    if (protected_call(L, 3, 1, "Lua foldexpr error") != LUA_OK)
    {
      lua_settop(L, top);
      return false;
    }

    // Fast path: callback returns explicit list of {start, end} ranges on line 1.
    if (i == 0 && lua_istable(L, -1))
    {
      const size_t cnt = lua_rawlen(L, -1);
      for (size_t k = 1; k <= cnt; k++)
      {
        lua_rawgeti(L, -1, (int)k);
        if (lua_istable(L, -1))
        {
          lua_rawgeti(L, -1, 1);
          const int s1 = lua_isnumber(L, -1) ? static_cast<int>(lua_tointeger(L, -1)) : 0;
          lua_pop(L, 1);
          lua_rawgeti(L, -1, 2);
          const int e1 = lua_isnumber(L, -1) ? static_cast<int>(lua_tointeger(L, -1)) : 0;
          lua_pop(L, 1);
          if (s1 >= 1 && e1 > s1 && e1 <= n)
          {
            out.push_back(FoldRange{s1 - 1, e1 - 1, false});
          }
        }
        lua_pop(L, 1);
      }
      lua_settop(L, top);
      return true;
    }

    int lvl = prev_level;
    int close_after = -1;
    if (lua_isnumber(L, -1))
    {
      lvl = std::max(0, static_cast<int>(lua_tointeger(L, -1)));
    }
    else if (lua_isstring(L, -1))
    {
      const std::string s = lua_tostring(L, -1);
      if (s == "=")
      {
        lvl = prev_level;
      }
      else if (s.size() >= 2 && s[0] == '>')
      {
        lvl = std::max(0, std::atoi(s.c_str() + 1));
      }
      else if (s.size() >= 2 && s[0] == '<')
      {
        const int target = std::max(1, std::atoi(s.c_str() + 1));
        lvl = target;
        close_after = target - 1;
      }
      else if (s.size() >= 2 && s[0] == 'a')
      {
        lvl = prev_level + std::max(0, std::atoi(s.c_str() + 1));
      }
      else if (s.size() >= 2 && s[0] == 's')
      {
        lvl = std::max(0, prev_level - std::max(0, std::atoi(s.c_str() + 1)));
      }
      else if (!s.empty() && std::isdigit(static_cast<unsigned char>(s[0])))
      {
        lvl = std::max(0, std::atoi(s.c_str()));
      }
    }
    lua_pop(L, 1);

    levels[(size_t)i] = lvl;
    prev_level = (close_after >= 0) ? close_after : lvl;
  }

  // Convert per-line fold levels into nested FoldRange intervals.
  std::vector<std::pair<int, int>> stack; // (level, start_line)
  for (int i = 0; i < n; i++)
  {
    const int lvl = levels[(size_t)i];
    while (!stack.empty() && stack.back().first > lvl)
    {
      const int start = stack.back().second;
      stack.pop_back();
      if (i - 1 > start)
        out.push_back(FoldRange{start, i - 1, false});
    }
    int cur_top = stack.empty() ? 0 : stack.back().first;
    while (cur_top < lvl)
    {
      cur_top++;
      stack.push_back({cur_top, i});
    }
  }
  while (!stack.empty())
  {
    const int start = stack.back().second;
    stack.pop_back();
    if (n - 1 > start)
      out.push_back(FoldRange{start, n - 1, false});
  }
  std::sort(out.begin(),
            out.end(),
            [](const FoldRange &a, const FoldRange &b)
            {
              return a.start_line != b.start_line ? a.start_line < b.start_line
                                                  : a.end_line > b.end_line;
            });
  lua_settop(L, top);
  return true;
}

namespace
{
  // Splits a canonical keymap key into its chord steps, e.g.
  // "Ctrl+T N" -> {"Ctrl+T", "N"}. Keys without a space are a single step.
  std::vector<std::string> keymap_steps(const std::string &key)
  {
    std::vector<std::string> steps;
    size_t start = 0;
    while (start <= key.size())
    {
      const size_t sp = key.find(' ', start);
      const size_t end = (sp == std::string::npos) ? key.size() : sp;
      if (end > start)
      {
        steps.push_back(key.substr(start, end - start));
      }
      start = end + 1;
    }
    return steps;
  }

  // The next chord step of `key` at or past `pos`, in place of the list
  // keymap_steps builds: the prefix check runs this over every registered keymap
  // on every keystroke, and the vectors were most of what a keystroke allocated.
  // Empty steps are skipped the same way keymap_steps skips them.
  bool next_keymap_step(const std::string &key, std::size_t &pos, std::string_view &step)
  {
    while (pos <= key.size())
    {
      const std::size_t space = key.find(' ', pos);
      const std::size_t end = (space == std::string::npos) ? key.size() : space;
      if (end > pos)
      {
        step = std::string_view(key).substr(pos, end - pos);
        pos = end + 1;
        return true;
      }
      if (space == std::string::npos)
      {
        return false;
      }
      pos = space + 1;
    }
    return false;
  }
} // namespace
bool LuaAPI::plugin_keymap_is_prefix(const std::string &chord, const std::string &m)
{
  std::size_t chord_pos = 0;
  std::string_view chord_step;
  if (!next_keymap_step(chord, chord_pos, chord_step))
  {
    return false;
  }
  const int cur_buf = editor ? editor->current_buffer : -1;
  for (const auto &x : plugin_keymaps)
  {
    if (x.buffer >= 0 && x.buffer != cur_buf)
    {
      continue;
    }
    if (!keymap_mode_matches(x.mode, m))
    {
      continue;
    }
    // Walk the typed chord against the registered one step by step: every typed
    // step has to equal the registered step in its place, and the registered
    // chord has to carry at least one step past the typed one. That is the same
    // test as keymap_steps compared like for like, with neither list built.
    std::size_t key_pos = 0;
    std::string_view key_step;
    bool match = true;
    chord_pos = 0;
    while (next_keymap_step(chord, chord_pos, chord_step))
    {
      if (!next_keymap_step(x.key, key_pos, key_step) || key_step != chord_step)
      {
        match = false;
        break;
      }
    }
    // A registered chord that is exactly the typed one is a leaf, not a group.
    if (match && next_keymap_step(x.key, key_pos, key_step))
    {
      return true;
    }
  }
  return false;
}

std::vector<PluginKeymapChild> LuaAPI::plugin_keymap_children(const std::string &chord_path,
                                                              const std::string &m)
{
  const auto prefix = keymap_steps(chord_path);
  std::vector<PluginKeymapChild> out;
  const int cur_buf = editor ? editor->current_buffer : -1;
  for (const auto &x : plugin_keymaps)
  {
    if (x.buffer >= 0 && x.buffer != cur_buf)
      continue;
    if (!keymap_mode_matches(x.mode, m))
      continue;
    const auto steps = keymap_steps(x.key);
    if (steps.size() <= prefix.size())
      continue;
    bool match = true;
    for (size_t i = 0; i < prefix.size(); i++)
    {
      if (steps[i] != prefix[i])
      {
        match = false;
        break;
      }
    }
    if (!match)
      continue;
    const std::string &next = steps[prefix.size()];
    const bool deeper = steps.size() > prefix.size() + 1;
    auto it = std::find_if(
        out.begin(), out.end(), [&next](const PluginKeymapChild &c) { return c.key == next; });
    if (it != out.end())
    {
      it->group = it->group || deeper;
    }
    else
    {
      out.push_back({next, x.detail, deeper});
    }
  }
  std::sort(out.begin(),
            out.end(),
            [](const PluginKeymapChild &a, const PluginKeymapChild &b) { return a.key < b.key; });
  return out;
}

std::string LuaAPI::plugin_keymap_group_title(const std::string &chord_path, const std::string &m)
{
  // The title of a group is the description registered on its bare prefix key:
  // "Alt+D" at the top level, "Alt+D a" for a nested menu. Compared step by step
  // so a nested prefix matches too -- matching single-chord keys only left every
  // submenu untitled.
  const std::vector<std::string> want = keymap_steps(chord_path);
  if (want.empty())
  {
    return "";
  }
  const int cur_buf = editor ? editor->current_buffer : -1;
  for (const auto &x : plugin_keymaps)
  {
    if (x.buffer >= 0 && x.buffer != cur_buf)
      continue;
    if (!keymap_mode_matches(x.mode, m))
      continue;
    if (x.detail.empty())
      continue;
    const std::vector<std::string> have = keymap_steps(x.key);
    if (have.size() != want.size())
      continue;
    if (std::equal(have.begin(), have.end(), want.begin()))
      return x.detail;
  }
  return "";
}

bool LuaAPI::is_rapid_autocmd(const std::string &event)
{
  // Events that can fire many times within a single event-loop drain (once
  // per keystroke) and whose Lua handlers only need the latest state.
  return event == "BufChange" || event == "CursorMoved";
}

void LuaAPI::fire_autocmd(const std::string &e, const std::string &f, int b)
{
  if (is_rapid_autocmd(e) && !flushing_autocmds_)
  {
    // Coalesce: keep the newest payload for this event name and dispatch
    // once at the next flush. The edit delta is captured now because
    // on_buffer_change resets last_edit_ immediately after firing.
    for (auto &pending : pending_autocmds_)
    {
      if (pending.event == e)
      {
        pending.filepath = f;
        pending.buffer = b;
        if (e == "BufChange")
        {
          pending.delta = last_edit_;
        }
        return;
      }
    }
    PendingAutocmd pending;
    pending.event = e;
    pending.filepath = f;
    pending.buffer = b;
    if (e == "BufChange")
    {
      pending.delta = last_edit_;
    }
    pending_autocmds_.push_back(std::move(pending));
    return;
  }
  // Non-rapid events must not jump ahead of coalesced ones, so drain the
  // queue first, then dispatch immediately (which also covers events fired
  // from inside a Lua callback while the queue is being flushed).
  flush_pending_autocmds();
  dispatch_autocmd(e, f, b, e == "BufChange" ? &last_edit_ : nullptr);
}

void LuaAPI::flush_pending_autocmds()
{
  if (pending_autocmds_.empty() || flushing_autocmds_)
  {
    return;
  }
  flushing_autocmds_ = true;
  std::vector<PendingAutocmd> queue = std::move(pending_autocmds_);
  for (const auto &pending : queue)
  {
    dispatch_autocmd(pending.event,
                     pending.filepath,
                     pending.buffer,
                     pending.event == "BufChange" ? &pending.delta : nullptr);
  }
  flushing_autocmds_ = false;
}

void LuaAPI::dispatch_autocmd(const std::string &event,
                              const std::string &filepath,
                              int buffer,
                              const LuaEditDelta *edit)
{
  // Copy the hooks out first. A handler may register, drop or fire autocmds of
  // its own, which would invalidate an iterator over the live vector, and a
  // one-shot hook is unregistered before it runs so that a re-fire from inside
  // its own callback cannot reach it a second time. Its callback ref is only
  // freed after the call, because the call is what needs it.
  std::vector<PluginAutocmd> hooks;
  for (auto it = plugin_autocmds.begin(); it != plugin_autocmds.end();)
  {
    if (it->event != event || !jot_pattern::path_match(it->pattern, filepath))
    {
      ++it;
      continue;
    }
    hooks.push_back(*it);
    if (!it->once)
    {
      ++it;
      continue;
    }
    it = plugin_autocmds.erase(it);
  }
  for (const auto &hook : hooks)
  {
    call_callback_event(hook.callback, event, filepath, buffer, edit);
    if (hook.once)
    {
      drop_callback(hook.callback);
    }
  }
}
void LuaAPI::register_keymap(const std::string &k,
                             const std::string &c,
                             const std::string &cmd,
                             const std::string &d,
                             const std::string &m,
                             int buffer)
{
  if (buffer == -2)
  {
    buffer = editor ? editor->current_buffer : -1;
  }
  const std::string canon_key = key_name(k);
  const std::string canon_mode = normalize_keymap_mode(m);
  for (auto &existing : plugin_keymaps)
  {
    if (existing.buffer == buffer && same_keymap_key(existing.key, canon_key)
        && normalize_keymap_mode(existing.mode) == canon_mode)
    {
      if (!existing.callback.empty() && existing.callback != c)
      {
        drop_callback(existing.callback);
      }
      existing.key = canon_key;
      existing.callback = c;
      existing.command = cmd;
      existing.detail = d;
      existing.mode = canon_mode;
      existing.buffer = buffer;
      return;
    }
  }
  plugin_keymaps.push_back({canon_key, c, cmd, d, canon_mode, buffer});
}
void LuaAPI::remove_keymap(const std::string &key, const std::string &mode, int buffer)
{
  if (buffer == -2)
  {
    buffer = editor ? editor->current_buffer : -1;
  }
  const std::string k = key_name(key);
  const std::string target_mode = mode.empty() ? std::string() : normalize_keymap_mode(mode);
  for (auto it = plugin_keymaps.begin(); it != plugin_keymaps.end();)
  {
    if (it->buffer != buffer || !same_keymap_key(it->key, k)
        || (!target_mode.empty() && normalize_keymap_mode(it->mode) != target_mode))
    {
      ++it;
      continue;
    }
    if (!it->callback.empty())
    {
      drop_callback(it->callback);
    }
    it = plugin_keymaps.erase(it);
  }
}

void LuaAPI::drop_callback(const std::string &callback)
{
  auto cb = lua_callbacks.find(callback);
  if (cb == lua_callbacks.end())
  {
    return;
  }
  if (lua_state)
  {
    luaL_unref(static_cast<lua_State *>(lua_state), LUA_REGISTRYINDEX, cb->second);
  }
  lua_callbacks.erase(cb);
}
void LuaAPI::register_autocmd(const std::string &e,
                              const std::string &c,
                              const std::string &pattern,
                              bool once)
{
  plugin_autocmds.push_back({e, c, pattern, once});
}

void LuaAPI::register_autocmd_from_lua(lua_State *L)
{
  // jot.autocmd(event, fn [, opts]), where opts is {pattern = "*.py",
  // once = true}. A plain string in that place is the pattern, the same
  // shorthand jot.events.subscribe takes for the same option.
  //
  // This is the callable table's __call, so the table arrives as argument 1
  // (`autocmd(...)`, `jot.autocmd(...)` and `jot.autocmd:...` alike), and the
  // event and the function follow it.
  const int self = lua_istable(L, 1) ? 1 : 0;
  luaL_checktype(L, 2 + self, LUA_TFUNCTION);
  std::string pattern;
  bool once = false;
  if (lua_isstring(L, 3 + self))
  {
    pattern = lua_tostring(L, 3 + self);
  }
  else if (lua_istable(L, 3 + self))
  {
    pattern = table_string(L, 3 + self, "pattern", "");
    once = table_bool(L, 3 + self, "once", false);
  }
  lua_pushvalue(L, 2 + self);
  const int ref = luaL_ref(L, LUA_REGISTRYINDEX);
  const std::string id = "lua." + std::to_string(ref);
  lua_callbacks[id] = ref;
  register_autocmd(luaL_optstring(L, 1 + self, ""), id, pattern, once);
}

void LuaAPI::autocmd_exec_from_lua(lua_State *L)
{
  // The hooks for one event name, called now, with the optional table as the
  // payload. This is the other half of a named event: a plugin registers
  // autocmd("User build", fn) and fires it itself, so the name does not have
  // to exist in the editor for the hook to be reachable.
  const std::string event = luaL_checkstring(L, 1);
  if (!lua_isnoneornil(L, 2))
  {
    luaL_checktype(L, 2, LUA_TTABLE);
  }
  if (!lua_initialized || !editor || !editor->event_loop_.is_main_thread())
  {
    return;
  }
  lua_State *S = static_cast<lua_State *>(lua_state);
  const int data = lua_isnoneornil(L, 2) ? 0 : 2;
  // Same snapshot-then-run shape as dispatch_autocmd, with the payload built
  // here instead of by the native event it came from.
  std::vector<PluginAutocmd> hooks;
  for (auto it = plugin_autocmds.begin(); it != plugin_autocmds.end();)
  {
    if (it->event != event)
    {
      ++it;
      continue;
    }
    hooks.push_back(*it);
    if (!it->once)
    {
      ++it;
      continue;
    }
    it = plugin_autocmds.erase(it);
  }
  for (const auto &hook : hooks)
  {
    const int top = lua_gettop(S);
    auto cb = lua_callbacks.find(hook.callback);
    if (cb == lua_callbacks.end())
    {
      continue;
    }
    lua_rawgeti(S, LUA_REGISTRYINDEX, cb->second);
    lua_newtable(S);
    lua_pushstring(S, event.c_str());
    lua_setfield(S, -2, "event");
    if (data != 0)
    {
      copy_event_fields(S, data);
    }
    if (!payload_wanted(S, hook.pattern))
    {
      lua_settop(S, top);
      continue;
    }
    protected_call(S, 1, 0, "Lua event callback error");
    lua_settop(S, top);
    if (hook.once)
    {
      drop_callback(hook.callback);
    }
  }
}

void LuaAPI::push_autocmd_list(lua_State *L)
{
  // Rows in registration order, with the file filter and the one-shot flag
  // spelled out, so a plugin can see what is live instead of guessing why a
  // hook did or did not run.
  const std::string only = luaL_optstring(L, 1, "");
  lua_newtable(L);
  int row = 0;
  for (const auto &hook : plugin_autocmds)
  {
    if (!only.empty() && hook.event != only)
    {
      continue;
    }
    lua_newtable(L);
    lua_pushstring(L, hook.event.c_str());
    lua_setfield(L, -2, "event");
    lua_pushstring(L, hook.pattern.c_str());
    lua_setfield(L, -2, "pattern");
    lua_pushboolean(L, hook.once ? 1 : 0);
    lua_setfield(L, -2, "once");
    lua_rawseti(L, -2, ++row);
  }
}
void LuaAPI::register_panel(const std::string &n, const std::string &c, const std::string &t)
{
  plugin_panels.push_back({n, c, t});
}
bool LuaAPI::run_plugin_callback(const std::string &c, const std::string &a)
{
  return call_callback_string(c, a);
}
void LuaAPI::show_picker(const std::string &a, const std::string &b, const std::string &c)
{
  if (editor && editor->host_api)
    editor->host_api->io.show_plugin_picker(a, b, c);
}
void LuaAPI::show_panel(const std::string &s, bool focus)
{
  if (editor && editor->host_api)
    editor->host_api->io.show_plugin_panel(s, focus);
}
void LuaAPI::close_plugin_panel()
{
  if (!editor)
    return;
  editor->active_plugin_panel.clear();
  editor->close_right_panel_tab(Editor::RIGHT_PANEL_PLUGIN);
  editor->needs_redraw = true;
}
std::vector<PluginPanelRow>
LuaAPI::plugin_panel_rows(const std::string &name, const std::string &action, int index)
{
  for (auto &p : plugin_panels)
    if (p.name == name)
    {
      auto i = lua_callbacks.find(p.callback);
      if (i == lua_callbacks.end())
        return {};
      lua_State *L = static_cast<lua_State *>(lua_state);
      const int top = lua_gettop(L);
      lua_rawgeti(L, LUA_REGISTRYINDEX, i->second);
      lua_pushstring(L, name.c_str());
      if (action.empty())
      {
        lua_pushnil(L);
      }
      else
      {
        lua_newtable(L);
        lua_pushstring(L, action.c_str());
        lua_setfield(L, -2, "action");
        lua_pushinteger(L, index);
        lua_setfield(L, -2, "index");
      }
      if (protected_call(L, 2, 1, "Lua plugin panel error") != LUA_OK)
      {
        lua_settop(L, top);
        return {};
      }
      std::vector<PluginPanelRow> out;
      if (lua_istable(L, -1))
      {
        const int rows = lua_gettop(L);
        const size_t count = lua_rawlen(L, rows);
        for (size_t r = 1; r <= count; r++)
        {
          lua_rawgeti(L, rows, (int)r);
          PluginPanelRow row;
          if (lua_istable(L, -1))
          {
            row.text = table_string(L, -1, "text", "");
            row.detail = table_string(L, -1, "detail", "");
            row.kind = table_string(L, -1, "kind", "");
            row.action = table_string(L, -1, "action", "");
            row.icon = table_string(L, -1, "icon", "");
            row.icon_fg = table_color(L, -1, "icon_fg");
            row.fg = table_color(L, -1, "fg");
            row.bold = table_bool(L, -1, "bold", false);
            row.selected = table_bool(L, -1, "selected", false);
          }
          else if (lua_isstring(L, -1))
          {
            row.text = lua_tostring(L, -1);
          }
          lua_pop(L, 1);
          out.push_back(std::move(row));
        }
      }
      lua_settop(L, top);
      return out;
    }
  return {};
}

bool LuaAPI::plugin_panel_key(
    const std::string &name, const std::string &key, bool ctrl, bool shift, bool alt)
{
  if (!lua_state)
    return false;
  for (auto &p : plugin_panels)
    if (p.name == name)
    {
      auto i = lua_callbacks.find(p.callback);
      if (i == lua_callbacks.end())
        return false;
      lua_State *L = static_cast<lua_State *>(lua_state);
      const int top = lua_gettop(L);
      lua_rawgeti(L, LUA_REGISTRYINDEX, i->second);
      lua_pushstring(L, name.c_str());
      lua_newtable(L);
      lua_pushstring(L, "key");
      lua_setfield(L, -2, "action");
      lua_pushstring(L, key.c_str());
      lua_setfield(L, -2, "key");
      lua_pushboolean(L, ctrl ? 1 : 0);
      lua_setfield(L, -2, "ctrl");
      lua_pushboolean(L, shift ? 1 : 0);
      lua_setfield(L, -2, "shift");
      lua_pushboolean(L, alt ? 1 : 0);
      lua_setfield(L, -2, "alt");
      if (protected_call(L, 2, 1, "Lua plugin panel error") != LUA_OK)
      {
        lua_settop(L, top);
        return false;
      }
      // A key is answered with a boolean: only an explicit true means the
      // panel used it. Rows are what a panel returns for a paint, so a panel
      // that has no interest in keys (LeetCode) returns its rows here and the
      // key carries on to whatever it would have reached anyway.
      const bool consumed = lua_isboolean(L, -1) != 0 && lua_toboolean(L, -1) != 0;
      lua_settop(L, top);
      return consumed;
    }
  return false;
}

std::vector<std::string> LuaAPI::plugin_panel_lines(const std::string &name)
{
  for (auto &p : plugin_panels)
    if (p.name == name)
    {
      auto i = lua_callbacks.find(p.callback);
      if (i == lua_callbacks.end())
        return {};
      lua_State *L = static_cast<lua_State *>(lua_state);
      lua_rawgeti(L, LUA_REGISTRYINDEX, i->second);
      lua_pushstring(L, name.c_str());
      if (protected_call(L, 1, 1, "Lua plugin panel error") != LUA_OK)
      {
        lua_pop(L, 1);
        return {};
      }
      std::vector<std::string> out;
      if (lua_istable(L, -1))
      {
        lua_pushnil(L);
        while (lua_next(L, -2))
        {
          out.push_back(lua_tostring(L, -1) ? lua_tostring(L, -1) : "");
          lua_pop(L, 1);
        }
      }
      lua_pop(L, 1);
      return out;
    }
  return {};
}
std::vector<PluginPickerRow> LuaAPI::plugin_picker_items(const std::string &callback)
{
  auto i = lua_callbacks.find(callback);
  if (i == lua_callbacks.end())
    return {};
  lua_State *L = static_cast<lua_State *>(lua_state);
  lua_rawgeti(L, LUA_REGISTRYINDEX, i->second);
  lua_pushstring(L, "");
  if (protected_call(L, 1, 1, "Lua picker callback error") != LUA_OK)
  {
    lua_pop(L, 1);
    return {};
  }
  std::vector<PluginPickerRow> out;
  if (lua_istable(L, -1))
  {
    lua_pushnil(L);
    while (lua_next(L, -2))
    {
      // A row is a plain string (the label stands for itself) or a table with
      // `label`, `value` (what the select callback receives instead of the
      // display text), `detail` (right-aligned secondary text; empty shows
      // none) and `fg` (the row's own colour).
      PluginPickerRow row;
      if (lua_istable(L, -1))
      {
        row.label = table_string(L, -1, "label", "");
        row.value = table_string(L, -1, "value", "");
        row.detail = table_string(L, -1, "detail", "");
        row.fg = table_color(L, -1, "fg");
      }
      else if (lua_isstring(L, -1))
      {
        row.label = lua_tostring(L, -1);
      }
      out.push_back(std::move(row));
      lua_pop(L, 1);
    }
  }
  lua_pop(L, 1);
  return out;
}

// ---------------------------------------------------------------------------
// Extended native surface (jot.config / jot.git / jot.tasks / jot.symbols /
// jot.debugger / jot.editor / jot.theme). Every function below reads or acts
// on live Editor state directly, so Lua plugins get first-class access to the
// same native capabilities the UI uses - no C++ rebuild needed for features.
