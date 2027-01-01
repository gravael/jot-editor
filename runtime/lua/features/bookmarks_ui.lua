-- Bookmarks manager float (features/bookmarks_ui.lua): fuzzy picker over
-- bookmarks across all open buffers with line preview and jump, Space b Shift+B.

local fs = require("jot.lib.fs")

local state = {
  win = nil,
  buf = nil,
  query = "",
  items = {},
  filtered = {},
  selected = 1,
}

local function palette()
  local theme = {}
  pcall(function() theme = jot.theme.palette() or {} end)
  local function pick(slot, field, fallback)
    local v = type(theme[slot]) == "table" and theme[slot][field]
    return type(v) == "number" and v or fallback
  end
  return {
    fg = pick("default", "fg", -1),
    bg = pick("default", "bg", -1),
    comment = pick("comment", "fg", 8),
    accent = pick("keyword", "fg", 6),
    border = pick("panel_border", "fg", 8),
    sel_fg = pick("selection", "fg", 0),
    sel_bg = pick("selection", "bg", 6),
  }
end

local function trunc(s, max_w)
  if max_w <= 0 then return "" end
  if #s <= max_w then return s end
  if max_w <= 3 then return s:sub(1, max_w) end
  return s:sub(1, max_w - 3) .. "..."
end

