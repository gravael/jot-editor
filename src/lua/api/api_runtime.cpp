// LuaAPI runtime lifecycle: state cleanup, config and plugin loading,
// callback dispatch, the UI-kit runtime bootstrap, and process-memory
// reporting.
#include "base/msgpack.h"
#include "core/editor.h"
#include "core/host_api.h"
#include "core/rpc_server.h"
#include "lua/api/api.h"
#include "lua/api/api_internal.h"
#include "lua/bindings/bindings_internal.h"

extern "C"
{
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>
}

using namespace jot_lua;

namespace fs = std::filesystem;

#include "lua/embedded_lua.h"
#include "lua/lua_loader.h"
#include <chrono>
#include <filesystem>
#include <fstream>

#ifndef _WIN32
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#else
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <psapi.h>
#include <windows.h>
#pragma comment(lib, "psapi.lib")
#endif

namespace
{
  // The user's Lua directory: $JOT_CONFIG_HOME when set (which is what the
  // probes pin), else the platform config dir. Shared by the plugin scan, the
  // config file and the module path, so the three can never disagree about
  // where "the user's Lua" lives.
  fs::path lua_config_root()
  {
    const char *env = getenv("JOT_CONFIG_HOME");
    if (env && *env)
    {
      return env;
    }
    const char *app = getenv("APPDATA");
    if (app && *app)
    {
      return fs::path(app) / "jot";
    }
    const char *home = getenv("HOME");
    if (home)
    {
      return fs::path(home) / ".config" / "jot";
    }
    return {};
  }
} // namespace

void LuaAPI::setup_lua_module_path(lua_State *L)
{
  // package.path for the user's own files. Without this a Lua feature is one
  // file, because `require` resolves against Lua's built-in paths (the process
  // CWD and LUA_PATH), never the editor's config dir -- so a feature that wants
  // a module tree had to be compiled into the binary. The config dir and its
  // lua/ and plugins/ subdirectories come first, so a user file of the same
  // name always wins over a bundled one.
  const fs::path root = lua_config_root();
  std::string prefix;
  if (!root.empty())
  {
    for (const fs::path &dir : {root, root / "lua", root / "plugins"})
    {
      prefix += (dir / "?.lua").string() + ";";
      prefix += (dir / "?" / "init.lua").string() + ";";
    }
  }
  lua_getglobal(L, "package");
  if (!lua_istable(L, -1))
  {
    lua_pop(L, 1);
    return;
  }
  lua_getfield(L, -1, "path");
  const char *existing = lua_tostring(L, -1);
  const std::string path = prefix + (existing ? existing : "");
  lua_pop(L, 1);
  lua_pushlstring(L, path.data(), path.size());
  lua_setfield(L, -2, "path");
  lua_pop(L, 1);
}

void LuaAPI::cleanup()
{
  if (!lua_state)
    return;
  cancel_all_timers();
  clear_floats();
  if (lsp_hover_ui_ref_ != LUA_NOREF)
  {
    luaL_unref(static_cast<lua_State *>(lua_state), LUA_REGISTRYINDEX, lsp_hover_ui_ref_);
    lsp_hover_ui_ref_ = LUA_NOREF;
  }
  if (lsp_snippet_handler_ref_ != LUA_NOREF)
  {
    luaL_unref(static_cast<lua_State *>(lua_state), LUA_REGISTRYINDEX, lsp_snippet_handler_ref_);
    lsp_snippet_handler_ref_ = LUA_NOREF;
  }
  // The raw layer's callbacks and the policy providers: unref before the state
  // goes away.
  clear_raw_hooks();
  clear_lua_policies();
  clear_file_watchers();
  if (lua_state)
  {
    for (const auto &kv : pending_lsp_custom_)
      luaL_unref(static_cast<lua_State *>(lua_state), LUA_REGISTRYINDEX, kv.second);
    for (const auto &kv : outbound_rpc_notif_refs_)
      luaL_unref(static_cast<lua_State *>(lua_state), LUA_REGISTRYINDEX, kv.second);
    for (const auto &kv : fold_expr_refs_)
      luaL_unref(static_cast<lua_State *>(lua_state), LUA_REGISTRYINDEX, kv.second);
  }
  fold_expr_refs_.clear();
  outbound_rpc_notif_refs_.clear();
  for (auto &kv : outbound_rpc_clients_)
  {
    if (kv.second)
      kv.second->close();
  }
  outbound_rpc_clients_.clear();
  pending_lsp_custom_.clear();
  lua_ui_handlers_.clear();
  bundled_ui_handlers_.clear();
  frame_components_ref_ = LUA_NOREF;
  lua_close(static_cast<lua_State *>(lua_state));
  lua_state = nullptr;
  lua_callbacks.clear();
  lua_initialized = false;
  timer_entries_.clear();
}
void LuaAPI::clear_runtime_state()
{
  plugin_commands.clear();
  plugin_keymaps.clear();
  plugin_autocmds.clear();
  plugin_panels.clear();
  status_segments_.clear();
  plugin_load_status.clear();
  cancel_all_timers();
  clear_floats();
  if (lua_state)
  {
    for (auto &x : lua_callbacks)
      luaL_unref(static_cast<lua_State *>(lua_state), LUA_REGISTRYINDEX, x.second);
    for (auto &kv : event_subscribers_)
      for (auto &s : kv.second)
        luaL_unref(static_cast<lua_State *>(lua_state), LUA_REGISTRYINDEX, s.ref);
  }
  lua_callbacks.clear();
  event_subscribers_.clear();
  pending_lsp_hover.clear();
  pending_lsp_definition.clear();
  pending_lsp_symbols.clear();
  pending_lsp_completion.clear();
  pending_debugger_stack.clear();
  pending_debugger_variables.clear();
  pending_debugger_threads.clear();
  pending_debugger_session = -1;
  edit_snapshots_.clear();
  last_edit_ = LuaEditDelta{};
  if (lsp_snippet_handler_ref_ != LUA_NOREF && lua_state)
  {
    luaL_unref(static_cast<lua_State *>(lua_state), LUA_REGISTRYINDEX, lsp_snippet_handler_ref_);
    lsp_snippet_handler_ref_ = LUA_NOREF;
  }
  // A plugin reload drops the raw layer's callbacks and the policy providers
  // with everything else: a painter or key hook left over from the previous run
  // would keep running against a state that no longer defines it, and a policy
  // provider would keep answering for a module that is gone (the bundled one
  // registers again as it reloads, so the fallback covers the gap).
  clear_raw_hooks();
  clear_lua_policies();
  clear_file_watchers();
  if (lua_state)
  {
    for (const auto &kv : pending_lsp_custom_)
      luaL_unref(static_cast<lua_State *>(lua_state), LUA_REGISTRYINDEX, kv.second);
    for (const auto &kv : outbound_rpc_notif_refs_)
      luaL_unref(static_cast<lua_State *>(lua_state), LUA_REGISTRYINDEX, kv.second);
    for (const auto &kv : fold_expr_refs_)
      luaL_unref(static_cast<lua_State *>(lua_state), LUA_REGISTRYINDEX, kv.second);
  }
  fold_expr_refs_.clear();
  outbound_rpc_notif_refs_.clear();
  for (auto &kv : outbound_rpc_clients_)
  {
    if (kv.second)
      kv.second->close();
  }
  outbound_rpc_clients_.clear();
  pending_lsp_custom_.clear();
}
bool LuaAPI::load_script_path(const std::string &module, const std::string &path)
{
  lua_State *L = static_cast<lua_State *>(lua_state);
  int top = lua_gettop(L);
  if (luaL_loadfile(L, path.c_str())
      || protected_call(L, 0, 0, "Lua plugin error") != LUA_OK)
  {
    std::string e = lua_tostring(L, -1);
    lua_pop(L, 1);
    plugin_load_status.push_back({module, path, false, e});
    // The first line carries file:line; the stack stays in :plugins.
    const std::string first = e.substr(0, e.find('\n'));
    if (editor)
      editor->set_transient_message("Plugin failed: " + first, 8000);
    lua_settop(L, top);
    return false;
  }
  plugin_load_status.push_back({module, path, true, ""});
  return true;
}
void LuaAPI::load_config_file()
{
  if (!lua_initialized)
    return;
  const fs::path root = lua_config_root();
  if (root.empty())
    return;
  fs::path cfg = root / "config.lua";
  if (fs::exists(cfg))
    load_script_path("jot_config", cfg.string());
}
bool LuaAPI::load_plugins()
{
  if (!lua_initialized)
    return false;
  clear_runtime_state();
  for (const auto &handler : lua_ui_handlers_)
    luaL_unref(static_cast<lua_State *>(lua_state), LUA_REGISTRYINDEX, handler.second);
  lua_ui_handlers_.clear();
  if (!load_ui_kit_runtime(static_cast<lua_State *>(lua_state)))
    return false;
  const fs::path root = lua_config_root();
  if (root.empty())
    return true;
  fs::create_directories(root / "plugins");
  load_config_file();
  fs::path init = root / "init.lua";
  if (fs::exists(init))
    load_script_path("jot_init", init.string());
  std::vector<fs::path> files;
  for (auto &e : fs::directory_iterator(root / "plugins"))
  {
    if (e.is_regular_file() && e.path().extension() == ".lua")
      files.push_back(e.path());
    else if (e.is_directory() && fs::exists(e.path() / "plugin.lua"))
      files.push_back(e.path() / "plugin.lua");
  }
  std::sort(files.begin(), files.end());
  for (auto &p : files)
    load_script_path("jot_plugin_" + p.stem().string(), p.string());
  if (editor)
    editor->apply_config_live();
  fire_autocmd("EditorEnter");
  return true;
}
void LuaAPI::lua_dir_to_lua(lua_State *L)
{
  lua_pushstring(L, lua_config_root().string().c_str());
}

