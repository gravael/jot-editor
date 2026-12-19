// Modal keymap grammar tests for runtime/lua/features/keymaps.lua:
// verifies group titles, command existence, case-insensitive child uniqueness,
// Ctrl+W / Space leader resolution, and mode isolation.
#include "core/editor.h"
#include "commands/utils.h"
#include "lua/api/api.h"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cctype>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

extern "C"
{
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>
}

namespace
{
  struct KeymapRecord
  {
    std::string mode;
    std::string chords;
    bool has_function = false;
    std::string command;
    std::string detail;
    int function_ref = LUA_NOREF;
  };

  struct Grammar
  {
    std::vector<KeymapRecord> entries;
  };

  Grammar g;
  std::string g_last_lua_error;

  const KeymapRecord *find(const std::string &chords, const std::string &mode = "")
  {
    for (const auto &entry : g.entries)
    {
      if (entry.chords == chords && (mode.empty() || entry.mode == mode))
      {
        return &entry;
      }
    }
    return nullptr;
  }

  bool is_mode_token(const std::string &raw)
  {
    std::string s = raw;
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return (char)std::tolower(c); });
    return s == "n" || s == "i" || s == "v" || s == "x" || s == "normal" || s == "insert"
           || s == "visual" || s == "global" || s == "editor";
  }

  int stub_keymap_set(lua_State *L)
  {
    auto push_one = [&](const std::string &mode, const char *chords, int act_idx, int desc_idx)
    {
      KeymapRecord rec;
      rec.mode = mode;
      rec.chords = chords ? chords : "";
      if (lua_isfunction(L, act_idx))
      {
        rec.has_function = true;
        lua_pushvalue(L, act_idx);
        rec.function_ref = luaL_ref(L, LUA_REGISTRYINDEX);
      }
      else if (lua_isstring(L, act_idx))
      {
        std::string cmd = lua_tostring(L, act_idx);
        if (!cmd.empty() && cmd[0] == ':')
          cmd.erase(0, 1);
        rec.command = cmd;
      }
      if (lua_isstring(L, desc_idx))
        rec.detail = lua_tostring(L, desc_idx);
      g.entries.push_back(std::move(rec));
    };

    if (lua_istable(L, 1))
    {
      const char *chords = luaL_checkstring(L, 2);
      const size_t n = lua_rawlen(L, 1);
      for (size_t i = 1; i <= n; i++)
      {
        lua_rawgeti(L, 1, (int)i);
        const char *m = lua_tostring(L, -1);
        if (m && *m)
          push_one(m, chords, 3, 4);
        lua_pop(L, 1);
      }
      return 0;
    }

    if (lua_gettop(L) >= 3 && lua_isstring(L, 1) && lua_isstring(L, 2)
        && is_mode_token(lua_tostring(L, 1)))
    {
      push_one(lua_tostring(L, 1), lua_tostring(L, 2), 3, 4);
      return 0;
    }

    push_one(luaL_optstring(L, 4, "global"), luaL_checkstring(L, 1), 2, 3);
    return 0;
  }

  int stub_noop(lua_State *)
  {
    return 0;
  }

  int stub_returns_empty_string(lua_State *L)
  {
    lua_pushstring(L, "");
    return 1;
  }

  int stub_returns_one(lua_State *L)
  {
    lua_pushinteger(L, 1);
    return 1;
  }

  int stub_returns_empty_table(lua_State *L)
  {
    lua_newtable(L);
    return 1;
  }

  void push_stub_jot(lua_State *L)
  {
    lua_newtable(L); // jot
    lua_newtable(L); // jot.keymap
    lua_pushcfunction(L, stub_keymap_set);
    lua_setfield(L, -2, "set");
    lua_setfield(L, -2, "keymap");

    lua_newtable(L); // jot.buffer
    lua_pushcfunction(L, stub_returns_empty_string);
    lua_setfield(L, -2, "current_file");
    lua_pushcfunction(L, stub_returns_one);
    lua_setfield(L, -2, "cursor");
    lua_pushcfunction(L, stub_returns_empty_table);
    lua_setfield(L, -2, "list");
    lua_pushcfunction(L, stub_noop);
    lua_setfield(L, -2, "switch");
    lua_setfield(L, -2, "buffer");

    lua_newtable(L); // jot.editor
    lua_pushcfunction(L, stub_noop);
    lua_setfield(L, -2, "toggle_sidebar");
    lua_setfield(L, -2, "editor");

    lua_newtable(L); // jot.debugger
    for (const char *name : {"toggle_breakpoint", "scroll_output", "cycle_thread", "cycle_frame"})
    {
      lua_pushcfunction(L, stub_noop);
      lua_setfield(L, -2, name);
    }
    lua_setfield(L, -2, "debugger");
    lua_setglobal(L, "jot");
  }

  Editor &probe_editor()
  {
    static bool seeded = false;
    if (!seeded)
    {
      char cfgdir[] = "/tmp/jot_keymap_grammar_XXXXXX";
      REQUIRE(mkdtemp(cfgdir) != nullptr);
      setenv("JOT_CONFIG_HOME", cfgdir, 1);
      setenv("JOT_CACHE_HOME", cfgdir, 1);
      seeded = true;
    }
    static Editor e;
    return e;
  }

  bool load_grammar(lua_State *L)
  {
    g = Grammar{};
    luaL_openlibs(L);
    push_stub_jot(L);
    const std::string path = std::string(JOT_LUA_SOURCE_DIR) + "/features/keymaps.lua";
    if (luaL_loadfile(L, path.c_str()) != LUA_OK || lua_pcall(L, 0, 0, 0) != LUA_OK)
    {
      const char *err = lua_tostring(L, -1);
      g_last_lua_error = err ? err : "(unknown lua error)";
      return false;
    }
    return true;
  }
} // namespace

