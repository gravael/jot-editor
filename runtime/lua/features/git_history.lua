-- Git file commit history (features/git_history.lua): floating two-pane
-- commit log and live diff viewer for the current file, Space g h / :GitHistory.

local fs = require("jot.lib.fs")

local MAX_COMMITS = 50

local state = {
  win = nil,
  buf = nil,
  path = "",
  dir = "",
  commits = {},
  selected = 1,
  diff_cache = {},
  diff_scroll = 0,
  loading = false,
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
    add = "#66bb6a",
    del = "#e06c75",
    hunk = "#61afef",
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

local function is_open()
  return state.win ~= nil and jot.ui.float.is_valid(state.win)
end

local function close_viewer()
  if state.win then pcall(jot.ui.float.close, state.win, true) end
  if state.buf then pcall(jot.ui.buffer.delete, state.buf) end
  state.win = nil
  state.buf = nil
  state.commits = {}
  state.diff_cache = {}
  state.selected = 1
  state.diff_scroll = 0
  pcall(jot.editor.request_redraw)
end

local paint

local function load_diff(commit)
  if not commit or state.diff_cache[commit.hash] then
    return
  end
  state.diff_cache[commit.hash] = { "Loading diff..." }
  local cmd = string.format(
    "git -C %s show --no-color --stat --patch %s -- %s 2>/dev/null",
    shell_quote(state.dir),
    shell_quote(commit.hash),
    shell_quote(state.path)
  )
  jot.job.capture(cmd, state.dir, function(res)
    if not is_open() then return end
    local out = (res and type(res.output) == "string") and res.output or ""
    local lines = {}
    for line in (out .. "\n"):gmatch("(.-)\n") do
      lines[#lines + 1] = line:gsub("\t", "  ")
    end
    if #lines == 0 then
      lines = { "(empty diff)" }
    end
    state.diff_cache[commit.hash] = lines
    paint()
  end)
end

local function handle_key(ev)
  local key = ev.key or 0
  if key == 27 or is_ctrl_letter(ev, 99) or ev.char == "q" then
    close_viewer()
    return true
  end
  if key == 1009 or is_ctrl_letter(ev, 110) or ev.char == "j" then
    if #state.commits > 0 then
      state.selected = (state.selected % #state.commits) + 1
      state.diff_scroll = 0
      load_diff(state.commits[state.selected])
      paint()
    end
    return true
  end
  if key == 1008 or is_ctrl_letter(ev, 112) or ev.char == "k" then
    if #state.commits > 0 then
      state.selected = ((state.selected - 2) % #state.commits) + 1
      state.diff_scroll = 0
      load_diff(state.commits[state.selected])
      paint()
    end
    return true
  end
  if is_ctrl_letter(ev, 100) or ev.char == "J" then -- scroll diff down
    local cur = state.commits[state.selected]
    local dlines = cur and state.diff_cache[cur.hash] or {}
    state.diff_scroll = math.min(math.max(0, #dlines - 4), state.diff_scroll + 5)
    paint()
    return true
  end
  if is_ctrl_letter(ev, 117) or ev.char == "K" then -- scroll diff up
    state.diff_scroll = math.max(0, state.diff_scroll - 5)
    paint()
    return true
  end
  if ev.char == "y" then
    local cur = state.commits[state.selected]
    if cur and jot.clipboard and type(jot.clipboard.set) == "function" then
      pcall(jot.clipboard.set, cur.hash)
      jot.notify("Copied commit " .. cur.hash)
    end
    return true
  end
  return true
end

paint = function()
  local vp = jot.viewport.info() or {}
  local win_w = (vp.window and vp.window.width) or 100
  local win_h = (vp.window and vp.window.height) or 30
  local w = math.max(56, math.min(116, math.floor(win_w * 0.88)))
  local h = math.max(12, math.min(26, math.floor(win_h * 0.78)))
  local col = math.max(0, math.floor((win_w - w) / 2))
  local row = math.max(0, math.floor((win_h - h) / 2))
  local inner_w = w - 2
  local inner_h = h - 2
  local left_w = math.floor(inner_w * 0.40)
  local right_w = inner_w - left_w - 1

  local c = palette()
  local lines = {}
  local spans = {}

  local cur = state.commits[state.selected]
  local diff_lines = (cur and state.diff_cache[cur.hash]) or {}

  local scroll = 0
  if state.selected > inner_h then
    scroll = state.selected - inner_h
  end

  for i = 1, inner_h do
    local item = state.commits[scroll + i]
    local is_sel = item ~= nil and (scroll + i) == state.selected
    local left_text
    if item then
      local row_txt = string.format("%s %s %s %s", is_sel and ">" or " ", item.hash, item.age, item.subject)
      left_text = pad_right(trunc(row_txt, left_w), left_w)
    elseif i == 1 then
      left_text = pad_right(state.loading and "  Loading history..." or "  No git history", left_w)
    else
      left_text = string.rep(" ", left_w)
    end

    local dline = diff_lines[state.diff_scroll + i] or ""
    local right_text = pad_right(trunc(dline, right_w), right_w)
    local bar_pos = #left_text
    lines[i] = left_text .. "│" .. right_text

    local row_spans = {}
    if is_sel then
      row_spans[#row_spans + 1] = { start = 0, len = #left_text, fg = c.sel_fg, bg = c.sel_bg, bold = true }
    elseif item then
      row_spans[#row_spans + 1] = { start = 0, len = #left_text, fg = c.fg, bg = c.bg }
    else
      row_spans[#row_spans + 1] = { start = 0, len = #left_text, fg = c.comment, bg = c.bg }
    end
    row_spans[#row_spans + 1] = { start = bar_pos, len = #"│", fg = c.border, bg = c.bg }

    local dfg = c.comment
    local ch = dline:sub(1, 1)
    if ch == "+" and dline:sub(1, 3) ~= "+++" then
      dfg = c.add
    elseif ch == "-" and dline:sub(1, 3) ~= "---" then
      dfg = c.del
    elseif dline:sub(1, 2) == "@@" then
      dfg = c.hunk
    elseif dline:sub(1, 6) == "commit" or dline:sub(1, 7) == "Author:" or dline:sub(1, 5) == "Date:" then
      dfg = c.accent
    end
    row_spans[#row_spans + 1] = { start = bar_pos + #"│", len = #right_text, fg = dfg, bg = c.bg }
    spans[i] = row_spans
  end

  local title = string.format(" Git History: %s (%d) ", fs.name(state.path), #state.commits)
  local footer = "j/k commit  Ctrl+D/U scroll diff  y copy hash  q/Esc close"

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
    for idx, row_spans in pairs(spans) do
      jot.ui.float.set_spans(state.win, idx, row_spans)
    end
  end
  pcall(jot.editor.request_redraw)
end

local function open_history()
  if is_open() then
    close_viewer()
    return
  end
  local path = jot.buffer.current_file()
  if type(path) ~= "string" or path == "" then
    jot.notify("GitHistory: buffer has no file path")
    return
  end
  state.path = path
  state.dir = fs.parent(path) or "."
  state.commits = {}
  state.diff_cache = {}
  state.selected = 1
  state.diff_scroll = 0
  state.loading = true
  paint()

  local cmd = string.format(
    "git -C %s log --follow -n %d --pretty=format:%%h%%x09%%cr%%x09%%s -- %s 2>/dev/null",
    shell_quote(state.dir),
    MAX_COMMITS,
    shell_quote(path)
  )
  jot.job.capture(cmd, state.dir, function(res)
    if not is_open() then return end
    state.loading = false
    local out = (res and type(res.output) == "string") and res.output or ""
    local parsed = {}
    for line in (out .. "\n"):gmatch("(.-)\n") do
      local hash, age, subject = line:match("^([^\t]+)\t([^\t]+)\t(.*)$")
      if hash then
        parsed[#parsed + 1] = { hash = hash, age = age, subject = subject }
      end
    end
    state.commits = parsed
    state.selected = 1
    if #parsed > 0 then
      load_diff(parsed[1])
    end
    paint()
  end)
end

jot.command("GitHistory", open_history, "Show commit history and diffs for current file")
jot.keymap.set("n", "Space g h", open_history, "Git file history")

jot.git_history = {
  open = open_history,
  close = close_viewer,
}

return jot.git_history