std::string LuaAPI::config_dir() const
{
  return lua_config_root().string();
}

void LuaAPI::lua_path_to_lua(lua_State *L)
{
  lua_getglobal(L, "package");
  if (!lua_istable(L, -1))
  {
    lua_settop(L, 0);
    lua_pushstring(L, "");
    return;
  }
  lua_getfield(L, -1, "path");
  const char *path = lua_tostring(L, -1);
  lua_pushstring(L, path ? path : "");
  // Return the string, dropping `package` below it.
  lua_replace(L, -3);
  lua_settop(L, 1);
}

void LuaAPI::lua_reload_from_lua(lua_State *L)
{
  const char *name = luaL_optstring(L, 1, "");
  if (!lua_state)
  {
    lua_pushboolean(L, 0);
    lua_pushstring(L, "Lua runtime is not initialized");
    return;
  }
  if (!name || !*name)
  {
    // No module named: the whole user runtime, init.lua and every plugin file,
    // re-runs. That is the same work as :reloadplugins, reachable from a
    // keymap, an autocmd or another module. The second return is nil: there is
    // no single module value to hand back.
    reload_plugins();
    lua_pushboolean(L, 1);
    lua_pushnil(L);
    return;
  }
  lua_State *S = static_cast<lua_State *>(lua_state);
  const int top = lua_gettop(S);
  // Drop the module and anything loaded under it from package.loaded, so the
  // next require re-runs the file instead of handing back the cached table.
  // A module that was never required is simply absent, which is not an error.
  const std::string prefix = std::string(name) + ".";
  std::vector<std::string> stale;
  lua_getglobal(S, "package");
  if (lua_istable(S, -1))
  {
    lua_getfield(S, -1, "loaded");
    if (lua_istable(S, -1))
    {
      lua_pushnil(S);
      while (lua_next(S, -2))
      {
        if (lua_type(S, -2) == LUA_TSTRING)
        {
          const std::string key = lua_tostring(S, -2);
          if (key == name || key.compare(0, prefix.size(), prefix) == 0)
          {
            stale.push_back(key);
          }
        }
        lua_pop(S, 1);
      }
      for (const std::string &key : stale)
      {
        lua_pushnil(S);
        lua_setfield(S, -2, key.c_str());
      }
    }
  }
  lua_settop(S, top);
  lua_getglobal(L, "require");
  if (!lua_isfunction(L, -1))
  {
    lua_settop(L, top);
    lua_pushboolean(L, 0);
    lua_pushstring(L, "require is not available");
    return;
  }
  lua_pushstring(L, name);
  if (lua_pcall(L, 1, 1, 0) != LUA_OK)
  {
    // false, error: a module that throws while reloading reports what it threw
    // instead of leaving the script with a bare failure.
    lua_pushboolean(L, 0);
    lua_insert(L, -2);
    return;
  }
  // true, the module's value: the file ran again (stale.size() entries were
  // dropped from package.loaded to make that happen).
  lua_pushboolean(L, 1);
  lua_insert(L, -2);
}

namespace
{
  // One value made readable for :lua: the bundled inspect when it is there,
  // tostring otherwise. `index` is absolute, so pushing the lookup table does
  // not move it.
  std::string eval_value_text(lua_State *L, int index)
  {
    const int top = lua_gettop(L);
    lua_getglobal(L, "jot");
    if (lua_istable(L, -1))
    {
      lua_getfield(L, -1, "lib");
      if (lua_istable(L, -1))
      {
        lua_getfield(L, -1, "inspect");
        if (lua_istable(L, -1))
        {
          lua_getfield(L, -1, "inspect");
          if (lua_isfunction(L, -1))
          {
            lua_pushvalue(L, index);
            if (protected_call(L, 1, 1, "Lua inspect error") == LUA_OK
                && lua_isstring(L, -1))
            {
              std::string text = lua_tostring(L, -1);
              lua_settop(L, top);
              return text;
            }
          }
        }
      }
    }
    lua_settop(L, top);
    lua_getglobal(L, "tostring");
    if (lua_isfunction(L, -1))
    {
      lua_pushvalue(L, index);
      if (protected_call(L, 1, 1, "Lua tostring error") == LUA_OK && lua_isstring(L, -1))
      {
        std::string text = lua_tostring(L, -1);
        lua_settop(L, top);
        return text;
      }
    }
    lua_settop(L, top);
    return "nil";
  }
} // namespace

