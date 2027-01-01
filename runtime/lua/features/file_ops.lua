-- File & path operations (features/file_ops.lua): copy relative/absolute path
-- or path:line to clipboard, and duplicate the current file on disk.

local fs = require("jot.lib.fs")

local function relative_path(path)
  local ok, ws = pcall(jot.workspace.path)
  if ok and type(ws) == "string" and ws ~= "" and ws ~= "." and fs.is_absolute(ws) then
    local norm_ws = fs.normalize(ws)
    local prefix = norm_ws:sub(-1) == "/" and norm_ws or (norm_ws .. "/")
    local norm_p = fs.normalize(path)
    if norm_p:sub(1, #prefix) == prefix then
      return norm_p:sub(#prefix + 1)
    end
  end
  return fs.name(path)
end

local function copy_path(mode)
  local path = jot.buffer.current_file()
  if type(path) ~= "string" or path == "" then
    jot.notify("FileOps: buffer has no file path")
    return false
  end
  local out
  if mode == "abs" then
    out = fs.normalize(path)
  elseif mode == "line" then
    local row = select(1, jot.buffer.cursor()) or 1
    out = relative_path(path) .. ":" .. tostring(row)
  else
    out = relative_path(path)
  end
  if jot.clipboard and type(jot.clipboard.set) == "function" then
    pcall(jot.clipboard.set, out)
  end
  jot.notify("Copied: " .. out)
  return out
end

local function file_exists(path)
  local f = io.open(path, "r")
  if f then f:close(); return true end
  return false
end

local function duplicate_file(new_name)
  local path = jot.buffer.current_file()
  if type(path) ~= "string" or path == "" then
    jot.notify("DuplicateFile: buffer has no file path")
    return false
  end
  local dir = fs.parent(path) or "."
  local dst
  if type(new_name) == "string" and new_name:match("%S") then
    local trimmed = new_name:match("^%s*(.-)%s*$")
    dst = fs.is_absolute(trimmed) and trimmed or fs.join(dir, trimmed)
  else
    local name = fs.name(path)
    local stem, ext = name:match("^(.+)%.([^%.]+)$")
    local idx = 1
    while true do
      local suffix = idx == 1 and "_copy" or ("_copy" .. tostring(idx))
      local cand = stem and (stem .. suffix .. "." .. ext) or (name .. suffix)
      dst = fs.join(dir, cand)
      if not file_exists(dst) then break end
      idx = idx + 1
    end
  end

  local content = jot.buffer.text()
  if type(content) ~= "string" then
    local ok, raw = pcall(jot.file.read, path)
    content = ok and raw or ""
  else
    content = content .. "\n"
  end
  local wrote = pcall(jot.file.write, dst, content)
  if not wrote then
    jot.notify("DuplicateFile: failed to write " .. dst)
    return false
  end
  jot.file.open(dst)
  jot.notify("Duplicated to " .. fs.name(dst))
  return dst
end

jot.command("CopyRelPath", function() copy_path("rel") end, "Copy workspace-relative file path")
jot.command("CopyAbsPath", function() copy_path("abs") end, "Copy absolute file path")
jot.command("CopyPathLine", function() copy_path("line") end, "Copy relative path:line reference")
jot.command("DuplicateFile", duplicate_file, "Duplicate current file to a copy and open it")

jot.keymap.set("n", "Space b y", function() copy_path("rel") end, "Copy relative path")
jot.keymap.set("n", "Space b Shift+Y", function() copy_path("abs") end, "Copy absolute path")
jot.keymap.set("n", "Space b Shift+L", function() copy_path("line") end, "Copy path:line")
jot.keymap.set("n", "Space b c", function() duplicate_file("") end, "Duplicate file")

jot.file_ops = {
  copy_rel = function() return copy_path("rel") end,
  copy_abs = function() return copy_path("abs") end,
  copy_line = function() return copy_path("line") end,
  duplicate = duplicate_file,
}

return jot.file_ops
