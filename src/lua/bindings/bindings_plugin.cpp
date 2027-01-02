// Lua host bindings: Plugin registration surface (commands, keymaps, autocmds, panels, update
// handlers, status segments, restart).

#include "core/editor.h"
#include "lua/api/api.h"
#include "lua/bindings/bindings_internal.h"
#include <algorithm>
#include <cctype>

namespace lua_bind
{

  int l_register_command(lua_State *L)
  {
    auto &a = api(L);
    // Support both direct call (command(name, fn, ...)) and callable table
    // __call (jot.command(name, fn, ...)), where arg 1 is the table itself.
    const int self = lua_istable(L, 1) ? 1 : 0;
    const char *name = luaL_optstring(L, 1 + self, "");
    luaL_checktype(L, 2 + self, LUA_TFUNCTION);
    std::string detail = "Runtime command";
    int buf_idx = -1;
    const int opts_idx = 3 + self;
    if (lua_gettop(L) >= opts_idx && lua_istable(L, opts_idx))
    {
      lua_getfield(L, opts_idx, "desc");
      if (lua_isstring(L, -1))
        detail = lua_tostring(L, -1);
      lua_pop(L, 1);
      lua_getfield(L, opts_idx, "buffer");
      if (lua_isboolean(L, -1))
      {
        if (lua_toboolean(L, -1))
          buf_idx = -2;
      }
      else if (lua_isnumber(L, -1))
      {
        const int v = static_cast<int>(lua_tointeger(L, -1));
        if (v == 0)
          buf_idx = -2;
        else if (v >= 1)
          buf_idx = v - 1;
      }
      lua_pop(L, 1);
    }
    else if (lua_gettop(L) >= opts_idx && lua_isstring(L, opts_idx))
    {
      detail = lua_tostring(L, opts_idx);
    }
    lua_pushvalue(L, 2 + self);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    std::string id = "lua." + std::to_string(ref);
    a.lua_callbacks[id] = ref;
    a.register_command(name, id, detail, buf_idx);
    return 0;
  }
  int l_remove_command(lua_State *L)
  {
    auto &a = api(L);
    const char *name = luaL_checkstring(L, 1);
    int buf_idx = -1;
    if (lua_istable(L, 2))
    {
      lua_getfield(L, 2, "buffer");
      if (lua_isboolean(L, -1))
      {
        if (lua_toboolean(L, -1))
          buf_idx = -2;
      }
      else if (lua_isnumber(L, -1))
      {
        const int v = static_cast<int>(lua_tointeger(L, -1));
        if (v == 0)
          buf_idx = -2;
        else if (v >= 1)
          buf_idx = v - 1;
      }
      lua_pop(L, 1);
    }
    a.remove_command(name, buf_idx);
    return 0;
  }
  int l_command_list(lua_State *L)
  {
    api(L).push_command_list(L);
    return 1;
  }
  int l_fold_set_expr(lua_State *L)
  {
    api(L).set_fold_expr_from_lua(L);
    return 0;
  }
  int l_fold_clear_expr(lua_State *L)
  {
    api(L).clear_fold_expr_from_lua(L);
    return 0;
  }
  int l_fold_refresh(lua_State *L)
  {
    api(L).refresh_folds_from_lua(L);
    return 0;
  }
  // Handler for the native :update command. Stored under the reserved
  // "update.cmd" callback id (see LuaAPI::run_update_command).
  int l_register_update_handler(lua_State *L)
  {
    auto &a = api(L);
    luaL_checktype(L, 1, LUA_TFUNCTION);
    lua_pushvalue(L, 1);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    a.set_update_handler_ref(ref);
    return 0;
  }
  namespace
  {
    bool is_mode_spec_token(const std::string &raw)
    {
      std::string s = raw;
      std::transform(s.begin(), s.end(), s.begin(),
                     [](unsigned char c) { return (char)std::tolower(c); });
      if (s == "n" || s == "i" || s == "v" || s == "x" || s == "o" || s == "normal"
          || s == "insert" || s == "visual" || s == "visual_line" || s == "operator"
          || s == "operator_pending" || s == "global" || s == "editor")
      {
        return true;
      }
      if (s.size() >= 2 && s.size() <= 4)
      {
        for (char c : s)
        {
          if (c != 'n' && c != 'i' && c != 'v' && c != 'x' && c != 'o')
            return false;
        }
        return true;
      }
      return false;
    }
  } // namespace

