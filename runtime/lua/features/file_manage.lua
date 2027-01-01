-- File management commands (features/file_manage.lua): rename current file
-- on disk, delete current file, and mark scripts executable.

local fs = require("jot.lib.fs")

local function shell_quote(s)
  return "'" .. tostring(s):gsub("'", "'\\''") .. "'"
end

local function rename_file(new_name)
  local old_path = jot.buffer.current_file()
  if type(old_path) ~= "string" or old_path == "" then
    jot.notify("RenameFile: buffer has no file path")
    return false
  end
  if type(new_name) ~= "string" or not new_name:match("%S") then
    jot.notify("RenameFile: usage :RenameFile <new_name>")
    return false
  end
  local trimmed = new_name:match("^%s*(.-)%s*$")
  local dir = fs.parent(old_path) or "."
  local dst = fs.is_absolute(trimmed) and trimmed or fs.join(dir, trimmed)
  if fs.normalize(dst) == fs.normalize(old_path) then
    jot.notify("RenameFile: same path")
    return false
  end

  local old_buf = jot.buffer.current()
  local row, col = jot.buffer.cursor()
  -- Save buffer edits before renaming so no in-memory changes are lost.
  pcall(jot.file.save)
  local dst_dir = fs.parent(dst)
  if dst_dir and dst_dir ~= "" then
    pcall(jot.file.mkdir, dst_dir)
  end
  local ok, err = os.rename(old_path, dst)
  if not ok then
    jot.notify("RenameFile failed: " .. tostring(err))
    return false
  end
  jot.file.open(dst)
  if old_buf then
    pcall(jot.file.close, old_buf)
  end
  if row then
    pcall(jot.cursor.set, row, col or 1)
  end
  jot.notify("Renamed to " .. fs.name(dst))
  return true
end

local function delete_file()
  local path = jot.buffer.current_file()
  if type(path) ~= "string" or path == "" then
    jot.notify("DeleteFile: buffer has no file path")
    return false
  end
  local buf = jot.buffer.current()
  local ok = jot.file.remove(path)
  if not ok then
    jot.notify("DeleteFile: failed to remove " .. fs.name(path))
    return false
  end
  if buf then
    pcall(jot.file.close, buf)
  end
  jot.notify("Deleted " .. fs.name(path))
  return true
end

local function chmod_exec()
  local path = jot.buffer.current_file()
  if type(path) ~= "string" or path == "" then
    jot.notify("ChmodExec: buffer has no file path")
    return false
  end
  local dir = fs.parent(path) or "."
  jot.job.capture("chmod +x " .. shell_quote(path), dir, function(res)
    if res and res.ok then
      jot.notify("Marked executable: " .. fs.name(path))
    else
      jot.notify("ChmodExec failed")
    end
  end)
  return true
end

jot.command("RenameFile", rename_file, "Rename current file on disk and switch buffer")
jot.command("DeleteFile", delete_file, "Delete current file on disk and close buffer")
jot.command("ChmodExec", chmod_exec, "Mark current file executable (chmod +x)")

jot.file_manage = {
  rename = rename_file,
  delete = delete_file,
  chmod_exec = chmod_exec,
}

return jot.file_manage