int LuaAPI::lua_eval_from_lua(lua_State *L)
{
  size_t len = 0;
  const char *code = luaL_checklstring(L, 1, &len);
  if (!lua_initialized || !lua_state || static_cast<lua_State *>(lua_state) != L)
  {
    lua_pushboolean(L, 0);
    lua_pushstring(L, "Lua runtime is not available here");
    return 2;
  }
  const int args = lua_gettop(L);
  if (luaL_loadbuffer(L, code, len, "=(jot lua)") != LUA_OK
      || protected_call(L, 0, LUA_MULTRET, "Lua eval error") != LUA_OK)
  {
    lua_pushboolean(L, 0);
    lua_insert(L, -2);
    return 2;
  }
  const int results = lua_gettop(L) - args;
  lua_pushboolean(L, 1);
  lua_insert(L, args + 1);
  return results + 1;
}

bool LuaAPI::eval_code(const std::string &code, std::string &out)
{
  out.clear();
  if (!lua_initialized || !lua_state)
  {
    out = "Lua runtime is not initialized";
    return false;
  }
  lua_State *L = static_cast<lua_State *>(lua_state);
  const int top = lua_gettop(L);
  if (luaL_loadbuffer(L, code.data(), code.size(), "=(jot lua)") != LUA_OK)
  {
    const char *message = lua_tostring(L, -1);
    out = message ? message : "Lua load error";
    lua_settop(L, top);
    return false;
  }
  if (protected_call(L, 0, LUA_MULTRET, "Lua eval error") != LUA_OK)
  {
    const char *message = lua_tostring(L, -1);
    out = message ? message : "Lua error";
    lua_settop(L, top);
    return false;
  }
  const int results = lua_gettop(L) - top;
  for (int i = 1; i <= results; i++)
  {
    if (i > 1)
      out += "\t";
    out += eval_value_text(L, top + i);
  }
  lua_settop(L, top);
  return true;
}

void LuaAPI::reload_plugins()
{
  load_plugins();
  // Re-register the bundled inline-diagnostics autocmd, which
  // clear_runtime_state() inside load_plugins() wipes (same reason it is
  // loaded after load_plugins() at boot).
  if (lua_initialized)
  {
    jot_lua::load_bundled_lua_file(
        static_cast<lua_State *>(lua_state), "features/decorations.lua", "Decorations");
    jot_lua::load_bundled_lua_file(
        static_cast<lua_State *>(lua_state), "features/todo_comments.lua", "TodoComments");
    // The bundled policy providers register here for the same reason: the
    // clear_runtime_state() above dropped them, and a reload must leave the
    // session where a fresh boot would be. User config has already re-run, so a
    // provider it owns is in place first and keeps the name.
    load_bible_runtime(static_cast<lua_State *>(lua_state));
    load_settings_runtime(static_cast<lua_State *>(lua_state));
    load_comments_runtime(static_cast<lua_State *>(lua_state));
  }
  fire_autocmd("PluginReload");
  if (editor)
    editor->set_message("Reloaded " + std::to_string(plugin_load_status.size())
                        + " plugin file(s)");
}
bool LuaAPI::call_callback_string(const std::string &id, const std::string &arg)
{
  if (!lua_initialized || !editor || !editor->event_loop_.is_main_thread())
    return false;
  auto it = lua_callbacks.find(id);
  if (it == lua_callbacks.end())
    return false;
  lua_State *L = static_cast<lua_State *>(lua_state);
  int top = lua_gettop(L);
  lua_rawgeti(L, LUA_REGISTRYINDEX, it->second);
  lua_pushstring(L, arg.c_str());
  bool ok = protected_call(L, 1, 0, "Lua callback error") == LUA_OK;
  lua_settop(L, top);
  return ok;
}
bool LuaAPI::call_callback_event(const std::string &id,
                                 const std::string &event,
                                 const std::string &filepath,
                                 int buffer,
                                 const LuaEditDelta *edit)
{
  if (!lua_initialized || !editor || !editor->event_loop_.is_main_thread())
    return false;
  auto it = lua_callbacks.find(id);
  if (it == lua_callbacks.end())
    return false;
  lua_State *L = static_cast<lua_State *>(lua_state);
  int top = lua_gettop(L);
  lua_rawgeti(L, LUA_REGISTRYINDEX, it->second);
  lua_newtable(L);
  lua_pushstring(L, event.c_str());
  lua_setfield(L, -2, "event");
  lua_pushstring(L, filepath.c_str());
  lua_setfield(L, -2, "path");
  if (buffer < 0)
    lua_pushnil(L);
  else
    lua_pushinteger(L, buffer + 1);
  lua_setfield(L, -2, "buffer");
  if (buffer >= 0 && buffer < (int)editor->buffers.size())
  {
    const Cursor pos = editor->buffers[(size_t)buffer].cursor;
    lua_pushinteger(L, pos.y + 1);
    lua_setfield(L, -2, "line");
    lua_pushinteger(L, pos.x + 1);
    lua_setfield(L, -2, "column");
  }
  if (event == "BufChange" && edit && edit->valid)
  {
    lua_pushinteger(L, edit->start_line);
    lua_setfield(L, -2, "edit_start_line");
    lua_pushinteger(L, edit->start_col);
    lua_setfield(L, -2, "edit_start_col");
    lua_pushinteger(L, edit->end_line);
    lua_setfield(L, -2, "edit_end_line");
    lua_pushinteger(L, edit->end_col);
    lua_setfield(L, -2, "edit_end_col");
    lua_pushstring(L, edit->inserted.c_str());
    lua_setfield(L, -2, "edit_inserted");
    lua_pushstring(L, edit->removed.c_str());
    lua_setfield(L, -2, "edit_removed");
    lua_pushboolean(L, edit->multiline);
    lua_setfield(L, -2, "edit_multiline");
  }
  if (protected_call(L, 1, 0, "Lua event callback error") != LUA_OK)
  {
    lua_settop(L, top);
    return false;
  }
  lua_settop(L, top);
  return true;
}
long long LuaAPI::process_memory_bytes()
{
  // The status line polls this every frame; re-read at most once a second.
  const auto now = std::chrono::steady_clock::now();
  if (cached_process_memory_bytes_ >= 0
      && now - last_process_memory_read_ < std::chrono::seconds(1))
  {
    return cached_process_memory_bytes_;
  }

  long long resident = -1;
#ifdef _WIN32
  PROCESS_MEMORY_COUNTERS counters{};
  if (GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)))
  {
    resident = (long long)counters.WorkingSetSize;
  }