TEST_CASE("The modal keymap grammar registers Space leader and Ctrl+W groups", "[jot][keymap]")
{
  lua_State *L = luaL_newstate();
  REQUIRE(L != nullptr);
  INFO(g_last_lua_error);
  REQUIRE(load_grammar(L));

  for (const char *prefix : {"Space", "Space f", "Space c", "Space b", "Space w", "Space g",
                             "Space x", "Space u", "Space t", "Space s", "Ctrl+W"})
  {
    const KeymapRecord *entry = find(prefix);
    INFO("prefix=" << prefix);
    REQUIRE(entry != nullptr);
    REQUIRE_FALSE(entry->has_function);
    REQUIRE(entry->command.empty());
    REQUIRE_FALSE(entry->detail.empty());
  }

  REQUIRE(find("Space f f", "n") != nullptr);
  REQUIRE(find("Space c d", "n") != nullptr);
  REQUIRE(find("Space b d", "n") != nullptr);
  REQUIRE(find("Space w v", "n") != nullptr);
  REQUIRE(find("Space g g", "n") != nullptr);
  REQUIRE(find("Space u m", "n") != nullptr);
  REQUIRE(find("Space s w (", "n") != nullptr);
  REQUIRE(find("Space s w (", "v") != nullptr);
  REQUIRE(find("Ctrl+Enter", "i") != nullptr);
  lua_close(L);
}

TEST_CASE("No two keymap children of a prefix differ only by case within a mode", "[jot][keymap]")
{
  lua_State *L = luaL_newstate();
  REQUIRE(L != nullptr);
  REQUIRE(load_grammar(L));

  std::map<std::pair<std::string, std::string>, std::string> seen;
  for (const auto &entry : g.entries)
  {
    const size_t sp = entry.chords.rfind(' ');
    if (sp == std::string::npos)
      continue;
    const std::string parent = entry.mode + "::" + entry.chords.substr(0, sp);
    const std::string child = entry.chords.substr(sp + 1);
    std::string low = child;
    std::transform(low.begin(), low.end(), low.begin(),
                   [](unsigned char c) { return (char)std::tolower(c); });
    auto key = std::make_pair(parent, low);
    auto it = seen.find(key);
    if (it != seen.end())
    {
      INFO("Collision under " << parent << ": " << it->second << " vs " << child);
      REQUIRE(it->second == child);
    }
    else
    {
      seen[key] = child;
    }
  }
  lua_close(L);
}

TEST_CASE("Space leader resolves in Normal mode and inserts space in Insert mode", "[jot][keymap]")
{
  Editor &e = probe_editor();
  e.set_home_menu_visible(false);
  e.host().core.set_buffer_content("alpha beta\n");
  e.host().core.set_cursor(0, 0);
  e.set_mode_for_test(EditorMode::Normal);

  // Space opens which-key in Normal mode; Ctrl+C closes it.
  e.terminal_key_for_test(' ');
  REQUIRE(e.which_key_open_for_test());
  e.terminal_key_for_test('c', true);
  REQUIRE_FALSE(e.which_key_open_for_test());

  // Space in Insert mode types a literal space instead of opening which-key.
  e.set_mode_for_test(EditorMode::Insert);
  e.terminal_key_for_test(' ');
  REQUIRE_FALSE(e.which_key_open_for_test());
  REQUIRE(e.host().core.buffer_content() == " alpha beta\n");
}