local function pad_right(s, width)
  if #s >= width then return s:sub(1, width) end
  return s .. string.rep(" ", width - #s)
end

local function is_ctrl_letter(ev, lower_byte)
  local key = ev.key or 0
  local ctrl_code = lower_byte - 96
  return key == ctrl_code or (ev.ctrl and (key == lower_byte or key == lower_byte - 32))
end

local function collect_bookmarks()
  local out = {}
  local list = jot.buffer.list() or {}
  for _, b in ipairs(list) do
    local marks = jot.buffer.bookmarks(b.index) or {}
    local label = (b.path and b.path ~= "") and fs.name(b.path) or ("[Buf " .. tostring(b.index) .. "]")
    for _, lno in ipairs(marks) do
      local text = (jot.buffer.get_line(lno, b.index) or ""):gsub("^%s+", "")
      out[#out + 1] = {
        buf = b.index,
        path = b.path or "",
        label = label,
        line = lno,
        text = text,
      }
    end
  end
  table.sort(out, function(a, b)
    if a.buf ~= b.buf then return a.buf < b.buf end
    return a.line < b.line
  end)
  return out
end

local function is_open()
  return state.win ~= nil and jot.ui.float.is_valid(state.win)
end

local function close_picker()
  if state.win then pcall(jot.ui.float.close, state.win, true) end
  if state.buf then pcall(jot.ui.buffer.delete, state.buf) end
  state.win = nil
  state.buf = nil
  state.query = ""
  state.items = {}
  state.filtered = {}
  state.selected = 1
  pcall(jot.editor.request_redraw)
end

local function rebuild_filter()
  local q = state.query:lower()
  local out = {}
  for _, it in ipairs(state.items) do
    local hay = (it.label .. ":" .. tostring(it.line) .. " " .. it.text):lower()
    if q == "" or hay:find(q, 1, true) then
      out[#out + 1] = it
    end
  end
  state.filtered = out
  state.selected = math.max(1, math.min(state.selected, math.max(1, #out)))
end

local paint

local function handle_key(ev)
  local key = ev.key or 0
  if key == 27 or is_ctrl_letter(ev, 99) then
    close_picker()
    return true
  end
  if key == 13 or key == 10 then
    local chosen = state.filtered[state.selected]
    close_picker()
    if chosen then
      jot.buffer.switch(chosen.buf)
      jot.cursor.set(chosen.line, 1)
      pcall(jot.editor.request_redraw)
    end
    return true
  end
  if key == 1009 or is_ctrl_letter(ev, 110) or is_ctrl_letter(ev, 106) then
    if #state.filtered > 0 then
      state.selected = (state.selected % #state.filtered) + 1
      paint()
    end
    return true
  end
  if key == 1008 or is_ctrl_letter(ev, 112) or is_ctrl_letter(ev, 107) then
    if #state.filtered > 0 then
      state.selected = ((state.selected - 2) % #state.filtered) + 1
      paint()
    end
    return true
  end
  if is_ctrl_letter(ev, 117) then
    state.query = ""
    rebuild_filter()
    paint()
    return true
  end
  if key == 8 or key == 127 then
    if #state.query > 0 then
      state.query = state.query:sub(1, #state.query - 1)
      rebuild_filter()
      paint()
    end
    return true
  end
  if type(ev.char) == "string" and #ev.char == 1 then
    state.query = state.query .. ev.char
    rebuild_filter()
    paint()
    return true
  end
  return true
end

paint = function()
  local vp = jot.viewport.info() or {}
  local win_w = (vp.window and vp.window.width) or 100
  local win_h = (vp.window and vp.window.height) or 30
  local w = math.max(50, math.min(96, math.floor(win_w * 0.78)))
  local h = math.max(10, math.min(20, math.floor(win_h * 0.65)))
  local col = math.max(0, math.floor((win_w - w) / 2))
  local row = math.max(0, math.floor((win_h - h) / 2))
  local inner_w = w - 2
  local inner_h = h - 2
  local list_rows = math.max(1, inner_h - 2)

  local c = palette()
  local lines = {}
  local spans = {}

  local count_s = string.format("%d/%d ", #state.filtered, #state.items)
  local prompt = state.query ~= "" and (" " .. trunc(state.query, inner_w - #count_s - 4))
    or " type to filter bookmarks"
  local gap = math.max(1, inner_w - #prompt - #count_s)
  lines[1] = prompt .. string.rep(" ", gap) .. count_s
  spans[1] = {
    { start = 0, len = #prompt, fg = state.query ~= "" and c.fg or c.comment, bg = c.bg },
    { start = #prompt + gap, len = #count_s, fg = c.comment, bg = c.bg },
  }

  lines[2] = string.rep("─", inner_w)
  spans[2] = { { start = 0, len = #lines[2], fg = c.border, bg = c.bg } }

  local scroll = 0
  if state.selected > list_rows then
    scroll = state.selected - list_rows
  end

  local loc_w = math.max(16, math.floor(inner_w * 0.34))
  for i = 1, list_rows do
    local it = state.filtered[scroll + i]
    local is_sel = it ~= nil and (scroll + i) == state.selected
    local lidx = i + 2
    if it then
      local left = pad_right(trunc(string.format("%s %s:%d", is_sel and ">" or " ", it.label, it.line), loc_w), loc_w)
      local right = pad_right(trunc(" " .. it.text, inner_w - loc_w), inner_w - loc_w)
      lines[lidx] = left .. right
      if is_sel then
        spans[lidx] = { { start = 0, len = #lines[lidx], fg = c.sel_fg, bg = c.sel_bg, bold = true } }
      else
        spans[lidx] = {
          { start = 0, len = #left, fg = c.accent, bg = c.bg },
          { start = #left, len = #right, fg = c.fg, bg = c.bg },
        }
      end
    elseif i == 1 then
      lines[lidx] = pad_right("  No bookmarks (press Space b m to toggle)", inner_w)
      spans[lidx] = { { start = 0, len = #lines[lidx], fg = c.comment, bg = c.bg } }
    else
      lines[lidx] = string.rep(" ", inner_w)
    end
  end

  local title = string.format(" Bookmarks (%d) ", #state.items)
  local footer = "Enter jump  Ctrl+N/P move  Esc quit"

  if not is_open() then
    state.buf = jot.ui.buffer.create(false, true)
    state.win = jot.ui.float.open(state.buf, {
      relative = "editor",
      col = col,
      row = row,
      width = w,
      height = h,
      border = "single",
      focusable = true,
      zindex = 68,
      title = title,
      footer = footer,
      fg = c.fg,
      bg = c.bg,
      border_fg = c.border,
      title_fg = c.accent,
      footer_fg = c.comment,
      on_key = handle_key,
    })
  else
    jot.ui.float.configure(state.win, { col = col, row = row, width = w, height = h, title = title })
  end

  if is_open() then
    jot.ui.buffer.set_lines(state.buf, 0, -1, false, lines)
    for idx, row_spans in pairs(spans) do
      jot.ui.float.set_spans(state.win, idx, row_spans)
    end
  end
  pcall(jot.editor.request_redraw)
end

local function open_picker()
  if is_open() then
    close_picker()
    return
  end
  state.query = ""
  state.items = collect_bookmarks()
  state.selected = 1
  rebuild_filter()
  paint()
end

jot.command("Bookmarks", open_picker, "Fuzzy jump across bookmarks in all open buffers")
jot.keymap.set("n", "Space b Shift+B", open_picker, "Bookmarks list")
jot.keymap.set("n", "] m", function() jot.bookmarks.next() end, "Next bookmark")
jot.keymap.set("n", "[ m", function() jot.bookmarks.previous() end, "Previous bookmark")

jot.bookmarks_ui = {
  open = open_picker,
  close = close_picker,
  collect = collect_bookmarks,
}

return jot.bookmarks_ui