#else
  // Linux /proc/self/statm: "size resident shared text lib data dt" - the
  // second field is the resident set in pages.
  std::ifstream statm("/proc/self/statm");
  if (statm)
  {
    long long total_pages = 0;
    long long resident_pages = 0;
    statm >> total_pages >> resident_pages;
    const long page_size = sysconf(_SC_PAGESIZE);
    if (resident_pages > 0 && page_size > 0)
    {
      resident = resident_pages * (long long)page_size;
    }
  }
  if (resident < 0)
  {
    // Fallback: peak RSS (KB on Linux/macOS) - close enough when statm is
    // unavailable (some sandboxes hide /proc).
    struct rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) == 0 && usage.ru_maxrss > 0)
    {
      resident = (long long)usage.ru_maxrss * 1024;
    }
  }
#endif
  cached_process_memory_bytes_ = resident;
  last_process_memory_read_ = now;
  return resident;
}

void LuaAPI::push_process_stats(lua_State *L)
{
  lua_newtable(L);

  long long rss_bytes = -1;
  long long vsize_bytes = -1;
  double cpu_user_ms = -1.0;
  double cpu_sys_ms = -1.0;
  int threads = -1;
  int open_fds = -1;
  long long pid = -1;

#ifdef _WIN32
  pid = static_cast<long long>(GetCurrentProcessId());
  PROCESS_MEMORY_COUNTERS counters{};
  if (GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)))
  {
    rss_bytes = static_cast<long long>(counters.WorkingSetSize);
    vsize_bytes = static_cast<long long>(counters.PagefileUsage);
  }
  FILETIME create_t{}, exit_t{}, kernel_t{}, user_t{};
  if (GetProcessTimes(GetCurrentProcess(), &create_t, &exit_t, &kernel_t, &user_t))
  {
    auto ft_to_ms = [](const FILETIME &ft) -> double
    {
      ULARGE_INTEGER u{};
      u.LowPart = ft.dwLowDateTime;
      u.HighPart = ft.dwHighDateTime;
      return static_cast<double>(u.QuadPart) / 10000.0;
    };
    cpu_sys_ms = ft_to_ms(kernel_t);
    cpu_user_ms = ft_to_ms(user_t);
  }
#else
  pid = static_cast<long long>(getpid());
  {
    std::ifstream statm("/proc/self/statm");
    if (statm)
    {
      long long total_pages = 0;
      long long resident_pages = 0;
      statm >> total_pages >> resident_pages;
      const long page_size = sysconf(_SC_PAGESIZE);
      if (page_size > 0)
      {
        if (resident_pages > 0)
        {
          rss_bytes = resident_pages * static_cast<long long>(page_size);
        }
        if (total_pages > 0)
        {
          vsize_bytes = total_pages * static_cast<long long>(page_size);
        }
      }
    }
  }
  struct rusage usage{};
  if (getrusage(RUSAGE_SELF, &usage) == 0)
  {
    cpu_user_ms =
        static_cast<double>(usage.ru_utime.tv_sec) * 1000.0
        + static_cast<double>(usage.ru_utime.tv_usec) / 1000.0;
    cpu_sys_ms =
        static_cast<double>(usage.ru_stime.tv_sec) * 1000.0
        + static_cast<double>(usage.ru_stime.tv_usec) / 1000.0;
    if (rss_bytes < 0 && usage.ru_maxrss > 0)
    {
      rss_bytes = static_cast<long long>(usage.ru_maxrss) * 1024;
    }
  }
  {
    std::ifstream status("/proc/self/status");
    std::string line;
    while (status && std::getline(status, line))
    {
      if (line.rfind("Threads:", 0) == 0)
      {
        const char *p = line.c_str() + 8;
        while (*p == ' ' || *p == '\t')
        {
          p++;
        }
        const int parsed = std::atoi(p);
        if (parsed > 0)
        {
          threads = parsed;
        }
        break;
      }
    }
  }
  {
    std::error_code ec;
    int fd_count = 0;
    for (const auto &entry : fs::directory_iterator("/proc/self/fd", ec))
    {
      (void)entry;
      fd_count++;
    }
    if (!ec)
    {
      open_fds = fd_count;
    }
  }
#endif

  if (rss_bytes >= 0)
  {
    cached_process_memory_bytes_ = rss_bytes;
    last_process_memory_read_ = std::chrono::steady_clock::now();
    lua_pushinteger(L, rss_bytes);
    lua_setfield(L, -2, "rss_bytes");
  }
  if (vsize_bytes >= 0)
  {
    lua_pushinteger(L, vsize_bytes);
    lua_setfield(L, -2, "vsize_bytes");
  }
  if (pid >= 0)
  {
    lua_pushinteger(L, pid);
    lua_setfield(L, -2, "pid");
  }
  if (cpu_user_ms >= 0.0)
  {
    lua_pushnumber(L, cpu_user_ms);
    lua_setfield(L, -2, "cpu_user_ms");
  }
  if (cpu_sys_ms >= 0.0)
  {
    lua_pushnumber(L, cpu_sys_ms);
    lua_setfield(L, -2, "cpu_sys_ms");
  }
  if (threads > 0)
  {
    lua_pushinteger(L, threads);
    lua_setfield(L, -2, "threads");
  }
  if (open_fds >= 0)
  {
    lua_pushinteger(L, open_fds);
    lua_setfield(L, -2, "open_fds");
  }

  if (editor)
  {
    const auto &fp = editor->frame_perf;
    const auto now = std::chrono::steady_clock::now();
    const long long uptime_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(now - fp.started_at).count();
    lua_pushinteger(L, uptime_ms >= 0 ? uptime_ms : 0);
    lua_setfield(L, -2, "uptime_ms");
    lua_pushinteger(L, static_cast<lua_Integer>(fp.total_frames));
    lua_setfield(L, -2, "frame_count");
    lua_pushnumber(L, static_cast<double>(fp.last_frame_us) / 1000.0);
    lua_setfield(L, -2, "frame_last_ms");

    double avg_ms = 0.0;
    double p95_ms = 0.0;
    double max_ms = 0.0;
    if (fp.frame_samples > 0)
    {
      uint32_t sorted[FramePerfTracker::kHistory];
      uint64_t sum = 0;
      uint32_t mx = 0;
      for (size_t i = 0; i < fp.frame_samples; i++)
      {
        const uint32_t v = fp.frame_us[i];
        sorted[i] = v;
        sum += v;
        if (v > mx)
        {
          mx = v;
        }
      }
      std::sort(sorted, sorted + fp.frame_samples);
      const size_t p95_idx =
          std::min(fp.frame_samples - 1, (fp.frame_samples * 95) / 100);
      avg_ms = (static_cast<double>(sum) / static_cast<double>(fp.frame_samples)) / 1000.0;
      p95_ms = static_cast<double>(sorted[p95_idx]) / 1000.0;
      max_ms = static_cast<double>(mx) / 1000.0;
    }
    lua_pushnumber(L, avg_ms);
    lua_setfield(L, -2, "frame_avg_ms");
    lua_pushnumber(L, p95_ms);
    lua_setfield(L, -2, "frame_p95_ms");
    lua_pushnumber(L, max_ms);
    lua_setfield(L, -2, "frame_max_ms");

    // Decay stale FPS readout if no frame rendered for >1.5s.
    const int64_t now_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
    double fps = fp.last_fps;
    if (fp.fps_window_start_ms > 0 && now_ms - fp.fps_window_start_ms > 1500)
    {
      fps = (static_cast<double>(fp.fps_window_frames) * 1000.0)
            / static_cast<double>(now_ms - fp.fps_window_start_ms);
    }
    lua_pushnumber(L, fps);
    lua_setfield(L, -2, "fps");

    lua_pushinteger(L, static_cast<lua_Integer>(editor->buffers.size()));
    lua_setfield(L, -2, "buffers");
    lua_pushinteger(L, static_cast<lua_Integer>(editor->panes.size()));
    lua_setfield(L, -2, "panes");
    const size_t term_count =
        editor->integrated_terminals.size() + (editor->floating_terminal ? 1u : 0u);
    lua_pushinteger(L, static_cast<lua_Integer>(term_count));
    lua_setfield(L, -2, "terminals");
    lua_pushinteger(L, static_cast<lua_Integer>(editor->lsp_clients.size()));
    lua_setfield(L, -2, "lsp_clients");

    int ts_trees = 0;
#ifdef JOT_TREESITTER
    for (const auto &b : editor->buffers)
    {
      if (b.ts_tree != nullptr)
      {
        ts_trees++;
      }
    }
#endif
    lua_pushinteger(L, ts_trees);
    lua_setfield(L, -2, "ts_trees");
    lua_pushinteger(L, static_cast<lua_Integer>(timer_entries_.size()));
    lua_setfield(L, -2, "timers");
    lua_pushinteger(L, static_cast<lua_Integer>(file_watch_refs_.size()));
    lua_setfield(L, -2, "watches");
  }
}

