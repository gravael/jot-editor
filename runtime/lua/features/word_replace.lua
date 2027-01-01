-- Instant whole-word buffer rename (features/word_replace.lua):
-- LSP-free whole-word rename prompt prefilled with the word under cursor
-- and live match counter across the active buffer, Space s Shift+R / :RenameWord.

local state = {
  win = nil,
  buf = nil,
  target_buf = nil,
  old_word = "",
  new_word = "",
  count = 0,
}

local function is_word_byte(b)
  if not b then return false end
  return (b >= 65 and b <= 90) or (b >= 97 and b <= 122) or (b >= 48 and b <= 57) or b == 95
end

local function word_at_cursor(buf)
  local row, col = jot.buffer.cursor()
  row = row or 1
  col = col or 1
  local line = jot.buffer.get_line(row, buf) or ""
  if #line == 0 then return nil end
  local c = math.max(1, math.min(#line, col))
  if not is_word_byte(line:byte(c)) and c > 1 and is_word_byte(line:byte(c - 1)) then
    c = c - 1
  end
  if not is_word_byte(line:byte(c)) then return nil end
  local s, e = c, c
  while s > 1 and is_word_byte(line:byte(s - 1)) do s = s - 1 end
  while e < #line and is_word_byte(line:byte(e + 1)) do e = e + 1 end
  return line:sub(s, e)
end

local function replace_whole_word_line(line, old_w, new_w)
  if old_w == "" then return line, 0 end
  local out = {}
  local pos = 1
  local n = #old_w
  local hits = 0
  while pos <= #line do
    local s, e = line:find(old_w, pos, true)
    if not s then
      out[#out + 1] = line:sub(pos)
      break
    end
    local left_ok = (s == 1) or not is_word_byte(line:byte(s - 1))
    local right_ok = (e == #line) or not is_word_byte(line:byte(e + 1))
    if left_ok and right_ok then
      out[#out + 1] = line:sub(pos, s - 1)
      out[#out + 1] = new_w
      hits = hits + 1
      pos = e + 1
    else
      out[#out + 1] = line:sub(pos, s)
      pos = s + 1
    end
  end
  return table.concat(out), hits
end

local function count_matches(buf, word)
  local lines = jot.buffer.lines(buf) or {}
  local total = 0
  for _, l in ipairs(lines) do
    local _, hits = replace_whole_word_line(l, word, word)
    total = total + hits
  end
  return total
end

local function apply_rename(buf, old_w, new_w)
  if old_w == "" or new_w == "" or old_w == new_w then return 0 end
  local lines = jot.buffer.lines(buf)
  if type(lines) ~= "table" or #lines == 0 then return 0 end
  local out = {}
  local total = 0
  for i, l in ipairs(lines) do
    local updated, hits = replace_whole_word_line(l, old_w, new_w)
    out[i] = updated
    total = total + hits
  end
  if total > 0 then
    jot.buffer.set_lines(1, #lines, out, buf)
  end
  jot.notify(string.format("Renamed '%s' -> '%s' (%d match%s)", old_w, new_w, total, total == 1 and "" or "es"))
  return total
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
    ok = "#66bb6a",
    border = pick("panel_border", "fg", 8),
  }
end

local function pad_right(s, width)
  if #s >= width then return s:sub(1, width) end
  return s .. string.rep(" ", width - #s)
end

local function is_open()
  return state.win ~= nil and jot.ui.float.is_valid(state.win)
end

local function close_prompt()
  if state.win then pcall(jot.ui.float.close, state.win, true) end
  if state.buf then pcall(jot.ui.buffer.delete, state.buf) end
  state.win = nil
  state.buf = nil
  pcall(jot.editor.request_redraw)
end

local paint

local function is_ctrl_letter(ev, lower_byte)
  local key = ev.key or 0
  local ctrl_code = lower_byte - 96
  return key == ctrl_code or (ev.ctrl and (key == lower_byte or key == lower_byte - 32))
end

local function handle_key(ev)
  local key = ev.key or 0
  if key == 27 or is_ctrl_letter(ev, 99) then
    close_prompt()
    return true
  end
  if key == 13 or key == 10 then
    local target = state.target_buf
    local old_w, new_w = state.old_word, state.new_word
    close_prompt()
    apply_rename(target, old_w, new_w)
    return true
  end
  if is_ctrl_letter(ev, 117) then -- Ctrl+U clear
    state.new_word = ""
    paint()
    return true
  end
  if key == 8 or key == 127 then
    if #state.new_word > 0 then
      state.new_word = state.new_word:sub(1, #state.new_word - 1)
      paint()
    end
    return true
  end
  if type(ev.char) == "string" and #ev.char == 1 then
    state.new_word = state.new_word .. ev.char
    paint()
    return true
  end
  return true
end

paint = function()
  local vp = jot.viewport.info() or {}
  local win_w = (vp.window and vp.window.width) or 90
  local win_h = (vp.window and vp.window.height) or 24
  local w = math.max(44, math.min(68, win_w - 8))
  local h = 4
  local col = math.max(0, math.floor((win_w - w) / 2))
  local row = math.max(0, math.floor((win_h - h) / 2))
  local inner_w = w - 2

  local c = palette()
  local count_s = string.format("%d match%s ", state.count, state.count == 1 and "" or "es")
  local prompt = " " .. state.old_word .. " -> " .. state.new_word
  local gap = math.max(1, inner_w - #prompt - #count_s)
  local line1 = pad_right(prompt .. string.rep(" ", gap) .. count_s, inner_w)
  local line2 = pad_right(" Enter apply  Ctrl+U clear  Esc cancel", inner_w)

  local title = " Rename Word "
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
      fg = c.fg,
      bg = c.bg,
      border_fg = c.border,
      title_fg = c.accent,
      on_key = handle_key,
    })
  else
    jot.ui.float.configure(state.win, { col = col, row = row, width = w, height = h })
  end

  if is_open() then
    jot.ui.buffer.set_lines(state.buf, 0, -1, false, { line1, line2 })
    local arrow_end = 1 + #state.old_word + 4
    jot.ui.float.set_spans(state.win, 1, {
      { start = 0, len = arrow_end, fg = c.comment, bg = c.bg },
      { start = arrow_end, len = #state.new_word, fg = c.ok, bg = c.bg, bold = true },
      { start = #prompt + gap, len = #count_s, fg = c.accent, bg = c.bg },
    })
    jot.ui.float.set_spans(state.win, 2, {
      { start = 0, len = #line2, fg = c.comment, bg = c.bg },
    })
  end
  pcall(jot.editor.request_redraw)
end

local function open_rename(direct_new)
  local buf = jot.buffer.current()
  if not buf then return false end
  local word = word_at_cursor(buf)
  if not word then
    jot.notify("RenameWord: place cursor on an identifier")
    return false
  end
  if type(direct_new) == "string" and direct_new:match("%S") then
    return apply_rename(buf, word, direct_new:match("^%s*(.-)%s*$")) > 0
  end
  state.target_buf = buf
  state.old_word = word
  state.new_word = word
  state.count = count_matches(buf, word)
  paint()
  return true
end

jot.command("RenameWord", open_rename, "Whole-word rename identifier under cursor across buffer")
jot.keymap.set("n", "Space s Shift+R", function() open_rename("") end, "Rename word in buffer")

jot.word_replace = {
  rename = open_rename,
}

return jot.word_replace
