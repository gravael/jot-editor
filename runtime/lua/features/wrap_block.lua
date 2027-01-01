-- Language-aware block wrapper (features/wrap_block.lua): wraps the current
-- line or visual selection in try/catch (Space s t) or if (Space s i) with
-- automatic inner indentation.

local function indent_step(buf)
  local w = 2
  pcall(function()
    local v = jot.buffer.get_option("tab_size") or jot.config.get_number("tab_size", 2)
    if type(v) == "number" and v >= 1 and v <= 8 then w = v end
  end)
  return string.rep(" ", w)
end

local function wrap_templates(kind, ft, ind, step)
  ft = (ft or ""):gsub("^%.", ""):lower()
  if kind == "try" then
    if ft == "py" or ft == "python" then
      return { ind .. "try:" }, { ind .. "except Exception as err:", ind .. step .. "raise" }
    elseif ft == "lua" then
      return { ind .. "local ok, err = pcall(function()" }, { ind .. "end)", ind .. "if not ok then", ind .. step .. "error(err)", ind .. "end" }
    elseif ft == "cpp" or ft == "cc" or ft == "cxx" or ft == "hpp" or ft == "h" then
      return { ind .. "try {" }, { ind .. "} catch (const std::exception &err) {", ind .. "}" }
    elseif ft == "go" then
      return { ind .. "if err != nil {" }, { ind .. "}" }
    else
      return { ind .. "try {" }, { ind .. "} catch (err) {", ind .. "}" }
    end
  else
    if ft == "py" or ft == "python" then
      return { ind .. "if condition:" }, {}
    elseif ft == "lua" then
      return { ind .. "if condition then" }, { ind .. "end" }
    elseif ft == "rs" or ft == "rust" or ft == "go" then
      return { ind .. "if condition {" }, { ind .. "}" }
    else
      return { ind .. "if (condition) {" }, { ind .. "}" }
    end
  end
end

local function wrap_selection(kind)
  local buf = jot.buffer.current()
  if not buf then return false end
  local row = select(1, jot.buffer.cursor()) or 1
  local sel = jot.buffer.selection(buf)
  local s, e = row, row
  if type(sel) == "table" and sel.active then
    s = math.min(sel.start_line or row, sel.end_line or row)
    e = math.max(sel.start_line or row, sel.end_line or row)
  end

  local first_line = jot.buffer.get_line(s, buf) or ""
  local base_indent = first_line:match("^(%s*)") or ""
  local step = indent_step(buf)
  local ft = jot.buffer.filetype(buf) or ""
  local head, tail = wrap_templates(kind, ft, base_indent, step)

  local out = {}
  for _, h in ipairs(head) do out[#out + 1] = h end
  for r = s, e do
    local l = jot.buffer.get_line(r, buf) or ""
    out[#out + 1] = l:match("%S") and (step .. l) or ""
  end
  for _, t in ipairs(tail) do out[#out + 1] = t end

  jot.buffer.set_lines(s, e, out, buf)
  pcall(jot.buffer.clear_selection, buf)
  jot.cursor.set(s, #base_indent + 1)
  return true
end

jot.command("WrapTry", function() wrap_selection("try") end, "Wrap line or selection in try/catch block")
jot.command("WrapIf", function() wrap_selection("if") end, "Wrap line or selection in if block")

jot.keymap.set({ "n", "v" }, "Space s t", function() wrap_selection("try") end, "Wrap in try/catch")
jot.keymap.set({ "n", "v" }, "Space s i", function() wrap_selection("if") end, "Wrap in if block")

jot.wrap_block = {
  try = function() return wrap_selection("try") end,
  if_block = function() return wrap_selection("if") end,
}

return jot.wrap_block
