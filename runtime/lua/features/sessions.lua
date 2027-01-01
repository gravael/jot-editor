-- Workspace sessions (features/sessions.lua): saves and restores open buffers
-- and per-file cursor positions per workspace directory.

local fs = require("jot.lib.fs")
local json = require("jot.lib.json")

local STORE_VERSION = 1
local safe_env = os.getenv("JOT_SAFE_MODE")
local safe_mode = safe_env ~= nil and safe_env ~= "" and safe_env ~= "0"

local cursors = {}
local pending_restore = {}
local restoring = false
local restored_roots = {}

local function sessions_dir()
  local sep = package.config:sub(1, 1)
  local override = os.getenv("JOT_CACHE_HOME")
  if override and override ~= "" then
    return override .. sep .. "sessions"
  end
  if sep == "\\" then
    local base = os.getenv("LOCALAPPDATA")
    if not base or base == "" then base = os.getenv("APPDATA") end
    return (base or ".") .. "\\jot\\sessions"
  end
  local xdg = os.getenv("XDG_CACHE_HOME")
  if xdg and xdg ~= "" then
    return xdg .. "/jot/sessions"
  end
  return (os.getenv("HOME") or ".") .. "/.cache/jot/sessions"
end

local function hash_key(str)
  local h = 5381
  for i = 1, #str do
    h = (h * 33 + str:byte(i)) % 4294967296
  end
  return string.format("%08x", h)
end

local function workspace_root()
  local ok, ws = pcall(jot.workspace.path)
  if ok and type(ws) == "string" and ws ~= "" and ws ~= "." and fs.is_absolute(ws) then
    return fs.normalize(ws)
  end
  local ok2, file = pcall(jot.buffer.current_file)
  if ok2 and type(file) == "string" and file ~= "" and fs.is_absolute(file) then
    local parent = fs.parent(file)
    if type(parent) == "string" and parent ~= "" and parent ~= "." then
      return fs.normalize(parent)
    end
  end
  local pwd = os.getenv("PWD")
  if type(pwd) == "string" and pwd ~= "" and fs.is_absolute(pwd) then
    return fs.normalize(pwd)
  end
  if ok and type(ws) == "string" and ws ~= "" then
    return fs.normalize(ws)
  end
  return ""
end

local function session_file(root)
  if type(root) ~= "string" or root == "" then
    return nil
  end
  return fs.join(sessions_dir(), hash_key(root) .. ".json")
end

local function file_exists(path)
  if type(path) ~= "string" or path == "" then
    return false
  end
  local f = io.open(path, "r")
  if f then
    f:close()
    return true
  end
  return false
end

local function track_cursor()
  local ok, path = pcall(jot.buffer.current_file)
  if not ok or type(path) ~= "string" or path == "" then
    return
  end
  local line, col = jot.buffer.cursor()
  if type(line) == "number" and line >= 1 then
    cursors[path] = { line = line, col = type(col) == "number" and col >= 1 and col or 1 }
  end
end