  int l_register_keymap(lua_State *L)
  {
    auto &a = api(L);
    const int nargs = lua_gettop(L);

    auto resolve_buf_opt = [&](int opts_idx) -> int
    {
      if (lua_gettop(L) < opts_idx || !lua_istable(L, opts_idx))
        return -1;
      lua_getfield(L, opts_idx, "buffer");
      int buf_idx = -1;
      if (lua_isboolean(L, -1))
      {
        if (lua_toboolean(L, -1))
          buf_idx = -2;
      }
      else if (lua_isnumber(L, -1))
      {
        const int v = static_cast<int>(lua_tointeger(L, -1));
        if (v == 0)
          buf_idx = -2;
        else if (v >= 1)
          buf_idx = v - 1;
      }
      lua_pop(L, 1);
      return buf_idx;
    };

    auto register_one = [&](const std::string &mode, const char *key, int action_idx, int desc_idx)
    {
      std::string cb;
      std::string cmd;
      if (lua_isfunction(L, action_idx))
      {
        lua_pushvalue(L, action_idx);
        int ref = luaL_ref(L, LUA_REGISTRYINDEX);
        cb = "lua." + std::to_string(ref);
        a.lua_callbacks[cb] = ref;
      }
      else
      {
        cmd = luaL_optstring(L, action_idx, "");
      }
      std::string desc;
      int buf_idx = -1;
      if (lua_gettop(L) >= desc_idx && lua_istable(L, desc_idx))
      {
        lua_getfield(L, desc_idx, "desc");
        if (lua_isstring(L, -1))
          desc = lua_tostring(L, -1);
        lua_pop(L, 1);
        buf_idx = resolve_buf_opt(desc_idx);
      }
      else
      {
        desc = luaL_optstring(L, desc_idx, "");
      }
      a.register_keymap(key, cb, cmd, desc, mode, buf_idx);
    };

    // Mode-aware table form: jot.keymap.set({"n", "v"}, key, action [, desc])
    if (lua_istable(L, 1))
    {
      const char *key = luaL_optstring(L, 2, "");
      const size_t n = lua_rawlen(L, 1);
      for (size_t i = 1; i <= n; i++)
      {
        lua_rawgeti(L, 1, (int)i);
        const char *m = lua_tostring(L, -1);
        if (m && *m)
          register_one(m, key, 3, 4);
        lua_pop(L, 1);
      }
      return 0;
    }

    // Mode-aware string form: jot.keymap.set("n", key, action [, desc])
    if (nargs >= 3 && lua_isstring(L, 1) && lua_isstring(L, 2)
        && (lua_isfunction(L, 3) || lua_isstring(L, 3)))
    {
      const std::string first = lua_tostring(L, 1);
      if (is_mode_spec_token(first))
      {
        register_one(first, lua_tostring(L, 2), 3, 4);
        return 0;
      }
    }

    // Legacy form: jot.keymap.set(key, action [, desc [, mode]])
    register_one(luaL_optstring(L, 4, "global"), luaL_optstring(L, 1, ""), 2, 3);
    return 0;
  }
  int l_register_autocmd(lua_State *L)
  {
    api(L).register_autocmd_from_lua(L);
    return 0;
  }
  // jot.autocmd.exec(event[, data]): fires the hooks registered for a name the
  // plugin fires itself, the other half of autocmd("User build", fn).
  int l_autocmd_exec(lua_State *L)
  {
    api(L).autocmd_exec_from_lua(L);
    return 0;
  }
  // jot.autocmd.list([event]): what the session has registered.
  int l_autocmd_list(lua_State *L)
  {
    api(L).push_autocmd_list(L);
    return 1;
  }
  int l_register_panel(lua_State *L)
  {
    auto &a = api(L);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    lua_pushvalue(L, 2);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    std::string id = "lua." + std::to_string(ref);
    a.lua_callbacks[id] = ref;
    a.register_panel(luaL_optstring(L, 1, ""), id, luaL_optstring(L, 3, ""));
    return 0;
  }
  int l_keymap_remove(lua_State *L)
  {
    auto &a = api(L);
    const char *key = luaL_checkstring(L, 1);
    std::string mode;
    int buf_idx = -1;
    if (lua_isstring(L, 2))
    {
      mode = lua_tostring(L, 2);
    }
    const int opts_idx = lua_istable(L, 2) ? 2 : (lua_istable(L, 3) ? 3 : 0);
    if (opts_idx > 0)
    {
      lua_getfield(L, opts_idx, "buffer");
      if (lua_isboolean(L, -1))
      {
        if (lua_toboolean(L, -1))
          buf_idx = -2;
      }
      else if (lua_isnumber(L, -1))
      {
        const int v = static_cast<int>(lua_tointeger(L, -1));
        if (v == 0)
          buf_idx = -2;
        else if (v >= 1)
          buf_idx = v - 1;
      }
      lua_pop(L, 1);
    }
    a.remove_keymap(key, mode, buf_idx);
    return 0;
  }
  int l_status_register(lua_State *L)
  {
    api(L).register_status_segment(L);
    return 0;
  }
  int l_status_unregister(lua_State *L)
  {
    api(L).unregister_status_segment(L);
    return 0;
  }
  int l_lua_path(lua_State *L)
  {
    api(L).lua_path_to_lua(L);
    return 1;
  }
  int l_lua_dir(lua_State *L)
  {
    api(L).lua_dir_to_lua(L);
    return 1;
  }
  int l_policy_set(lua_State *L)
  {
    // jot.policy.set(name, table) hands the named piece of native policy to a
    // Lua module; set(name, nil) hands it back.
    const char *name = luaL_checkstring(L, 1);
    api(L).set_lua_policy(L, name, 2);
    lua_pushboolean(L, api(L).has_lua_policy(name));
    return 1;
  }
  int l_policy_has(lua_State *L)
  {
    lua_pushboolean(L, api(L).has_lua_policy(luaL_checkstring(L, 1)));
    return 1;
  }
  int l_policy_names(lua_State *L)
  {
    api(L).lua_policy_names_to_lua(L);
    return 1;
  }
  int l_lua_reload(lua_State *L)
  {
    // Always (ok, result): a module on success, the error on failure, and nil
    // for a whole-runtime reload.
    api(L).lua_reload_from_lua(L);
    return 2;
  }
  int l_lua_eval(lua_State *L)
  {
    // (true, results...) or (false, error); the count varies with the chunk.
    return api(L).lua_eval_from_lua(L);
  }
} // namespace lua_bind
