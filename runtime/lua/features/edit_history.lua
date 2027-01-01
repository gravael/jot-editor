-- Edit-location changelist (features/edit_history.lua): records edited lines
-- per buffer for [ c / ] c navigation (Vim g; / g,) and Space f e picker.

local fs = require("jot.lib.fs")

local MAX_ENTRIES = 64

local by_buf = {}  -- buf -> { list = { {line, col}, ... }, idx = number }
local global_log = {} -- newest-first { { buf, path, line, col, text }, ... }
local jumping = false

local function record_edit()
  if jumping then return end
  local buf = nil
  pcall(function() buf = jot.buffer.current() end)
  if not buf then return end
  local row, col = jot.buffer.cursor()
  row = row or 1
  col = col or 1
  local path = jot.buffer.current_file() or ""
  local text = (jot.buffer.get_line(row, buf) or ""):gsub("^%s+", "")

  local st = by_buf[buf]
  if not st then
    st = { list = {}, idx = 0 }
    by_buf[buf] = st
  end
  local last = st.list[#st.list]
  if not last or last.line ~= row then
    st.list[#st.list + 1] = { line = row, col = col }
    if #st.list > MAX_ENTRIES then
      table.remove(st.list, 1)
    end
  else
    last.col = col
  end
  st.idx = #st.list + 1

  -- Maintain deduplicated newest-first global edit list.
  for i = #global_log, 1, -1 do
    if global_log[i].buf == buf and global_log[i].line == row then
      table.remove(global_log, i)
    end
  end
  table.insert(global_log, 1, {
    buf = buf,
    path = path,
    label = path ~= "" and fs.name(path) or ("[Buf " .. tostring(buf) .. "]"),
    line = row,
    col = col,
    text = text,
  })
  if #global_log > MAX_ENTRIES then
    global_log[MAX_ENTRIES + 1] = nil
  end
end

local function step_change(delta)
  local buf = jot.buffer.current()
  local st = buf and by_buf[buf]
  if not st or #st.list == 0 then
    jot.notify("EditHistory: no recorded edits in buffer")
    return false
  end
  local next_idx = st.idx + delta
  if next_idx < 1 then next_idx = 1 end
  if next_idx > #st.list then next_idx = #st.list end
  st.idx = next_idx
  local entry = st.list[st.idx]
  if not entry then return false end
  jumping = true
  pcall(jot.cursor.set, entry.line, entry.col or 1)
  jumping = false
  return true
end

local function open_picker()
  if #global_log == 0 then
    jot.notify("EditHistory: no recorded edits yet")
    return
  end
  local items = {}
  for i, e in ipairs(global_log) do
    items[#items + 1] = {
      label = string.format("%s:%d", e.label, e.line),
      detail = e.text,
      value = tostring(i),
    }
  end
  jot.show_picker("Recent Edits", function() return items end, function(val)
    local idx = tonumber(val)
    local e = idx and global_log[idx]
    if e then
      jumping = true
      pcall(jot.buffer.switch, e.buf)
      pcall(jot.cursor.set, e.line, e.col or 1)
      jumping = false
      pcall(jot.editor.request_redraw)
    end
  end)
end

jot.autocmd("BufChange", record_edit)

jot.command("EditHistory", open_picker, "Jump to recent edit locations across open buffers")
jot.keymap.set("n", "[ c", function() step_change(-1) end, "Previous edit location")
jot.keymap.set("n", "] c", function() step_change(1) end, "Next edit location")
jot.keymap.set("n", "Space f e", open_picker, "Recent edit locations")

jot.edit_history = {
  prev = function() return step_change(-1) end,
  next = function() return step_change(1) end,
  open = open_picker,
}

return jot.edit_history
