-- Function/class jump & duplicate-comment (features/func_nav.lua):
-- ] f / [ f jump to next/prev function or class definition,
-- Space s Shift+C comments out line/selection and duplicates active copy below.

local function collect_def_lines(buf)
  local lines_set = {}
  local ok, syms = pcall(jot.symbols.list)
  if ok and type(syms) == "table" then
    for _, s in ipairs(syms) do
      if type(s.line) == "number" and s.line >= 1 then
        lines_set[s.line] = true
      end
    end
  end
  -- Regex fallback when native symbol list is empty for the buffer language.
  if next(lines_set) == nil then
    local total = jot.buffer.line_count(buf)
    for r = 1, math.min(total, 10000) do
      local l = jot.buffer.get_line(r, buf) or ""
      if l:match("^%s*def%s+[%a_]")
          or l:match("^%s*async%s+def%s+[%a_]")
          or l:match("^%s*class%s+[%a_]")
          or l:match("^%s*local%s+function%s+[%a_]")
          or l:match("^%s*function%s+[%a_]")
          or l:match("^%s*export%s+function%s+[%a_]")
          or l:match("^%s*export%s+async%s+function%s+[%a_]")
          or l:match("^%s*pub%s+fn%s+[%a_]")
          or l:match("^%s*fn%s+[%a_]")
          or l:match("^%s*func%s+[%a_%(]") then
        lines_set[r] = true
      end
    end
  end
  local out = {}
  for r in pairs(lines_set) do
    out[#out + 1] = r
  end
  table.sort(out)
  return out
end

local function jump_def(delta)
  local buf = jot.buffer.current()
  if not buf then return false end
  local defs = collect_def_lines(buf)
  if #defs == 0 then
    jot.notify("No functions or classes found")
    return false
  end
  local row = select(1, jot.buffer.cursor()) or 1
  local target = nil
  if delta > 0 then
    for _, r in ipairs(defs) do
      if r > row then target = r; break end
    end
    target = target or defs[1]
  else
    for i = #defs, 1, -1 do
      if defs[i] < row then target = defs[i]; break end
    end
    target = target or defs[#defs]
  end
  jot.cursor.set(target, 1)
  return true
end

local function comment_prefix_for(ft)
  ft = (ft or ""):gsub("^%.", ""):lower()
  if ft == "py" or ft == "python" or ft == "sh" or ft == "bash" or ft == "zsh"
      or ft == "rb" or ft == "ruby" or ft == "yaml" or ft == "yml" or ft == "toml" then
    return "# "
  elseif ft == "lua" or ft == "sql" or ft == "hs" then
    return "-- "
  end
  return "// "
end

local function duplicate_and_comment()
  local buf = jot.buffer.current()
  if not buf then return false end
  local sel = jot.buffer.selection(buf)
  local s, e
  if type(sel) == "table" and sel.active then
    s = math.min(sel.start_line or 1, sel.end_line or 1)
    e = math.max(sel.start_line or 1, sel.end_line or 1)
  else
    local row = select(1, jot.buffer.cursor()) or 1
    s, e = row, row
  end
  local prefix = comment_prefix_for(jot.buffer.filetype(buf))
  local out = {}
  local originals = {}
  for r = s, e do
    local l = jot.buffer.get_line(r, buf) or ""
    originals[#originals + 1] = l
    local indent, rest = l:match("^(%s*)(.*)$")
    out[#out + 1] = indent .. prefix .. rest
  end
  for _, l in ipairs(originals) do
    out[#out + 1] = l
  end
  jot.buffer.set_lines(s, e, out, buf)
  pcall(jot.buffer.clear_selection, buf)
  jot.cursor.set(e + 1, 1)
  return true
end

jot.command("NextFunction", function() jump_def(1) end, "Jump to next function or class")
jot.command("PrevFunction", function() jump_def(-1) end, "Jump to previous function or class")
jot.command("DuplicateComment", duplicate_and_comment, "Comment out line/selection and duplicate copy below")

jot.keymap.set("n", "] f", function() jump_def(1) end, "Next function / class")
jot.keymap.set("n", "[ f", function() jump_def(-1) end, "Previous function / class")
jot.keymap.set({ "n", "v" }, "Space s Shift+C", duplicate_and_comment, "Duplicate & comment out")

jot.func_nav = {
  next = function() return jump_def(1) end,
  prev = function() return jump_def(-1) end,
  duplicate_comment = duplicate_and_comment,
}

return jot.func_nav
