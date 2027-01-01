-- Yank ring & yank flash (features/yank_ring.lua): records yanked/copied text
-- into a deduplicated ring (newest first), flashes the yanked region briefly,
-- and exposes a picker on Space y / :YankRing.

local MAX_ENTRIES = 30
local FLASH_MS = 180
local FLASH_PRIORITY = 90

local ring = {}
local last_clip = ""
local pending_capture = false

local function record(text)
  if type(text) ~= "string" or #text == 0 then
    return false
  end
  if text == last_clip and ring[1] == text then
    return false
  end
  last_clip = text
  for i = #ring, 1, -1 do
    if ring[i] == text then
      table.remove(ring, i)
    end
  end
  table.insert(ring, 1, text)
  while #ring > MAX_ENTRIES do
    table.remove(ring)
  end
  return true
end

local function poll_clipboard()
  local ok, clip = pcall(jot.clipboard.get)
  if ok and type(clip) == "string" and #clip > 0 and clip ~= last_clip then
    return record(clip)
  end
  return false
end

local function flash_lines(buf, first_row, last_row)
  if not buf or buf < 0 then
    return
  end
  local ids = {}
  local from = math.max(1, first_row or 1)
  local to = math.max(from, last_row or from)
  if to - from > 80 then
    to = from + 80
  end
  for row = from, to do
    local line = jot.buffer.get_line(row)
    if line and #line > 0 then
      local id = jot.decoration.set(buf, {
        row = row,
        col = 1,
        width = #line,
        hl = "search_current",
        priority = FLASH_PRIORITY,
      })
      if id and id ~= false then
        ids[#ids + 1] = id
      end
    end
  end
  if #ids > 0 and jot.timer and type(jot.timer.set_timeout) == "function" then
    pcall(jot.timer.set_timeout, FLASH_MS, function()
      for _, id in ipairs(ids) do
        pcall(jot.decoration.delete, buf, id)
      end
    end)
  end
end

-- Observe yanks/copies without intercepting native modal keys.
jot.input.on_key(function(ev)
  if not ev or ev.ctrl or ev.alt then
    return false
  end
  local ch = ev.char
  if ch ~= "y" and ch ~= "Y" then
    return false
  end
  local mode = "normal"
  pcall(function() mode = jot.mode.get() or "normal" end)
  if mode == "insert" then
    return false
  end
  local buf = jot.buffer.current()
  local row = select(1, jot.buffer.cursor()) or 1
  local first_row, last_row = row, row
  local sel = jot.buffer.selection()
  if sel and sel.active then
    first_row = math.min(sel.start_line or row, sel.end_line or row)
    last_row = math.max(sel.start_line or row, sel.end_line or row)
  end
  if not pending_capture and jot.timer and type(jot.timer.set_timeout) == "function" then
    pending_capture = true
    pcall(jot.timer.set_timeout, 35, function()
      pending_capture = false
      if poll_clipboard() then
        flash_lines(buf, first_row, last_row)
      end
    end)
  end
  return false
end)

jot.autocmd("BufChange", function()
  poll_clipboard()
end)

local function preview_label(text, idx)
  local one_line = text:gsub("\r\n", " "):gsub("\n", " ↵ "):gsub("\t", "  ")
  if #one_line > 72 then
    one_line = one_line:sub(1, 69) .. "..."
  end
  return string.format("[%d] %s", idx, one_line)
end

local function open_picker()
  poll_clipboard()
  if #ring == 0 then
    jot.notify("Yank ring is empty")
    return
  end
  local items = {}
  for i, entry in ipairs(ring) do
    local lines = 1
    for _ in entry:gmatch("\n") do
      lines = lines + 1
    end
    items[#items + 1] = {
      label = preview_label(entry, i),
      detail = lines > 1 and (lines .. " lines") or (#entry .. " chars"),
      value = tostring(i),
    }
  end
  jot.show_picker("Yank Ring", function()
    return items
  end, function(value)
    local idx = tonumber(value)
    local chosen = idx and ring[idx]
    if not chosen then
      return
    end
    record(chosen)
    jot.clipboard.set(chosen)
    jot.buffer.insert_text(chosen)
  end)
end

jot.command("YankRing", open_picker, "Open clipboard yank history picker")
jot.command("YankRingClear", function()
  ring = {}
  last_clip = ""
  jot.notify("Yank ring cleared")
end, "Clear yank history ring")

jot.keymap.set({ "n", "v" }, "Space y", open_picker, "Yank ring history")

jot.yank_ring = {
  list = function() return ring end,
  record = record,
  open = open_picker,
  flash = flash_lines,
}

return jot.yank_ring