namespace
{
  jot_msgpack::Value lua_to_msgpack(lua_State *L, int idx, int depth)
  {
    using jot_msgpack::Value;
    if (depth > 32)
      return Value::nil();
    if (idx < 0)
      idx = lua_gettop(L) + idx + 1;
    switch (lua_type(L, idx))
    {
    case LUA_TNIL:
    case LUA_TNONE:
      return Value::nil();
    case LUA_TBOOLEAN:
      return Value::boolean(lua_toboolean(L, idx) != 0);
    case LUA_TNUMBER:
    {
      const double n = lua_tonumber(L, idx);
      const auto iv = static_cast<int64_t>(n);
      if (static_cast<double>(iv) == n)
        return Value::integer(iv);
      return Value::floating(n);
    }
    case LUA_TSTRING:
    {
      size_t len = 0;
      const char *s = lua_tolstring(L, idx, &len);
      return Value::str(s ? std::string(s, len) : std::string());
    }
    case LUA_TTABLE:
    {
      // Treat dense 1..N integer-keyed tables as arrays, everything else as maps.
      size_t count = 0;
      size_t max_int_key = 0;
      bool array_like = true;
      lua_pushnil(L);
      while (lua_next(L, idx) != 0)
      {
        if (lua_type(L, -2) == LUA_TNUMBER)
        {
          const double k = lua_tonumber(L, -2);
          const auto ki = static_cast<int64_t>(k);
          if (ki >= 1 && static_cast<double>(ki) == k)
          {
            if (static_cast<size_t>(ki) > max_int_key)
              max_int_key = static_cast<size_t>(ki);
          }
          else
          {
            array_like = false;
          }
        }
        else
        {
          array_like = false;
        }
        count++;
        lua_pop(L, 1);
      }
      if (array_like && count == max_int_key)
      {
        Value arr = Value::array();
        arr.arr.reserve(count);
        for (size_t i = 1; i <= count; i++)
        {
          lua_rawgeti(L, idx, static_cast<int>(i));
          arr.arr.push_back(lua_to_msgpack(L, -1, depth + 1));
          lua_pop(L, 1);
        }
        return arr;
      }
      Value obj = Value::object();
      lua_pushnil(L);
      while (lua_next(L, idx) != 0)
      {
        Value k = lua_to_msgpack(L, -2, depth + 1);
        Value v = lua_to_msgpack(L, -1, depth + 1);
        obj.map.emplace_back(std::move(k), std::move(v));
        lua_pop(L, 1);
      }
      return obj;
    }
    default:
      return Value::nil();
    }
  }

  void msgpack_to_lua(lua_State *L, const jot_msgpack::Value &v, int depth)
  {
    using jot_msgpack::Type;
    if (depth > 32)
    {
      lua_pushnil(L);
      return;
    }
    switch (v.type)
    {
    case Type::Nil:
      lua_pushnil(L);
      break;
    case Type::Bool:
      lua_pushboolean(L, v.b ? 1 : 0);
      break;
    case Type::Int:
      lua_pushinteger(L, static_cast<lua_Integer>(v.i));
      break;
    case Type::UInt:
      lua_pushinteger(L, static_cast<lua_Integer>(v.u));
      break;
    case Type::Float:
      lua_pushnumber(L, v.f);
      break;
    case Type::Str:
      lua_pushlstring(L, v.s.data(), v.s.size());
      break;
    case Type::Bin:
      lua_pushlstring(L, reinterpret_cast<const char *>(v.bin.data()), v.bin.size());
      break;
    case Type::Array:
      lua_newtable(L);
      for (size_t i = 0; i < v.arr.size(); i++)
      {
        msgpack_to_lua(L, v.arr[i], depth + 1);
        lua_rawseti(L, -2, static_cast<int>(i + 1));
      }
      break;
    case Type::Map:
      lua_newtable(L);
      for (const auto &kv : v.map)
      {
        msgpack_to_lua(L, kv.first, depth + 1);
        msgpack_to_lua(L, kv.second, depth + 1);
        lua_settable(L, -3);
      }
      break;
    default:
      lua_pushnil(L);
      break;
    }
  }

  std::vector<jot_msgpack::Value> lua_params_to_msgpack(lua_State *L, int idx)
  {
    std::vector<jot_msgpack::Value> out;
    if (lua_gettop(L) < idx || !lua_istable(L, idx))
      return out;
    const size_t n = lua_rawlen(L, idx);
    out.reserve(n);
    for (size_t i = 1; i <= n; i++)
    {
      lua_rawgeti(L, idx, static_cast<int>(i));
      out.push_back(lua_to_msgpack(L, -1, 0));
      lua_pop(L, 1);
    }
    return out;
  }
} // namespace

