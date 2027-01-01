-- Language-aware debug print inserter & cleaner (features/debug_print.lua):
-- inserts a tagged log statement for the variable under cursor (Space r l /
-- Space r Shift+L) and deletes all tagged debug logs in one key (Space r d).

local fs = require("jot.lib.fs")

local TAG = "DEBUGPRINT"

local function is_ident_byte(b)
  if not b then return false end
  return (b >= 65 and b <= 90) or (b >= 97 and b <= 122)
    or (b >= 48 and b <= 57) or b == 95 or b == 46 -- include '.' for obj.field
end

local function symbol_at_cursor(buf, row, col)
  local sel = jot.buffer.get_selection()
  if type(sel) == "string" and sel ~= "" and not sel:find("\n", 1, true) then
    return sel:match("^%s*(.-)%s*$")
  end
  local line = jot.buffer.get_line(row, buf) or ""
  if #line == 0 then return nil end
  local c = math.max(1, math.min(#line, col))
  if not is_ident_byte(line:byte(c)) and c > 1 and is_ident_byte(line:byte(c - 1)) then
    c = c - 1
  end
  if not is_ident_byte(line:byte(c)) then
    return nil
  end
  local s, e = c, c
  while s > 1 and is_ident_byte(line:byte(s - 1)) do s = s - 1 end
  while e < #line and is_ident_byte(line:byte(e + 1)) do e = e + 1 end
  local tok = line:sub(s, e):gsub("^%.+", ""):gsub("%.+$", "")
  return tok ~= "" and tok or nil
end

local function build_log(ft, file_label, row, var)
  local prefix = string.format("[%s:%d %s]", file_label, row, TAG)
  ft = (ft or ""):gsub("^%.", ""):lower()
  if ft == "py" or ft == "python" then
    return string.format('print(f"%s %s = {%s!r}")', prefix, var, var)
  elseif ft == "js" or ft == "jsx" or ft == "ts" or ft == "tsx" or ft == "mjs" or ft == "cjs"
      or ft == "javascript" or ft == "typescript" then
    return string.format('console.log("%s %s =", %s);', prefix, var, var)
  elseif ft == "cpp" or ft == "cc" or ft == "cxx" or ft == "hpp" or ft == "h" then
    return string.format('std::cerr << "%s %s = " << (%s) << "\\n";', prefix, var, var)
  elseif ft == "c" then
    return string.format('fprintf(stderr, "%s %s = %%d\\n", %s);', prefix, var, var)
  elseif ft == "rs" or ft == "rust" then
    return string.format('eprintln!("%s %s = {:?}", &%s);', prefix, var, var)
  elseif ft == "go" then
    return string.format('fmt.Printf("%s %s = %%#v\\n", %s)', prefix, var, var)
  elseif ft == "lua" then
    return string.format('print("%s %s =", %s)', prefix, var, var)
  elseif ft == "sh" or ft == "bash" or ft == "zsh" then
    return string.format('echo "%s %s=$%s" >&2', prefix, var, var)
  elseif ft == "rb" or ft == "ruby" then
    return string.format('warn "%s %s = #{%s.inspect}"', prefix, var, var)
  elseif ft == "java" then
    return string.format('System.err.println("%s %s = " + (%s));', prefix, var, var)
  end
  return string.format('print("%s %s =", %s)', prefix, var, var)
end

local function insert_debug_print(above)
  local buf = jot.buffer.current()
  if not buf then return false end
  local row, col = jot.buffer.cursor()
  row = row or 1
  col = col or 1
  local var = symbol_at_cursor(buf, row, col)
  if not var then
    jot.notify("DebugPrint: put cursor on a variable or select an expression")
    return false
  end
  local line = jot.buffer.get_line(row, buf) or ""
  local indent = line:match("^(%s*)") or ""
  local path = jot.buffer.current_file() or ""
  local label = path ~= "" and fs.name(path) or "buf"
  local ft = jot.buffer.filetype(buf) or ""
  local stmt = indent .. build_log(ft, label, row, var)

  local target_row = above and row or (row + 1)
  jot.buffer.set_lines(target_row, target_row - 1, { stmt }, buf)
  jot.cursor.set(target_row, #indent + 1)
  return true
end

local function clear_debug_prints()
  local buf = jot.buffer.current()
  if not buf then return 0 end
  local lines = jot.buffer.lines(buf)
  if type(lines) ~= "table" or #lines == 0 then return 0 end
  local kept = {}
  local removed = 0
  for _, line in ipairs(lines) do
    if line:find(TAG, 1, true) then
      removed = removed + 1
    else
      kept[#kept + 1] = line
    end
  end
  if removed == 0 then
    jot.notify("DebugPrint: no debug statements found")
    return 0
  end
  jot.buffer.set_lines(1, #lines, kept, buf)
  jot.notify(string.format("Removed %d debug print%s", removed, removed == 1 and "" or "s"))
  return removed
end

jot.command("DebugPrint", function() insert_debug_print(false) end, "Insert debug print for symbol under cursor below")
jot.command("DebugPrintAbove", function() insert_debug_print(true) end, "Insert debug print for symbol under cursor above")
jot.command("DebugPrintClear", clear_debug_prints, "Delete all DEBUGPRINT statements from current buffer")

jot.keymap.set({ "n", "v" }, "Space r l", function() insert_debug_print(false) end, "Debug print below")
jot.keymap.set({ "n", "v" }, "Space r Shift+L", function() insert_debug_print(true) end, "Debug print above")
jot.keymap.set("n", "Space r d", clear_debug_prints, "Clear debug prints")

jot.debug_print = {
  below = function() return insert_debug_print(false) end,
  above = function() return insert_debug_print(true) end,
  clear = clear_debug_prints,
}

return jot.debug_print
