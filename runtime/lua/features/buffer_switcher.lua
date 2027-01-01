-- Buffer switcher (features/buffer_switcher.lua): MRU fuzzy buffer picker with
-- live preview and Ctrl+D buffer close, bound to Space b b / :Buffers.

local fs = require("jot.lib.fs")

local mru_seq = 0
local mru_rank = {}

local ui_state = {
  win = nil,
  buf = nil,
  query = "",
  selected = 1,
  entries = {},
  filtered = {},
  preview_cache = {},
}

local function note_current()
  local ok, path = pcall(jot.buffer.current_file)
  local idx = nil
  pcall(function() idx = jot.buffer.current() end)
  local key = (ok and type(path) == "string" and path ~= "") and path or ("#" .. tostring(idx or 0))
  mru_seq = mru_seq + 1
  mru_rank[key] = mru_seq
end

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
    warn = pick("diagnostic_warning", "fg", 3),
    border = pick("panel_border", "fg", 8),
    sel_fg = pick("selection", "fg", 0),
    sel_bg = pick("selection", "bg", 6),
  }
end

local function relative_label(path)
  if type(path) ~= "string" or path == "" then
    return "[No Name]"
  end
  local ok, ws = pcall(jot.workspace.path)
  if ok and type(ws) == "string" and ws ~= "" then
    local prefix = ws:sub(-1) == "/" and ws or (ws .. "/")
    if path:sub(1, #prefix) == prefix then
      return path:sub(#prefix + 1)
    end
  end
  return fs.name(path)
end

local function fuzzy_score(needle, hay)
  if needle == "" then
    return 1
  end
  local n = needle:lower()
  local h = hay:lower()
  local pos = h:find(n, 1, true)
  if pos then
    return 1000 - pos
  end
  local ni = 1
  local score = 0
  local prev = -2
  for hi = 1, #h do
    if h:byte(hi) == n:byte(ni) then
      score = score + (hi == prev + 1 and 15 or 5)
      if hi == 1 or h:sub(hi - 1, hi - 1):match("[/_.-]") then
        score = score + 10
      end
      prev = hi
      ni = ni + 1
      if ni > #n then
        return score
      end
    end
  end
  return nil
end

local function collect_entries()
  local ok, list = pcall(jot.buffer.list)
  if not ok or type(list) ~= "table" then
    return {}
  end
  local named_or_mod = false
  for _, e in ipairs(list) do
    if (e.path and e.path ~= "") or e.modified then
      named_or_mod = true
      break
    end
  end
  local out = {}
  for _, e in ipairs(list) do
    local is_placeholder = (not e.path or e.path == "") and not e.modified
    if not (named_or_mod and is_placeholder and not e.active) then
      local key = (e.path and e.path ~= "") and e.path or ("#" .. tostring(e.index))
      out[#out + 1] = {
        index = e.index,
        path = e.path or "",
        label = relative_label(e.path),
        modified = e.modified == true,
        active = e.active == true,
        rank = mru_rank[key] or 0,
      }
    end
  end
  table.sort(out, function(a, b)
    if a.active ~= b.active then
      return a.active
    end
    if a.rank ~= b.rank then
      return a.rank > b.rank
    end
    return a.index < b.index
  end)
  return out
end

local function read_preview_lines(entry, max_lines)
  if not entry then
    return {}
  end
  -- Read directly from the in-memory buffer so unsaved edits show live.
  local lines = {}
  local ok_first, first = pcall(jot.buffer.get_line, 1, entry.index)
  if ok_first and first ~= nil then
    lines[1] = first
    for r = 2, max_lines do
      local line = jot.buffer.get_line(r, entry.index)
      if line == nil then
        break
      end
      lines[#lines + 1] = line
    end
    return lines
  end
  if entry.path == "" then
    return { "(unsaved buffer)" }
  end
  local cached = ui_state.preview_cache[entry.path]
  if cached then
    return cached
  end
  local ok, text = pcall(jot.file.read, entry.path)
  if not ok or type(text) ~= "string" then
    return { "(unreadable)" }
  end
  for line in (text .. "\n"):gmatch("(.-)\n") do
    lines[#lines + 1] = line:gsub("\r$", "")
    if #lines >= max_lines then
      break
    end
  end
  ui_state.preview_cache[entry.path] = lines
  return lines
end

local function is_open()
  return ui_state.win ~= nil and jot.ui.float.is_valid(ui_state.win)
end

local function close_picker()
  if ui_state.win then
    pcall(jot.ui.float.close, ui_state.win, true)
  end
  if ui_state.buf then
    pcall(jot.ui.buffer.delete, ui_state.buf)
  end
  ui_state.win = nil
  ui_state.buf = nil
  ui_state.query = ""
  ui_state.selected = 1
  ui_state.entries = {}
  ui_state.filtered = {}
  ui_state.preview_cache = {}
  pcall(jot.editor.request_redraw)
end

local function rebuild_filter(prefer_previous)
  local filtered = {}
  for _, entry in ipairs(ui_state.entries) do
    local score = fuzzy_score(ui_state.query, entry.label)
    if score then
      filtered[#filtered + 1] = { entry = entry, score = score }
    end
  end
  if ui_state.query ~= "" then
    table.sort(filtered, function(a, b)
      if a.score ~= b.score then
        return a.score > b.score
      end
      return a.entry.rank > b.entry.rank
    end)
  end
  ui_state.filtered = {}
  for i, item in ipairs(filtered) do
    ui_state.filtered[i] = item.entry
  end
  if #ui_state.filtered == 0 then
    ui_state.selected = 1
  elseif prefer_previous and ui_state.query == "" and #ui_state.filtered >= 2 then
    -- Pre-select the most recent other buffer so Space b b <Enter> flips fast.
    ui_state.selected = 2
  else
    ui_state.selected = math.max(1, math.min(ui_state.selected, #ui_state.filtered))
  end
end

local function trunc(s, max_w)
  if max_w <= 0 then
    return ""
  end
  if #s <= max_w then
    return s
  end
  if max_w <= 3 then
    return s:sub(1, max_w)
  end
  return s:sub(1, max_w - 3) .. "..."
end

local function pad_right(s, width)
  if #s >= width then
    return s:sub(1, width)
  end
  return s .. string.rep(" ", width - #s)
end

local function is_ctrl_letter(ev, lower_byte)
  local key = ev.key or 0
  local ctrl_code = lower_byte - 96
  return key == ctrl_code or (ev.ctrl and (key == lower_byte or key == lower_byte - 32))
end

local paint_picker

local function handle_key(ev)
  local key = ev.key or 0
  if key == 27 or is_ctrl_letter(ev, 99) then -- Esc / Ctrl+C
    close_picker()
    return true
  end
  if key == 13 or key == 10 then -- Enter
    local chosen = ui_state.filtered[ui_state.selected]
    close_picker()
    if chosen then
      jot.buffer.switch(chosen.index)
      note_current()
      pcall(jot.editor.request_redraw)
    end
    return true
  end
  if key == 1009 or is_ctrl_letter(ev, 110) or is_ctrl_letter(ev, 106) then -- Down / Ctrl+N / Ctrl+J
    if #ui_state.filtered > 0 then
      ui_state.selected = (ui_state.selected % #ui_state.filtered) + 1
      paint_picker()
    end
    return true
  end
  if key == 1008 or is_ctrl_letter(ev, 112) or is_ctrl_letter(ev, 107) then -- Up / Ctrl+P / Ctrl+K
    if #ui_state.filtered > 0 then
      ui_state.selected = ((ui_state.selected - 2) % #ui_state.filtered) + 1
      paint_picker()
    end
    return true
  end
  if is_ctrl_letter(ev, 100) then -- Ctrl+D: close selected buffer
    local chosen = ui_state.filtered[ui_state.selected]
    if chosen then
      pcall(jot.file.close, chosen.index)
      ui_state.preview_cache[chosen.path] = nil
      ui_state.entries = collect_entries()
      if #ui_state.entries == 0 then
        close_picker()
        return true
      end
      rebuild_filter(false)
      paint_picker()
    end
    return true
  end
  if is_ctrl_letter(ev, 117) then -- Ctrl+U: clear filter
    if ui_state.query ~= "" then
      ui_state.query = ""
      rebuild_filter(false)
      paint_picker()
    end
    return true
  end
  if key == 8 or key == 127 then -- Backspace
    if #ui_state.query > 0 then
      ui_state.query = ui_state.query:sub(1, #ui_state.query - 1)
      rebuild_filter(false)
      paint_picker()
    end
    return true
  end
  if type(ev.char) == "string" and #ev.char == 1 then
    ui_state.query = ui_state.query .. ev.char
    ui_state.selected = 1
    rebuild_filter(false)
    paint_picker()
    return true
  end
  return true
end

paint_picker = function()
  local vp = jot.viewport.info() or {}
  local win_w = (vp.window and vp.window.width) or 100
  local win_h = (vp.window and vp.window.height) or 30
  local w = math.max(44, math.min(96, math.floor(win_w * 0.8)))
  local h = math.max(10, math.min(20, math.floor(win_h * 0.65)))
  local col = math.max(0, math.floor((win_w - w) / 2))
  local row = math.max(0, math.floor((win_h - h) / 2))
  local inner_w = w - 2
  local inner_h = h - 2
  local show_preview = inner_w >= 54
  local left_w = show_preview and math.floor(inner_w * 0.44) or inner_w
  local right_w = show_preview and (inner_w - left_w - 1) or 0
  local list_rows = math.max(1, inner_h - 2)

  local c = palette()
  local lines = {}
  local spans = {}

  -- Row 1: filter input line
  local prompt = ui_state.query ~= "" and (" " .. trunc(ui_state.query, inner_w - 14))
    or " type to filter buffers"
  local count_str = string.format("%d/%d ", #ui_state.filtered, #ui_state.entries)
  local gap = math.max(1, inner_w - #prompt - #count_str)
  lines[1] = prompt .. string.rep(" ", gap) .. count_str
  spans[1] = {
    { start = 0, len = #prompt, fg = ui_state.query ~= "" and c.fg or c.comment, bg = c.bg },
    { start = #prompt + gap, len = #count_str, fg = c.comment, bg = c.bg },
  }

  -- Row 2: separator
  if show_preview then
    lines[2] = string.rep("─", left_w) .. "┬" .. string.rep("─", right_w)
  else
    lines[2] = string.rep("─", inner_w)
  end
  spans[2] = { { start = 0, len = #lines[2], fg = c.border, bg = c.bg } }

  local preview_lines = {}
  if show_preview then
    preview_lines = read_preview_lines(ui_state.filtered[ui_state.selected], list_rows)
  end

  local scroll = 0
  if ui_state.selected > list_rows then
    scroll = ui_state.selected - list_rows
  end

  for i = 1, list_rows do
    local line_idx = i + 2
    local entry = ui_state.filtered[scroll + i]
    local is_sel = entry ~= nil and (scroll + i) == ui_state.selected
    local left_text = ""
    if entry then
      local mark = entry.active and "*" or " "
      local mod = entry.modified and " [+]" or ""
      local prefix = string.format("%s%s ", is_sel and ">" or " ", mark)
      left_text = pad_right(prefix .. trunc(entry.label, math.max(1, left_w - #prefix - #mod)) .. mod, left_w)
    elseif i == 1 and #ui_state.filtered == 0 then
      left_text = pad_right("  No matching buffers", left_w)
    else
      left_text = string.rep(" ", left_w)
    end

    local row_spans = {}
    if is_sel then
      row_spans[#row_spans + 1] = { start = 0, len = #left_text, fg = c.sel_fg, bg = c.sel_bg, bold = true }
    elseif entry then
      row_spans[#row_spans + 1] = { start = 0, len = #left_text, fg = entry.modified and c.warn or c.fg, bg = c.bg }
    else
      row_spans[#row_spans + 1] = { start = 0, len = #left_text, fg = c.comment, bg = c.bg }
    end

    if show_preview then
      local pline = preview_lines[i]
      local ptext = pline and string.format("%3d %s", i, trunc(pline:gsub("\t", "  "), math.max(0, right_w - 4))) or ""
      ptext = pad_right(ptext, right_w)
      local bar_start = #left_text
      lines[line_idx] = left_text .. "│" .. ptext
      row_spans[#row_spans + 1] = { start = bar_start, len = #"│", fg = c.border, bg = c.bg }
      row_spans[#row_spans + 1] = { start = bar_start + #"│", len = #ptext, fg = c.comment, bg = c.bg }
    else
      lines[line_idx] = left_text
    end
    spans[line_idx] = row_spans
  end

  local title = string.format(" Buffers (%d) ", #ui_state.entries)
  local footer = "Enter switch  Ctrl+N/P move  Ctrl+D close  Esc/Ctrl+C quit"

  if not is_open() then
    ui_state.buf = jot.ui.buffer.create(false, true)
    ui_state.win = jot.ui.float.open(ui_state.buf, {
      relative = "editor",
      col = col,
      row = row,
      width = w,
      height = h,
      border = "single",
      focusable = true,
      zindex = 66,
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
    jot.ui.float.configure(ui_state.win, {
      col = col,
      row = row,
      width = w,
      height = h,
      title = title,
      footer = footer,
    })
  end

  if is_open() then
    jot.ui.buffer.set_lines(ui_state.buf, 0, -1, false, lines)
    for line_idx, row_spans in pairs(spans) do
      jot.ui.float.set_spans(ui_state.win, line_idx, row_spans)
    end
  end
  pcall(jot.editor.request_redraw)
end

local function open_picker()
  if is_open() then
    close_picker()
    return
  end
  note_current()
  ui_state.query = ""
  ui_state.selected = 1
  ui_state.preview_cache = {}
  ui_state.entries = collect_entries()
  if #ui_state.entries == 0 then
    jot.notify("No open buffers")
    return
  end
  rebuild_filter(true)
  paint_picker()
end

jot.autocmd("BufOpen", note_current)
jot.autocmd("BufEnter", note_current)
jot.autocmd("CursorMoved", note_current)

jot.command("Buffers", open_picker, "Open MRU fuzzy buffer switcher")
jot.command("BufferSwitcher", open_picker, "Open MRU fuzzy buffer switcher")
jot.keymap.set("n", "Space b b", open_picker, "Buffer switcher")

jot.buffer_switcher = {
  open = open_picker,
  close = close_picker,
  entries = collect_entries,
}

return jot.buffer_switcher