bool LuaAPI::eval_msgpack(const std::string &code, jot_msgpack::Value &result, std::string &error)
{
  if (!lua_state)
  {
    error = "Lua runtime not initialized";
    return false;
  }
  lua_State *L = static_cast<lua_State *>(lua_state);
  const int top = lua_gettop(L);

  // Support both expression form ("1 + 2") and full statement chunks ("return 1 + 2").
  const std::string expr_chunk = "return " + code;
  int load_rc = luaL_loadbuffer(L, expr_chunk.data(), expr_chunk.size(), "=rpc");
  if (load_rc != LUA_OK)
  {
    lua_pop(L, 1);
    load_rc = luaL_loadbuffer(L, code.data(), code.size(), "=rpc");
  }
  if (load_rc != LUA_OK)
  {
    const char *msg = lua_tostring(L, -1);
    error = msg ? msg : "Lua syntax error";
    lua_settop(L, top);
    return false;
  }
  if (lua_pcall(L, 0, 1, 0) != LUA_OK)
  {
    const char *msg = lua_tostring(L, -1);
    error = msg ? msg : "Lua runtime error";
    lua_settop(L, top);
    return false;
  }
  result = lua_to_msgpack(L, -1, 0);
  lua_settop(L, top);
  return true;
}

bool LuaAPI::get_global_msgpack(const std::string &name, jot_msgpack::Value &result)
{
  if (!lua_state)
    return false;
  lua_State *L = static_cast<lua_State *>(lua_state);
  const int top = lua_gettop(L);
  lua_getglobal(L, name.c_str());
  result = lua_to_msgpack(L, -1, 0);
  lua_settop(L, top);
  return true;
}

bool LuaAPI::set_global_msgpack(const std::string &name, const jot_msgpack::Value &val)
{
  if (!lua_state)
    return false;
  lua_State *L = static_cast<lua_State *>(lua_state);
  const int top = lua_gettop(L);
  msgpack_to_lua(L, val, 0);
  lua_setglobal(L, name.c_str());
  lua_settop(L, top);
  return true;
}

void LuaAPI::push_rpc_address(lua_State *L)
{
  if (!editor || !editor->rpc_server || !editor->rpc_server->active())
  {
    lua_pushnil(L);
    return;
  }
  lua_pushstring(L, editor->rpc_server->address().c_str());
}

void LuaAPI::push_rpc_clients(lua_State *L)
{
  const size_t n = (editor && editor->rpc_server) ? editor->rpc_server->client_count() : 0;
  lua_pushinteger(L, static_cast<lua_Integer>(n));
}

void LuaAPI::push_rpc_channels(lua_State *L)
{
  if (!editor || !editor->rpc_server || !editor->rpc_server->active())
  {
    lua_newtable(L);
    return;
  }
  msgpack_to_lua(L, editor->rpc_server->list_channels_value(), 0);
}

void LuaAPI::rpc_notify_from_lua(lua_State *L)
{
  if (!editor || !editor->rpc_server || !editor->rpc_server->active())
  {
    lua_pushboolean(L, 0);
    return;
  }
  const char *method = luaL_checkstring(L, 1);
  const int n = lua_gettop(L);
  std::vector<jot_msgpack::Value> params;
  params.reserve(n > 1 ? static_cast<size_t>(n - 1) : 0);
  for (int i = 2; i <= n; i++)
  {
    params.push_back(lua_to_msgpack(L, i, 0));
  }
  editor->rpc_server->broadcast_notification(method, params);
  lua_pushboolean(L, 1);
}

void LuaAPI::rpc_publish_from_lua(lua_State *L)
{
  if (!editor || !editor->rpc_server || !editor->rpc_server->active())
  {
    lua_pushboolean(L, 0);
    return;
  }
  const char *event = luaL_checkstring(L, 1);
  const int n = lua_gettop(L);
  std::vector<jot_msgpack::Value> params;
  params.reserve(n > 1 ? static_cast<size_t>(n - 1) : 0);
  for (int i = 2; i <= n; i++)
  {
    params.push_back(lua_to_msgpack(L, i, 0));
  }
  editor->rpc_server->publish_event(event, params);
  lua_pushboolean(L, 1);
}

void LuaAPI::rpc_request_from_lua(lua_State *L)
{
  if (!editor || !editor->rpc_server || !editor->rpc_server->active())
  {
    lua_pushboolean(L, 0);
    return;
  }
  const uint64_t chan_id = static_cast<uint64_t>(luaL_checkinteger(L, 1));
  const char *method = luaL_checkstring(L, 2);
  const auto params = lua_params_to_msgpack(L, 3);
  int cb_ref = LUA_NOREF;
  if (lua_isfunction(L, 4))
  {
    lua_pushvalue(L, 4);
    cb_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  }
  const bool ok = editor->rpc_server->request_client(
      chan_id,
      method,
      params,
      [this, cb_ref](const jot_msgpack::Value &err, const jot_msgpack::Value &res)
      {
        if (cb_ref == LUA_NOREF || !lua_state)
          return;
        lua_State *S = static_cast<lua_State *>(lua_state);
        const int top = lua_gettop(S);
        lua_rawgeti(S, LUA_REGISTRYINDEX, cb_ref);
        luaL_unref(S, LUA_REGISTRYINDEX, cb_ref);
        msgpack_to_lua(S, err, 0);
        msgpack_to_lua(S, res, 0);
        protected_call(S, 2, 0, "jot.rpc.request callback error");
        lua_settop(S, top);
      });
  if (!ok && cb_ref != LUA_NOREF)
  {
    luaL_unref(L, LUA_REGISTRYINDEX, cb_ref);
  }
  lua_pushboolean(L, ok ? 1 : 0);
}

void LuaAPI::rpc_connect_from_lua(lua_State *L)
{
  if (!editor)
  {
    lua_pushnil(L);
    return;
  }
  const std::string addr = luaL_checkstring(L, 1);
  auto client = std::make_unique<RpcOutboundClient>(*editor);
  if (!client->connect(addr))
  {
    lua_pushnil(L);
    return;
  }
  const uint64_t cid = next_outbound_rpc_id_++;
  outbound_rpc_clients_.emplace(cid, std::move(client));

  // Return a Lua handle table: { id, address, request, notify, on_notification, close, is_connected }.
  lua_newtable(L);
  lua_pushinteger(L, static_cast<lua_Integer>(cid));
  lua_setfield(L, -2, "id");
  lua_pushstring(L, addr.c_str());
  lua_setfield(L, -2, "address");
  lua_pushcfunction(L, lua_bind::l_rpc_client_request);
  lua_setfield(L, -2, "request");
  lua_pushcfunction(L, lua_bind::l_rpc_client_notify);
  lua_setfield(L, -2, "notify");
  lua_pushcfunction(L, lua_bind::l_rpc_client_on_notif);
  lua_setfield(L, -2, "on_notification");
  lua_pushcfunction(L, lua_bind::l_rpc_client_close);
  lua_setfield(L, -2, "close");
  lua_pushcfunction(L, lua_bind::l_rpc_client_connected);
  lua_setfield(L, -2, "is_connected");
}

static uint64_t rpc_handle_id(lua_State *L, int idx)
{
  if (lua_istable(L, idx))
  {
    lua_getfield(L, idx, "id");
    const uint64_t id = static_cast<uint64_t>(lua_tointeger(L, -1));
    lua_pop(L, 1);
    return id;
  }
  return static_cast<uint64_t>(luaL_checkinteger(L, idx));
}

