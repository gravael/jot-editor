-- Live grep (features/live_grep.lua): interactive ripgrep picker with a
-- live code preview centered on each match, bound to Space f / and :LiveGrep.

local fs = require("jot.lib.fs")

local MAX_RESULTS = 120
local DEBOUNCE_MS = 90

local state = {
  win = nil,
  buf = nil,
  query = "",
  root = "",
  results = {},
  selected = 1,
  req_seq = 0,
  searching = false,
  pending_timer = false,
  preview_cache = {},
}

local function shell_quote(s)
  return "'" .. tostring(s):gsub("'", "'\\''") .. "'"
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
    match = pick("string", "fg", 3),
    border = pick("panel_border", "fg", 8),
    sel_fg = pick("selection", "fg", 0),
    sel_bg = pick("selection", "bg", 6),
  }
end

local function resolve_root()
  local ok, ws = pcall(jot.workspace.path)
  if ok and type(ws) == "string" and ws ~= "" and ws ~= "." and fs.is_absolute(ws) then
    return fs.normalize(ws)
  end
  local ok2, file = pcall(jot.buffer.current_file)
  if ok2 and type(file) == "string" and file ~= "" and fs.is_absolute(file) then
    local p = fs.parent(file)
    if p and p ~= "" then
      return fs.normalize(p)
    end
  end
  return os.getenv("PWD") or "."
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

local function is_open()
  return state.win ~= nil and jot.ui.float.is_valid(state.win)
end

local function close_grep()
  state.req_seq = state.req_seq + 1
  if state.win then
    pcall(jot.ui.float.close, state.win, true)
  end
  if state.buf then
    pcall(jot.ui.buffer.delete, state.buf)
  end
  state.win = nil
  state.buf = nil
  state.query = ""
  state.results = {}
  state.selected = 1
  state.searching = false
  state.preview_cache = {}
  pcall(jot.editor.request_redraw)
end

