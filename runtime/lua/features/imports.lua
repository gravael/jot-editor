-- File-under-cursor opener & import sorter (features/imports.lua):
-- Space f d / :OpenUnderCursor opens the path, #include, import, or require
-- target on the cursor line; Space c Shift+I / :SortImports sorts the import block.

local fs = require("jot.lib.fs")

local function file_exists(path)
  if type(path) ~= "string" or path == "" then return false end
  local f = io.open(path, "r")
  if f then f:close(); return true end
  return false
end

local function workspace_root(cur_file)
  local ok, ws = pcall(jot.workspace.path)
  if ok and type(ws) == "string" and ws ~= "" and ws ~= "." and fs.is_absolute(ws) then
    return fs.normalize(ws)
  end
  local p = fs.parent(cur_file or "")
  return (p and p ~= "") and fs.normalize(p) or (os.getenv("PWD") or ".")
end

local function extract_target(line, col)
  if type(line) ~= "string" or line == "" then return nil end
  -- #include "foo/bar.h" or #include <foo/bar.h>
  local inc = line:match('#include%s*["<]([^">]+)[">]')
  if inc then return inc, "include" end
  -- Zig @import("path.zig")
  local zig = line:match('@import%s*%(%s*"([^"]+)"%s*%)')
  if zig then return zig, "path" end
  -- Ruby require_relative "path"
  local rb = line:match('require_relative%s*%(?%s*["\']([^"\']+)["\']')
  if rb then return rb .. ".rb", "path" end
  -- Lua require("a.b.c") or require 'a.b.c'
  local req = line:match('require%s*%(?%s*["\']([^"\']+)["\']%s*%)?')
  if req then return req, "lua" end
  -- JS/TS import ... from "path"
  local imp = line:match('from%s+["\']([^"\']+)["\']')
  if imp then return imp, "js" end
  -- Python from a.b import c
  local py = line:match('^%s*from%s+([%w_%.]+)%s+import')
  if py then return py, "py" end
  -- Generic quoted path or path token under cursor.
  local quoted = line:match('["\']([^"\'%s]+/[%w_%.%-%/]+)["\']')
    or line:match('["\']([%w_%-]+%.[%w]+)["\']')
  if quoted then return quoted, "path" end
  local pos = 1
  while true do
    local s, e = line:find("[%w_%-%./]+%.[%w]+", pos)
    if not s then break end
    local tok = line:sub(s, e)
    if col and col >= s and col <= e then return tok, "path" end
    pos = e + 1
  end
  return line:match("([%w_%-%./]+%.[%w]+)"), "path"
end

local function resolve_target(raw, kind, cur_file)
  local dir = fs.parent(cur_file or "") or "."
  local root = workspace_root(cur_file)
  local cands = {}
  local function add(p) cands[#cands + 1] = p end

  if kind == "lua" then
    local rel = raw:gsub("%.", "/") .. ".lua"
    add(fs.join(dir, rel))
    add(fs.join(root, rel))
    add(fs.join(fs.join(root, "runtime/lua"), rel))
    add(fs.join(fs.join(root, "lua"), rel))
  elseif kind == "py" then
    local rel = raw:gsub("%.", "/") .. ".py"
    add(fs.join(dir, rel))
    add(fs.join(root, rel))
    add(fs.join(fs.join(root, "src"), rel))
  elseif kind == "js" then
    local bases = { fs.join(dir, raw), fs.join(root, raw), fs.join(fs.join(root, "src"), raw) }
    for _, b in ipairs(bases) do
      add(b)
      for _, ext in ipairs({ ".ts", ".tsx", ".js", ".jsx", "/index.ts", "/index.js" }) do
        add(b .. ext)
      end
    end
  else
    if fs.is_absolute(raw) then add(raw) end
    add(fs.join(dir, raw))
    add(fs.join(root, raw))
    add(fs.join(fs.join(root, "src"), raw))
    add(fs.join(fs.join(root, "include"), raw))
  end

  for _, p in ipairs(cands) do
    local norm = fs.normalize(p)
    if file_exists(norm) then
      return norm
    end
  end
  return nil
end

local function open_under_cursor()
  local buf = jot.buffer.current()
  if not buf then return false end
  local row, col = jot.buffer.cursor()
  local line = jot.buffer.get_line(row or 1, buf) or ""
  local raw, kind = extract_target(line, col)
  if not raw then
    jot.notify("OpenUnderCursor: no file path or import on line")
    return false
  end
  local resolved = resolve_target(raw, kind, jot.buffer.current_file() or "")
  if not resolved then
    jot.notify("OpenUnderCursor: could not locate " .. raw)
    return false
  end
  jot.file.open(resolved)
  pcall(jot.editor.request_redraw)
  return true
end

local function is_import_line(line)
  if type(line) ~= "string" then return false end
  return line:match("^%s*#include%s+") ~= nil
    or line:match("^%s*import%s+") ~= nil
    or line:match("^%s*from%s+[%w_%.]+%s+import%s+") ~= nil
    or line:match("^%s*use%s+[%w_:\\]+") ~= nil
    or line:match("^%s*using%s+[%w_%.]+") ~= nil
    or line:match("^%s*open%s+[%u][%w_%.]*") ~= nil
    or line:match("^%s*alias%s+[%u][%w_%.]*") ~= nil
    or line:match("^%s*require_relative%s+") ~= nil
    or line:match("^%s*require%s+[\"']") ~= nil
    or line:match("^%s*require_once%s+") ~= nil
    or line:match("^%s*const%s+[%w_]+%s*=%s*@import%s*%(") ~= nil
    or line:match("^%s*local%s+[%w_]+%s*=%s*require%s*%(") ~= nil
end

local function sort_imports()
  local buf = jot.buffer.current()
  if not buf then return false end
  local total = jot.buffer.line_count(buf)
  local row = select(1, jot.buffer.cursor()) or 1
  local anchor = nil
  if is_import_line(jot.buffer.get_line(row, buf)) then
    anchor = row
  else
    for r = 1, math.min(total, 60) do
      if is_import_line(jot.buffer.get_line(r, buf)) then
        anchor = r
        break
      end
    end
  end
  if not anchor then
    jot.notify("SortImports: no import/include block found")
    return false
  end
  local s = anchor
  while s > 1 and is_import_line(jot.buffer.get_line(s - 1, buf)) do s = s - 1 end
  local e = anchor
  while e < total and is_import_line(jot.buffer.get_line(e + 1, buf)) do e = e + 1 end
  if e <= s then
    jot.notify("SortImports: block already sorted")
    return true
  end
  local block = {}
  for r = s, e do
    block[#block + 1] = jot.buffer.get_line(r, buf) or ""
  end
  table.sort(block, function(a, b) return a:lower() < b:lower() end)
  jot.buffer.set_lines(s, e, block, buf)
  jot.notify(string.format("Sorted %d import lines", #block))
  return true
end

jot.command("OpenUnderCursor", open_under_cursor, "Open file, #include, import, or require on cursor line")
jot.command("SortImports", sort_imports, "Sort contiguous import/include block")

jot.keymap.set("n", "Space f d", open_under_cursor, "Open file under cursor")
jot.keymap.set("n", "Space c Shift+I", sort_imports, "Sort imports")

jot.imports = {
  open_under_cursor = open_under_cursor,
  sort = sort_imports,
}

return jot.imports