void LuaAPI::rpc_client_request_from_lua(lua_State *L)
{
  const uint64_t cid = rpc_handle_id(L, 1);
  auto it = outbound_rpc_clients_.find(cid);
  if (it == outbound_rpc_clients_.end() || !it->second)
  {
    lua_pushboolean(L, 0);
    return;
  }
  const char *method = luaL_checkstring(L, 2);
  const auto params = lua_params_to_msgpack(L, 3);
  int cb_ref = LUA_NOREF;
  if (lua_isfunction(L, 4))
  {
    lua_pushvalue(L, 4);
    cb_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  }
  const bool ok = it->second->request(
      method,
      params,
      [this, cb_ref](const jot_msgpack::Value &err, const jot_msgpack::Value &res)
      {
        if (cb_ref == LUA_NOREF || !lua_state)
          return;
        lua_State *S = static_cast<lua_State *>(lua_state);
        const int top = lua_gettop(S);
        lua_rawgeti(S, LUA_REGISTRYINDEX, cb_ref);
        luaL_unref(S, LUA_REGISTRYINDEX, cb_ref);
        msgpack_to_lua(S, err, 0);
        msgpack_to_lua(S, res, 0);
        protected_call(S, 2, 0, "jot.rpc client request callback error");
        lua_settop(S, top);
      });
  if (!ok && cb_ref != LUA_NOREF)
  {
    luaL_unref(L, LUA_REGISTRYINDEX, cb_ref);
  }
  lua_pushboolean(L, ok ? 1 : 0);
}

void LuaAPI::rpc_client_notify_from_lua(lua_State *L)
{
  const uint64_t cid = rpc_handle_id(L, 1);
  auto it = outbound_rpc_clients_.find(cid);
  if (it == outbound_rpc_clients_.end() || !it->second)
  {
    lua_pushboolean(L, 0);
    return;
  }
  const char *method = luaL_checkstring(L, 2);
  const auto params = lua_params_to_msgpack(L, 3);
  lua_pushboolean(L, it->second->notify(method, params) ? 1 : 0);
}

void LuaAPI::rpc_client_on_notif_from_lua(lua_State *L)
{
  const uint64_t cid = rpc_handle_id(L, 1);
  auto it = outbound_rpc_clients_.find(cid);
  if (it == outbound_rpc_clients_.end() || !it->second)
  {
    lua_pushboolean(L, 0);
    return;
  }
  auto prev = outbound_rpc_notif_refs_.find(cid);
  if (prev != outbound_rpc_notif_refs_.end())
  {
    luaL_unref(L, LUA_REGISTRYINDEX, prev->second);
    outbound_rpc_notif_refs_.erase(prev);
  }
  if (!lua_isfunction(L, 2))
  {
    it->second->set_notification_handler(nullptr);
    lua_pushboolean(L, 1);
    return;
  }
  lua_pushvalue(L, 2);
  const int ref = luaL_ref(L, LUA_REGISTRYINDEX);
  outbound_rpc_notif_refs_[cid] = ref;
  it->second->set_notification_handler(
      [this, ref](const std::string &method, const std::vector<jot_msgpack::Value> &params)
      {
        if (!lua_state)
          return;
        lua_State *S = static_cast<lua_State *>(lua_state);
        const int top = lua_gettop(S);
        lua_rawgeti(S, LUA_REGISTRYINDEX, ref);
        lua_pushlstring(S, method.data(), method.size());
        jot_msgpack::Value arr = jot_msgpack::Value::array(params);
        msgpack_to_lua(S, arr, 0);
        protected_call(S, 2, 0, "jot.rpc client notification callback error");
        lua_settop(S, top);
      });
  lua_pushboolean(L, 1);
}

void LuaAPI::rpc_client_close_from_lua(lua_State *L)
{
  const uint64_t cid = rpc_handle_id(L, 1);
  auto nr = outbound_rpc_notif_refs_.find(cid);
  if (nr != outbound_rpc_notif_refs_.end())
  {
    luaL_unref(L, LUA_REGISTRYINDEX, nr->second);
    outbound_rpc_notif_refs_.erase(nr);
  }
  auto it = outbound_rpc_clients_.find(cid);
  if (it != outbound_rpc_clients_.end())
  {
    if (it->second)
      it->second->close();
    outbound_rpc_clients_.erase(it);
    lua_pushboolean(L, 1);
    return;
  }
  lua_pushboolean(L, 0);
}

void LuaAPI::rpc_client_connected_from_lua(lua_State *L)
{
  const uint64_t cid = rpc_handle_id(L, 1);
  auto it = outbound_rpc_clients_.find(cid);
  const bool ok = (it != outbound_rpc_clients_.end() && it->second && it->second->is_connected());
  lua_pushboolean(L, ok ? 1 : 0);
}

bool LuaAPI::load_ui_kit_runtime(lua_State *L)
{
  const int top = lua_gettop(L);
  lua_getfield(L, LUA_REGISTRYINDEX, "_LOADED");
  const int loaded = lua_gettop(L);
  std::vector<std::pair<std::string, int>> previous_modules;
  for (const char *path : jot_lua::ui_kit_modules)
  {
    auto name = "jot_ui." + fs::path(path).stem().string();
    lua_getfield(L, loaded, name.c_str());
    previous_modules.emplace_back(std::move(name), luaL_ref(L, LUA_REGISTRYINDEX));
  }
  auto release = [&](auto &handlers)
  {
    for (const auto &handler : handlers)
      luaL_unref(L, LUA_REGISTRYINDEX, handler.second);
    handlers.clear();
  };
  std::map<std::string, int> candidate;
  auto load = [&](bool embedded_only)
  {
    loading_ui_handlers_ = &candidate;
    const bool ok = jot_lua::load_ui_kit_modules(L, embedded_only)
                    && load_bundled_lua_file(L, "features/ui.lua", "UI kit", embedded_only);
    loading_ui_handlers_ = nullptr;
    constexpr const char *required_surfaces[] = {
        "frame", "split_panes", "modal_key", "command_palette", "quick_pick", "save_prompt",
        "rename_prompt", "quit_prompt",
        "home_screen", "context_menu", "menu_dropdown", "winbar_menu", "search_panel", "settings",
        "telescope", "tree_sitter_status", "lsp_status", "viewport", "minimap", "tabs",
        "popup", "hover_popup", "lsp_completion", "lsp_signature",
        "status_line", "side_panel", "minibuffer", "image_view", "terminal_rows",
        "sidebar", "winbar",
        "bottom_panel", "floating_terminal", "terminal_sessions", "problems",
        "pane_border", "resize_guide", "menu_bar",
        "viewport_text", "viewport_selection", "fold_suffix", "which_key",
    };
    if (ok && std::all_of(std::begin(required_surfaces), std::end(required_surfaces),
                         [&](const char *name) { return candidate.count(name); }))
      return true;
    release(candidate);
    return false;
  };
  const bool loaded_kit = load(false) || (bundled_ui_handlers_.empty() && load(true));
  if (loaded_kit)
  {
    release(bundled_ui_handlers_);
    bundled_ui_handlers_.swap(candidate);
  }
  for (const auto &[name, ref] : previous_modules)
  {
    if (!loaded_kit)
    {
      if (ref == LUA_REFNIL)
        lua_pushnil(L);
      else
        lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
      lua_setfield(L, loaded, name.c_str());
    }
    luaL_unref(L, LUA_REGISTRYINDEX, ref);
  }
  lua_settop(L, top);
  if (!loaded_kit && !bundled_ui_handlers_.empty())
  {
    lua_getfield(L, LUA_REGISTRYINDEX, "_LOADED");
    lua_getfield(L, -1, "jot_ui.toast");
    if (lua_istable(L, -1))
    {
      lua_getfield(L, -1, "attach");
      if (lua_isfunction(L, -1))
        protected_call(L, 0, 0, "Lua UI toast setup failed");
    }
    lua_settop(L, top);
  }
  return loaded_kit || !bundled_ui_handlers_.empty();
}