local function read_file_lines(abs_path)
  if state.preview_cache[abs_path] then
    return state.preview_cache[abs_path]
  end
  -- Prefer live open buffer contents so unsaved edits appear in preview.
  local list = jot.buffer.list() or {}
  for _, b in ipairs(list) do
    if b.path == abs_path then
      local lines = jot.buffer.lines(b.index)
      if type(lines) == "table" then
        state.preview_cache[abs_path] = lines
        return lines
      end
    end
  end
  local ok, raw = pcall(jot.file.read, abs_path)
  if not ok or type(raw) ~= "string" then
    return {}
  end
  local lines = {}
  for line in (raw .. "\n"):gmatch("(.-)\n") do
    lines[#lines + 1] = line:gsub("\r$", "")
  end
  state.preview_cache[abs_path] = lines
  return lines
end

local paint_grep

local function run_search()
  local q = state.query
  state.req_seq = state.req_seq + 1
  local seq = state.req_seq
  if #q < 1 then
    state.results = {}
    state.selected = 1
    state.searching = false
    paint_grep()
    return
  end
  state.searching = true
  paint_grep()
  local root = state.root
  local cmd = string.format(
    "rg --vimgrep --no-heading --smart-case --fixed-strings --max-count 20 -- %s . 2>/dev/null | head -n %d",
    shell_quote(q),
    MAX_RESULTS
  )
  jot.job.capture(cmd, root, function(res)
    if seq ~= state.req_seq or not is_open() then
      return
    end
    state.searching = false
    local out = (res and type(res.output) == "string") and res.output or ""
    local parsed = {}
    for line in (out .. "\n"):gmatch("(.-)\n") do
      local rel, lno, col, text = line:match("^([^:]+):(%d+):(%d+):(.*)$")
      if rel and lno then
        rel = rel:gsub("^%./", "")
        local abs = fs.is_absolute(rel) and rel or fs.join(root, rel)
        parsed[#parsed + 1] = {
          rel = rel,
          abs = abs,
          line = tonumber(lno) or 1,
          col = tonumber(col) or 1,
          text = (text or ""):gsub("^%s+", ""),
        }
      end
    end
    state.results = parsed
    state.selected = 1
    paint_grep()
  end)
end

local function schedule_search()
  if state.pending_timer then
    return
  end
  state.pending_timer = true
  if jot.timer and type(jot.timer.set_timeout) == "function" then
    jot.timer.set_timeout(DEBOUNCE_MS, function()
      state.pending_timer = false
      if is_open() then
        run_search()
      end
    end)
  else
    state.pending_timer = false
    run_search()
  end
end

local function handle_key(ev)
  local key = ev.key or 0
  if key == 27 or is_ctrl_letter(ev, 99) then
    close_grep()
    return true
  end
  if key == 13 or key == 10 then
    local hit = state.results[state.selected]
    close_grep()
    if hit then
      jot.file.open(hit.abs)
      jot.cursor.set(hit.line, hit.col)
      pcall(jot.editor.request_redraw)
    end
    return true
  end
  if key == 1009 or is_ctrl_letter(ev, 110) or is_ctrl_letter(ev, 106) then
    if #state.results > 0 then
      state.selected = (state.selected % #state.results) + 1
      paint_grep()
    end
    return true
  end
  if key == 1008 or is_ctrl_letter(ev, 112) or is_ctrl_letter(ev, 107) then
    if #state.results > 0 then
      state.selected = ((state.selected - 2) % #state.results) + 1
      paint_grep()
    end
    return true
  end
  if is_ctrl_letter(ev, 117) then
    if state.query ~= "" then
      state.query = ""
      run_search()
    end
    return true
  end
  if key == 8 or key == 127 then
    if #state.query > 0 then
      state.query = state.query:sub(1, #state.query - 1)
      schedule_search()
      paint_grep()
    end
    return true
  end
  if type(ev.char) == "string" and #ev.char == 1 then
    state.query = state.query .. ev.char
    schedule_search()
    paint_grep()
    return true
  end
  return true
end

paint_grep = function()
  local vp = jot.viewport.info() or {}
  local win_w = (vp.window and vp.window.width) or 100
  local win_h = (vp.window and vp.window.height) or 30
  local w = math.max(50, math.min(108, math.floor(win_w * 0.85)))
  local h = math.max(12, math.min(24, math.floor(win_h * 0.72)))
  local col = math.max(0, math.floor((win_w - w) / 2))
  local row = math.max(0, math.floor((win_h - h) / 2))
  local inner_w = w - 2
  local inner_h = h - 2
  local show_preview = inner_w >= 58
  local left_w = show_preview and math.floor(inner_w * 0.46) or inner_w
  local right_w = show_preview and (inner_w - left_w - 1) or 0
  local list_rows = math.max(1, inner_h - 2)

  local c = palette()
  local lines = {}
  local spans = {}

  local status = state.searching and "searching... " or string.format("%d hit%s ", #state.results, #state.results == 1 and "" or "s")
  local prompt = state.query ~= "" and (" " .. trunc(state.query, inner_w - #status - 4))
    or " type to grep project"
  local gap = math.max(1, inner_w - #prompt - #status)
  lines[1] = prompt .. string.rep(" ", gap) .. status
  spans[1] = {
    { start = 0, len = #prompt, fg = state.query ~= "" and c.fg or c.comment, bg = c.bg },
    { start = #prompt + gap, len = #status, fg = c.comment, bg = c.bg },
  }

  if show_preview then
    lines[2] = string.rep("─", left_w) .. "┬" .. string.rep("─", right_w)
  else
    lines[2] = string.rep("─", inner_w)
  end
  spans[2] = { { start = 0, len = #lines[2], fg = c.border, bg = c.bg } }

  local hit = state.results[state.selected]
  local preview_lines = {}
  local preview_start = 1
  if show_preview and hit then
    local all = read_file_lines(hit.abs)
    preview_start = math.max(1, hit.line - math.floor(list_rows / 2))
    for i = 0, list_rows - 1 do
      preview_lines[i + 1] = all[preview_start + i]
    end
  end

  local scroll = 0
  if state.selected > list_rows then
    scroll = state.selected - list_rows
  end

  for i = 1, list_rows do
    local line_idx = i + 2
    local item = state.results[scroll + i]
    local is_sel = item ~= nil and (scroll + i) == state.selected
    local left_text
    if item then
      local label = string.format("%s %s:%d %s", is_sel and ">" or " ", item.rel, item.line, item.text)
      left_text = pad_right(trunc(label, left_w), left_w)
    elseif i == 1 and state.query ~= "" and not state.searching then
      left_text = pad_right("  No matches", left_w)
    else
      left_text = string.rep(" ", left_w)
    end

    local row_spans = {}
    if is_sel then
      row_spans[#row_spans + 1] = { start = 0, len = #left_text, fg = c.sel_fg, bg = c.sel_bg, bold = true }
    elseif item then
      row_spans[#row_spans + 1] = { start = 0, len = #left_text, fg = c.fg, bg = c.bg }
    else
      row_spans[#row_spans + 1] = { start = 0, len = #left_text, fg = c.comment, bg = c.bg }
    end

    if show_preview then
      local pline = preview_lines[i]
      local lno = preview_start + i - 1
      local is_hit_line = hit ~= nil and lno == hit.line
      local ptext = pline and string.format("%4d %s", lno, trunc(pline:gsub("\t", "  "), math.max(0, right_w - 5))) or ""
      ptext = pad_right(ptext, right_w)
      local bar_start = #left_text
      lines[line_idx] = left_text .. "│" .. ptext
      row_spans[#row_spans + 1] = { start = bar_start, len = #"│", fg = c.border, bg = c.bg }
      if is_hit_line then
        row_spans[#row_spans + 1] = { start = bar_start + #"│", len = #ptext, fg = c.match, bg = c.sel_bg, bold = true }
      else
        row_spans[#row_spans + 1] = { start = bar_start + #"│", len = #ptext, fg = c.comment, bg = c.bg }
      end
    else
      lines[line_idx] = left_text
    end
    spans[line_idx] = row_spans
  end

  local title = " Live Grep "
  local footer = "Enter open  Ctrl+N/P move  Ctrl+U clear  Esc/Ctrl+C quit"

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
      zindex = 67,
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
    jot.ui.float.configure(state.win, {
      col = col,
      row = row,
      width = w,
      height = h,
      title = title,
      footer = footer,
    })
  end

  if is_open() then
    jot.ui.buffer.set_lines(state.buf, 0, -1, false, lines)
    for line_idx, row_spans in pairs(spans) do
      jot.ui.float.set_spans(state.win, line_idx, row_spans)
    end
  end
  pcall(jot.editor.request_redraw)
end

local function open_grep(initial_query)
  if is_open() then
    close_grep()
    return
  end
  state.root = resolve_root()
  state.query = type(initial_query) == "string" and initial_query or ""
  state.results = {}
  state.selected = 1
  state.searching = false
  state.preview_cache = {}
  paint_grep()
  if state.query ~= "" then
    run_search()
  end
end

jot.command("LiveGrep", function(arg) open_grep(arg) end, "Interactive ripgrep project search with preview")
jot.keymap.set("n", "Space f /", function() open_grep("") end, "Live grep")

jot.live_grep = {
  open = open_grep,
  close = close_grep,
}

return jot.live_grep
