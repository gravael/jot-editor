-- External file auto-reload (features/auto_reload.lua): watches open files
-- via jot.file.watch and reloads unmodified buffers when changed on disk.

local fs = require("jot.lib.fs")

local enabled = true
local safe_env = os.getenv("JOT_SAFE_MODE")
if safe_env and safe_env ~= "" and safe_env ~= "0" then
  enabled = false
end

local watchers = {} -- path -> watch_id
local pending = {}  -- path -> true (debounced)

local function is_enabled()
  if not enabled then
    return false
  end
  local ok, v = pcall(jot.config.get_bool, "auto_reload", true)
  if ok and v == false then
    return false
  end
  return true
end

local function reload_if_clean(path)
  if not is_enabled() or type(path) ~= "string" or path == "" then
    return false
  end
  local list = jot.buffer.list() or {}
  local entry = nil
  for _, b in ipairs(list) do
    if b.path == path then
      entry = b
      break
    end
  end
  if not entry or entry.modified then
    return false
  end
  local ok_disk, disk_text = pcall(jot.file.read, path)
  if not ok_disk or type(disk_text) ~= "string" then
    return false
  end
  local cur_text = jot.buffer.text(entry.index)
  if type(cur_text) ~= "string" then
    return false
  end
  local norm_disk = disk_text:gsub("\r\n", "\n"):gsub("\n$", "")
  local norm_cur = cur_text:gsub("\r\n", "\n"):gsub("\n$", "")
  if norm_disk == norm_cur then
    return false
  end
  local ok_reload = jot.buffer.reload(entry.index)
  if ok_reload then
    jot.notify("Reloaded " .. fs.name(path) .. " (changed on disk)")
    return true
  end
  return false
end

local function schedule_check(path)
  if not is_enabled() or type(path) ~= "string" or path == "" or pending[path] then
    return
  end
  pending[path] = true
  if jot.timer and type(jot.timer.set_timeout) == "function" then
    jot.timer.set_timeout(80, function()
      pending[path] = nil
      reload_if_clean(path)
    end)
  else
    pending[path] = nil
    reload_if_clean(path)
  end
end

local function ensure_watch(path)
  if not is_enabled() or type(path) ~= "string" or path == "" or watchers[path] then
    return
  end
  if not jot.file or type(jot.file.watch) ~= "function" then
    return
  end
  local wid = jot.file.watch(path, function()
    schedule_check(path)
  end)
  if wid then
    watchers[path] = wid
  end
end

local function check_all_buffers()
  if not is_enabled() then return end
  local list = jot.buffer.list() or {}
  for _, b in ipairs(list) do
    if type(b.path) == "string" and b.path ~= "" then
      ensure_watch(b.path)
      reload_if_clean(b.path)
    end
  end
end

local function toggle()
  enabled = not enabled
  if enabled then
    check_all_buffers()
  else
    for path, wid in pairs(watchers) do
      pcall(jot.file.unwatch, wid)
      watchers[path] = nil
    end
  end
  jot.notify("AutoReload: " .. (enabled and "on" or "off"))
end

jot.autocmd("BufEnter", function()
  local path = jot.buffer.current_file()
  if type(path) == "string" and path ~= "" then
    ensure_watch(path)
    schedule_check(path)
  end
end)

jot.autocmd("FocusGained", function()
  check_all_buffers()
end)

jot.command("AutoReload", toggle, "Toggle automatic reload on external file change")
jot.command("AutoReloadCheck", check_all_buffers, "Check open buffers for external disk changes")
jot.keymap.set("n", "Space u r", toggle, "Toggle auto-reload")

jot.auto_reload = {
  toggle = toggle,
  check = check_all_buffers,
}

return jot.auto_reload