bool LuaAPI::load_markdown_runtime(lua_State *L)
{
  // The markdown preview feature is a module tree (features/markdown/*.lua):
  // pre-load each module into package.loaded["jot_md.*"], then run init.lua - // the only file that
  // executes, registering commands, autocmds and keymaps.
  static const char *kModules[] = {
      "features/markdown/config.lua",
      "features/markdown/inline.lua",
      "features/markdown/toc.lua",
      "features/markdown/block.lua",
      "features/markdown/assets.lua",
      "features/markdown/template.lua",
      "features/markdown/render.lua",
      "features/markdown/browser.lua",
      "features/markdown/sync.lua",
      "features/markdown/session.lua",
  };
  for (const char *rel : kModules)
  {
    if (!jot_lua::load_bundled_lua_module(L, rel, "jot_md"))
    {
      return false;
    }
  }
  return load_bundled_lua_file(L, "features/markdown/init.lua", "Markdown preview");
}

bool LuaAPI::load_html_runtime(lua_State *L)
{
  // The HTML preview shares the markdown preview's transport and browser
  // launcher (package.loaded["jot_md.browser"], loaded by
  // load_markdown_runtime, which api_bindings.cpp calls first), so only its own
  // two modules are loaded here before init.lua runs the registrations.
  static const char *kModules[] = {
      "features/html/config.lua",
      "features/html/preview.lua",
  };
  for (const char *rel : kModules)
  {
    if (!jot_lua::load_bundled_lua_module(L, rel, "jot_html"))
    {
      return false;
    }
  }
  return load_bundled_lua_file(L, "features/html/init.lua", "HTML preview");
}

bool LuaAPI::load_snippet_runtime(lua_State *L)
{
  // The snippet engine is a module tree (features/snippet/*.lua): pre-load each
  // module into package.loaded["jot_snip.*"] in dependency order, then run
  // init.lua - the only file that executes, registering commands, keymaps and
  // the LSP snippet hook.
  static const char *kModules[] = {
      "features/snippet/config.lua",
      "features/snippet/doc.lua",
      "features/snippet/env.lua",
      "features/snippet/nodes.lua",
      "features/snippet/parser.lua",
      "features/snippet/store.lua",
      "features/snippet/json.lua",
      "features/snippet/session.lua",
      "features/snippet/expand.lua",
      "features/snippet/loaders.lua",
      "features/snippet/keymaps.lua",
      "features/snippet/lsp.lua",
  };
  for (const char *rel : kModules)
  {
    if (!jot_lua::load_bundled_lua_module(L, rel, "jot_snip"))
    {
      return false;
    }
  }
  return load_bundled_lua_file(L, "features/snippet/init.lua", "Snippets");
}

bool LuaAPI::load_bible_runtime(lua_State *L)
{
  // The Bible reader's reference policy (features/bible/*.lua): a module tree
  // loaded into package.loaded["jot_bible.*"], then init.lua registers it with
  // jot.policy so the native reference parser falls back to it. Nothing here
  // fetches anything -- the transport stays in C++ (extras/bible_client.cpp).
  if (!jot_lua::load_bundled_lua_module(L, "features/bible/reference.lua", "jot_bible"))
  {
    return false;
  }
  return load_bundled_lua_file(L, "features/bible/init.lua", "Bible");
}

bool LuaAPI::load_comments_runtime(lua_State *L)
{
  // The comment markers each file type gets (features/comments/*.lua): the table
  // `Ctrl+/` reads through jot.policy. The toggle itself is native
  // (text/commenting.h, text/lines.cpp) and keeps its own table as the fallback.
  if (!jot_lua::load_bundled_lua_module(L, "features/comments/styles.lua", "jot_comments"))
  {
    return false;
  }
  return load_bundled_lua_file(L, "features/comments/init.lua", "Comments");
}

bool LuaAPI::load_settings_runtime(lua_State *L)
{
  // The settings menu's catalog (features/settings/*.lua): labels, row types,
  // enum choices and int ranges, registered with jot.policy so the menu asks
  // Lua first. Nothing here touches the menu itself -- the rows, the search bar
  // and the editing stay native (surfaces/settings.cpp).
  if (!jot_lua::load_bundled_lua_module(L, "features/settings/catalog.lua", "jot_settings"))
  {
    return false;
  }
  return load_bundled_lua_file(L, "features/settings/init.lua", "Settings");
}

bool LuaAPI::load_leetcode_runtime(lua_State *L)
{
  static const char *kModules[] = {
      "features/leetcode/json.lua",
      "features/leetcode/config.lua",
      "features/leetcode/cache.lua",
      "features/leetcode/client.lua",
      "features/leetcode/solution.lua",
      "features/leetcode/panel.lua",
      "features/leetcode/ui.lua",
  };
  for (const char *rel : kModules)
  {
    if (!jot_lua::load_bundled_lua_module(L, rel, "jot_lc"))
      return false;
  }
  return jot_lua::load_bundled_lua_file(L, "features/leetcode/init.lua", "LeetCode");
}

bool LuaAPI::load_ai_runtime(lua_State *L)
{
  // The AI assistant is a module tree (features/ai/*.lua) like the snippet
  // engine: pre-load each module into package.loaded["jot_ai.*"], then run
  // init.lua - the only file that executes, registering the commands, the
  // keymap family and the jot.ai surface.
  static const char *kModules[] = {
      "features/ai/config.lua",
      "features/ai/json.lua",
      "features/ai/http.lua",
      "features/ai/context.lua",
      "features/ai/chat.lua",
      "features/ai/inline.lua",
  };
  for (const char *rel : kModules)
  {
    if (!jot_lua::load_bundled_lua_module(L, rel, "jot_ai"))
    {
      return false;
    }
  }
  return load_bundled_lua_file(L, "features/ai/init.lua", "AI assistant");
}

// Recursively converts one native FileNode (and its children) into a Lua
// table - the exact tree the explorer sidebar renders.
