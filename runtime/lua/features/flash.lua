-- Flash jump (features/flash.lua): type 1-2 chars to label visible matches and
-- teleport the cursor in one keystroke. Works in Normal and Visual modes.

local LABELS = "asdfghjklqwertyuiopzxcvbnmASDFGHJKLQWERTYUIOPZXCVBNM"

local state = {
  active = false,
  mode_handle = nil,
  query = "",
  matches = {},
  by_label = {},
  visual = false,
  anchor_line = 1,
  anchor_col = 1,
}

local function gutter_width(line_count)
  local n = math.max(1, tonumber(line_count) or 1)
  return #tostring(n) + 1
end

local function visual_col(line, byte_col, tab_size)
  local col = 0
  local limit = math.min(#line, math.max(0, byte_col - 1))
  for i = 1, limit do
    if line:byte(i) == 9 then
      col = col + (tab_size - (col % tab_size))
    else
      col = col + 1
    end
  end
  return col
end

local function close_flash()
  if not state.active then
    return
  end
  state.active = false
  state.query = ""
  state.matches = {}
  state.by_label = {}
  if state.mode_handle then
    pcall(jot.input.pop_mode, state.mode_handle)
    state.mode_handle = nil
  end
  pcall(jot.screen.redraw)
end

local function jump_to(match)
  local was_visual = state.visual
  local anchor_line = state.anchor_line
  local anchor_col = state.anchor_col
  close_flash()
  jot.cursor.set(match.line, match.col)
  if was_visual then
    pcall(jot.buffer.select, anchor_line, anchor_col, match.line, match.col)
  end
  pcall(jot.screen.redraw)
end

local function recompute()
  state.matches = {}
  state.by_label = {}
  if state.query == "" then
    return
  end
  local vp = jot.viewport.info()
  if not vp or not vp.pane or not vp.buffer then
    return
  end
  local first_line = vp.buffer.first_line or 1
  local last_line = vp.buffer.last_line or first_line
  local scroll_x = vp.buffer.scroll_x or 0
  local tab_size = tonumber(jot.config.get("tab_size", 4)) or 4
  local content_top = vp.pane.y + math.max(0, (vp.pane.height or 0) - (vp.buffer.visible_lines or 0))
  local code_x = vp.pane.x + 1 + gutter_width(vp.buffer.line_count)
  local max_x = vp.pane.x + (vp.pane.width or 0) - 1

  local q = state.query
  local case_sensitive = q:find("%u") ~= nil
  local needle = case_sensitive and q or q:lower()
  local next_chars = {}

  for lnum = first_line, last_line do
    local line = jot.buffer.get_line(lnum)
    if line and #line > 0 then
      local hay = case_sensitive and line or line:lower()
      local pos = 1
      while true do
        local s, e = hay:find(needle, pos, true)
        if not s then
          break
        end
        local vcol = visual_col(line, s, tab_size)
        local sx = code_x + (vcol - scroll_x)
        local sy = content_top + (lnum - first_line)
        if sx >= code_x and sx <= max_x then
          state.matches[#state.matches + 1] = {
            line = lnum,
            col = s,
            end_col = e,
            sx = sx,
            sy = sy,
          }
          if e < #hay then
            local ch = hay:sub(e + 1, e + 1)
            next_chars[ch] = true
            next_chars[ch:upper()] = true
          end
        end
        pos = s + 1
      end
    end
  end

  local idx = 1
  for _, m in ipairs(state.matches) do
    while idx <= #LABELS do
      local candidate = LABELS:sub(idx, idx)
      idx = idx + 1
      if not next_chars[candidate] then
        m.label = candidate
        state.by_label[candidate] = m
        break
      end
    end
  end
end

local function on_key(ev)
  if not state.active then
    return false
  end
  local key = ev.key or 0
  if key == 27 or (ev.ctrl and (ev.char == "c" or ev.char == "C" or key == 3)) then
    close_flash()
    return true
  end
  if key == 13 or key == 10 then
    if state.matches[1] then
      jump_to(state.matches[1])
    else
      close_flash()
    end
    return true
  end
  if key == 8 or key == 127 or ev.name == "Backspace" then
    if #state.query > 0 then
      state.query = state.query:sub(1, #state.query - 1)
      recompute()
      pcall(jot.screen.redraw)
    else
      close_flash()
    end
    return true
  end
  local ch = ev.char
  if type(ch) == "string" and #ch == 1 and not ev.ctrl and not ev.alt then
    if #state.query >= 1 and state.by_label[ch] then
      jump_to(state.by_label[ch])
      return true
    end
    state.query = state.query .. ch
    recompute()
    if #state.query >= 2 and #state.matches == 1 then
      jump_to(state.matches[1])
      return true
    end
    pcall(jot.screen.redraw)
    return true
  end
  return true
end

local function start_flash()
  if state.active then
    close_flash()
    return
  end
  local cur_mode = "normal"
  pcall(function() cur_mode = jot.mode.get() or "normal" end)
  state.visual = (cur_mode == "visual" or cur_mode == "visual_line")
  local line, col = jot.buffer.cursor()
  state.anchor_line = line or 1
  state.anchor_col = col or 1
  if state.visual then
    local sel = jot.buffer.selection()
    if sel and sel.active then
      state.anchor_line = sel.start_line or state.anchor_line
      state.anchor_col = sel.start_col or state.anchor_col
    end
  end
  state.active = true
  state.query = ""
  state.matches = {}
  state.by_label = {}
  state.mode_handle = jot.input.push_mode({
    name = "flash",
    on_key = on_key,
  })
  pcall(jot.screen.redraw)
end

jot.screen.on_paint(function(w, h)
  if not state.active then
    return
  end
  local qlen = #state.query
  for _, m in ipairs(state.matches) do
    if m.sx >= 0 and m.sx < w and m.sy >= 0 and m.sy < h then
      if qlen > 0 then
        local line = jot.buffer.get_line(m.line) or ""
        local matched = line:sub(m.col, m.end_col)
        jot.screen.write(m.sx, m.sy, matched, { fg = 0, bg = 11, bold = true })
      end
      if m.label then
        local lx = m.sx + math.max(0, qlen)
        if lx >= w then
          lx = m.sx
        end
        jot.screen.write(lx, m.sy, m.label, { fg = 15, bg = 196, bold = true })
      end
    end
  end
  local badge = " Flash: " .. state.query .. " (" .. tostring(#state.matches) .. ") "
  local bx = math.max(0, w - #badge - 1)
  local by = math.max(0, h - 1)
  jot.screen.write(bx, by, badge, { fg = 0, bg = 11, bold = true })
end)

jot.command("Flash", start_flash, "Jump to visible text with 1-key labels")
-- Native chord_name canonicalizes plain lowercase letters to uppercase ("S").
jot.keymap.set({ "n", "v" }, "S", start_flash, "Flash jump")
jot.keymap.set({ "n", "v" }, "Space j", start_flash, "Flash jump")

jot.flash = {
  jump = start_flash,
  cancel = close_flash,
}

return jot.flash
