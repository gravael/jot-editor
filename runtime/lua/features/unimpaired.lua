-- Unimpaired-style bracket motions (features/unimpaired.lua):
-- ] Space / [ Space blank lines, ] e / [ e move lines, ] b / [ b step buffers,
-- ] d / [ d jump diagnostics.

local function insert_blank(below)
  local buf = jot.buffer.current()
  if not buf then return false end
  local row, col = jot.buffer.cursor()
  row = row or 1
  col = col or 1
  local target = below and (row + 1) or row
  jot.buffer.set_lines(target, target - 1, { "" }, buf)
  jot.cursor.set(below and row or (row + 1), col)
  return true
end

local function step_buffer(delta)
  local list = jot.buffer.list() or {}
  if #list <= 1 then return end
  local real = {}
  for _, e in ipairs(list) do
    if e.active or (e.path and e.path ~= "") or e.modified then
      real[#real + 1] = e
    end
  end
  local pool = #real > 1 and real or list
  local active = 1
  for i, e in ipairs(pool) do
    if e.active then active = i; break end
  end
  local next_i = ((active - 1 + delta) % #pool) + 1
  jot.buffer.switch(pool[next_i].index)
end

local function jump_diagnostic(delta)
  local buf = jot.buffer.current()
  if not buf then return false end
  local diags = jot.diagnostics.get(buf) or {}
  if #diags == 0 then
    jot.notify("No diagnostics in buffer")
    return false
  end
  table.sort(diags, function(a, b)
    if a.line ~= b.line then return a.line < b.line end
    return (a.col or 1) < (b.col or 1)
  end)
  local row, col = jot.buffer.cursor()
  row = row or 1
  col = col or 1
  local chosen = nil
  if delta > 0 then
    for _, d in ipairs(diags) do
      if d.line > row or (d.line == row and (d.col or 1) > col) then
        chosen = d
        break
      end
    end
    chosen = chosen or diags[1]
  else
    for i = #diags, 1, -1 do
      local d = diags[i]
      if d.line < row or (d.line == row and (d.col or 1) < col) then
        chosen = d
        break
      end
    end
    chosen = chosen or diags[#diags]
  end
  if chosen then
    jot.cursor.set(chosen.line, chosen.col or 1)
    if chosen.message and chosen.message ~= "" then
      jot.notify(string.format("[%s] %s", chosen.severity_name or "diag", chosen.message))
    end
    return true
  end
  return false
end

local function move_line(delta)
  local buf = jot.buffer.current()
  if not buf then return false end
  local row, col = jot.buffer.cursor()
  row = row or 1
  col = col or 1
  local total = jot.buffer.line_count(buf)
  local target = row + delta
  if target < 1 or target > total then
    return false
  end
  local a = jot.buffer.get_line(row, buf) or ""
  local b = jot.buffer.get_line(target, buf) or ""
  if delta > 0 then
    jot.buffer.set_lines(row, target, { b, a }, buf)
  else
    jot.buffer.set_lines(target, row, { a, b }, buf)
  end
  jot.cursor.set(target, col)
  return true
end

jot.keymap.set("n", "] Space", function() insert_blank(true) end, "Insert blank line below")
jot.keymap.set("n", "[ Space", function() insert_blank(false) end, "Insert blank line above")
jot.keymap.set("n", "] e", function() move_line(1) end, "Move line down")
jot.keymap.set("n", "[ e", function() move_line(-1) end, "Move line up")
jot.keymap.set("n", "] b", function() step_buffer(1) end, "Next buffer")
jot.keymap.set("n", "[ b", function() step_buffer(-1) end, "Previous buffer")
jot.keymap.set("n", "] d", function() jump_diagnostic(1) end, "Next diagnostic")
jot.keymap.set("n", "[ d", function() jump_diagnostic(-1) end, "Previous diagnostic")

jot.unimpaired = {
  blank_below = function() return insert_blank(true) end,
  blank_above = function() return insert_blank(false) end,
  next_diag = function() return jump_diagnostic(1) end,
  prev_diag = function() return jump_diagnostic(-1) end,
}

return jot.unimpaired