local function save_session(silent)
  local root = workspace_root()
  local dst = session_file(root)
  if not dst then
    if not silent then
      jot.notify("Session: no active workspace")
    end
    return false
  end
  track_cursor()
  local ok, list = pcall(jot.buffer.list)
  if not ok or type(list) ~= "table" then
    return false
  end
  local files = {}
  local seen = {}
  local active = ""
  for _, entry in ipairs(list) do
    local p = entry.path
    if type(p) == "string" and p ~= "" and not seen[p] then
      seen[p] = true
      local pos = cursors[p] or { line = 1, col = 1 }
      files[#files + 1] = { path = p, line = pos.line, col = pos.col }
      if entry.active then
        active = p
      end
    end
  end
  if #files == 0 then
    if not silent then
      jot.notify("Session: no named buffers to save")
    end
    return false
  end
  if active == "" then
    active = files[1].path
  end
  local layout = nil
  if jot.pane and type(jot.pane.snapshot) == "function" then
    local snap_ok, snap = pcall(jot.pane.snapshot)
    if snap_ok and type(snap) == "table" then
      layout = snap
    end
  end
  local payload = {
    version = STORE_VERSION,
    workspace = root,
    updated_at = os.time(),
    active = active,
    files = files,
    layout = layout,
  }
  pcall(jot.file.mkdir, sessions_dir())
  local encoded_ok, encoded = pcall(json.encode, payload)
  if not encoded_ok or type(encoded) ~= "string" then
    return false
  end
  local wrote = pcall(jot.file.write, dst, encoded)
  if wrote and not silent then
    jot.notify(string.format("Session saved (%d file%s)", #files, #files == 1 and "" or "s"))
  end
  return wrote
end

local function read_session(path)
  if not path then
    return nil
  end
  local ok, raw = pcall(jot.file.read, path)
  if not ok or type(raw) ~= "string" or raw == "" then
    return nil
  end
  local dec_ok, data = pcall(json.decode, raw)
  if not dec_ok or type(data) ~= "table" or type(data.files) ~= "table" then
    return nil
  end
  return data
end

local function apply_pending_cursor(path)
  if type(path) ~= "string" or path == "" then
    return
  end
  local pos = pending_restore[path]
  if not pos then
    return
  end
  local cur = ""
  pcall(function() cur = jot.buffer.current_file() or "" end)
  if cur == path then
    pending_restore[path] = nil
    pcall(jot.cursor.set, pos.line or 1, pos.col or 1)
    cursors[path] = { line = pos.line or 1, col = pos.col or 1 }
  end
end

local function restore_session(root_override, silent)
  local root = (type(root_override) == "string" and root_override ~= "") and root_override or workspace_root()
  local data = read_session(session_file(root))
  if not data or #data.files == 0 then
    if not silent then
      jot.notify("Session: none saved for this workspace")
    end
    return false
  end

  local valid = {}
  for _, item in ipairs(data.files) do
    if type(item) == "table" and file_exists(item.path) then
      valid[#valid + 1] = item
    end
  end
  if #valid == 0 then
    if not silent then
      jot.notify("Session: saved files no longer exist")
    end
    return false
  end

  restoring = true
  pending_restore = {}
  local target = (type(data.active) == "string" and file_exists(data.active)) and data.active or valid[1].path
  for _, item in ipairs(valid) do
    pending_restore[item.path] = { line = item.line or 1, col = item.col or 1 }
    if item.path ~= target then
      pcall(jot.file.open, item.path)
      apply_pending_cursor(item.path)
    end
  end
  pcall(jot.file.open, target)
  apply_pending_cursor(target)
  local active_pos = nil
  for _, item in ipairs(valid) do
    if item.path == target then
      active_pos = item
      break
    end
  end
  local has_split_layout = type(data.layout) == "table" and data.layout.type == "split"
  if has_split_layout and jot.pane and type(jot.pane.restore) == "function" then
    pcall(jot.pane.restore, data.layout)
  elseif active_pos then
    pcall(jot.cursor.set, active_pos.line or 1, active_pos.col or 1)
    cursors[target] = { line = active_pos.line or 1, col = active_pos.col or 1 }
    pending_restore[target] = nil
  end
  -- If file open completed asynchronously, re-apply cursor on next tick too.
  if active_pos and not has_split_layout and jot.timer and type(jot.timer.set_timeout) == "function" then
    local target_line = active_pos.line or 1
    local target_col = active_pos.col or 1
    pcall(jot.timer.set_timeout, 80, function()
      local cur = ""
      pcall(function() cur = jot.buffer.current_file() or "" end)
      if cur == target then
        pcall(jot.cursor.set, target_line, target_col)
      end
    end)
  end
  restoring = false
  pcall(jot.editor.request_redraw)
  if not silent then
    jot.notify(string.format("Session restored (%d file%s)", #valid, #valid == 1 and "" or "s"))
  end
  return true
end

local function delete_session(silent)
  local dst = session_file(workspace_root())
  if not dst or not file_exists(dst) then
    if not silent then
      jot.notify("Session: nothing to delete")
    end
    return false
  end
  local ok = pcall(jot.file.remove, dst)
  if ok and not silent then
    jot.notify("Session deleted")
  end
  return ok
end

local function list_sessions()
  local dir = sessions_dir()
  local ok, names = pcall(jot.file.list, dir)
  if not ok or type(names) ~= "table" or #names == 0 then
    jot.notify("No saved sessions")
    return
  end
  local items = {}
  for _, name in ipairs(names) do
    if type(name) == "string" and name:sub(-5) == ".json" then
      local data = read_session(fs.join(dir, name))
      if data and type(data.workspace) == "string" and data.workspace ~= "" then
        items[#items + 1] = {
          label = fs.name(data.workspace),
          detail = string.format("%d file%s  %s", #data.files, #data.files == 1 and "" or "s", data.workspace),
          value = data.workspace,
          updated_at = tonumber(data.updated_at) or 0,
        }
      end
    end
  end
  if #items == 0 then
    jot.notify("No saved sessions")
    return
  end
  table.sort(items, function(a, b) return a.updated_at > b.updated_at end)
  jot.show_picker("Sessions", function()
    return items
  end, function(ws)
    if type(ws) == "string" and ws ~= "" then
      restore_session(ws, false)
    end
  end)
end

local function is_empty_placeholder()
  local ok, path = pcall(jot.buffer.current_file)
  if ok and type(path) == "string" and path ~= "" then
    return false
  end
  local first = jot.buffer.get_line(1)
  local second = jot.buffer.get_line(2)
  return (first == nil or first == "") and second == nil
end

local function maybe_auto_restore(ev)
  if safe_mode or restoring then
    return
  end
  local ok, auto_on = pcall(jot.config.get_bool, "session_auto_restore", true)
  if ok and auto_on == false then
    return
  end
  local root = (type(ev) == "table" and type(ev.filepath) == "string" and ev.filepath ~= "")
    and fs.normalize(ev.filepath) or workspace_root()
  if root == "" or restored_roots[root] then
    return
  end
  if not is_empty_placeholder() then
    restored_roots[root] = true
    return
  end
  restored_roots[root] = true
  restore_session(root, true)
end

jot.autocmd("CursorMoved", function()
  if not restoring then
    track_cursor()
  end
end)

jot.autocmd("BufLeave", function()
  if not restoring then
    track_cursor()
  end
end)

jot.autocmd("BufEnter", function()
  if not restoring then
    track_cursor()
  end
end)

jot.autocmd("BufOpen", function(ev)
  local path = type(ev) == "table" and ev.filepath or ""
  if path ~= "" and pending_restore[path] then
    apply_pending_cursor(path)
  elseif not restoring then
    track_cursor()
  end
end)

jot.autocmd("BufSave", function()
  track_cursor()
  if not safe_mode and not restoring then
    save_session(true)
  end
end)

jot.autocmd("Shutdown", function()
  if not safe_mode then
    save_session(true)
  end
end)

jot.autocmd("EditorEnter", maybe_auto_restore)
jot.autocmd("WorkspaceEnter", maybe_auto_restore)

jot.command("SessionSave", function() save_session(false) end, "Save current workspace session")
jot.command("SessionRestore", function() restore_session(nil, false) end, "Restore workspace session")
jot.command("SessionList", list_sessions, "List and restore saved workspace sessions")
jot.command("SessionDelete", function() delete_session(false) end, "Delete saved session for this workspace")

jot.keymap.set("n", "Space q", "", "Session")
jot.keymap.set("n", "Space q s", function() save_session(false) end, "Session: save")
jot.keymap.set("n", "Space q r", function() restore_session(nil, false) end, "Session: restore")
jot.keymap.set("n", "Space q l", list_sessions, "Session: list")
jot.keymap.set("n", "Space q d", function() delete_session(false) end, "Session: delete")

jot.sessions = {
  save = save_session,
  restore = restore_session,
  delete = delete_session,
  list = list_sessions,
  dir = sessions_dir,
}

return jot.sessions
