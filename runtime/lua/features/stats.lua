-- Buffer & project stats dashboard (features/stats.lua): shows active buffer
-- metrics, memory usage, and workspace file breakdown, Space u i / :Stats.

local fs = require("jot.lib.fs")

local state = {
  win = nil,
  buf = nil,
  ws_lines = nil,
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
    ok = "#66bb6a",
    border = pick("panel_border", "fg", 8),
  }
end

local function fmt_bytes(b)
  if type(b) ~= "number" or b < 0 then return "n/a" end
  if b < 1024 then return string.format("%d B", b) end
  if b < 1024 * 1024 then return string.format("%.1f KB", b / 1024) end
  return string.format("%.1f MB", b / (1024 * 1024))
end

local function is_open()
  return state.win ~= nil and jot.ui.float.is_valid(state.win)
end

local function close_stats()
  if state.win then pcall(jot.ui.float.close, state.win, true) end
  if state.buf then pcall(jot.ui.buffer.delete, state.buf) end
  state.win = nil
  state.buf = nil
  state.ws_lines = nil
  pcall(jot.editor.request_redraw)
end

local function collect_buffer_stats()
  local buf = jot.buffer.current()
  local path = jot.buffer.current_file() or ""
  local lines = (buf and jot.buffer.lines(buf)) or {}
  local line_n = #lines
  local non_empty = 0
  local words = 0
  local chars = 0
  local tab_lines, space_lines = 0, 0
  for _, l in ipairs(lines) do
    chars = chars + #l + 1
    if l:match("%S") then non_empty = non_empty + 1 end
    for _ in l:gmatch("%S+") do words = words + 1 end
    if l:sub(1, 1) == "\t" then
      tab_lines = tab_lines + 1
    elseif l:sub(1, 2) == "  " then
      space_lines = space_lines + 1
    end
  end
  local row, col = jot.buffer.cursor()
  row = row or 1
  col = col or 1
  local pct = line_n > 0 and math.floor((row / line_n) * 100) or 0
  local ft = (buf and jot.buffer.filetype(buf)) or ""
  local mem = -1
  pcall(function() mem = jot.process.memory() end)
  local indent = tab_lines > space_lines and "tabs" or (space_lines > 0 and "spaces" or "none")
  return {
    name = path ~= "" and fs.name(path) or "[No Name]",
    filetype = ft ~= "" and ft or "plain",
    lines = line_n,
    non_empty = non_empty,
    words = words,
    bytes = math.max(0, chars - 1),
    indent = indent,
    row = row,
    col = col,
    pct = pct,
    buffers = jot.buffer.count(),
    mem = mem,
  }
end

local function pad_right(s, width)
  if #s >= width then return s:sub(1, width) end
  return s .. string.rep(" ", width - #s)
end

local paint

paint = function()
  local st = collect_buffer_stats()
  local vp = jot.viewport.info() or {}
  local win_w = (vp.window and vp.window.width) or 90
  local win_h = (vp.window and vp.window.height) or 26

  local rows = {
    { k = "File", v = st.name .. " (" .. st.filetype .. ")" },
    { k = "Lines", v = string.format("%d total  (%d non-empty)", st.lines, st.non_empty) },
    { k = "Words / Size", v = string.format("%d words  (%s)", st.words, fmt_bytes(st.bytes)) },
    { k = "Cursor", v = string.format("Ln %d, Col %d  (%d%%)", st.row, st.col, st.pct) },
    { k = "Indentation", v = st.indent },
    { k = "Editor", v = string.format("%d open buffer%s  |  RAM %s", st.buffers, st.buffers == 1 and "" or "s", fmt_bytes(st.mem)) },
  }

  local w = math.min(math.max(54, win_w - 10), 74)
  local inner_w = w - 2
  local c = palette()
  local lines = {}
  local spans = {}

  for _, r in ipairs(rows) do
    local k = pad_right(" " .. r.k, 16)
    local v = pad_right(r.v, math.max(1, inner_w - #k))
    lines[#lines + 1] = k .. v
    spans[#lines] = {
      { start = 0, len = #k, fg = c.accent, bg = c.bg, bold = true },
      { start = #k, len = #v, fg = c.fg, bg = c.bg },
    }
  end

  lines[#lines + 1] = string.rep("─", inner_w)
  spans[#lines] = { { start = 0, len = inner_w, fg = c.border, bg = c.bg } }

  if state.ws_lines then
    for _, wl in ipairs(state.ws_lines) do
      lines[#lines + 1] = pad_right(" " .. wl, inner_w)
      spans[#lines] = { { start = 0, len = #lines[#lines], fg = c.comment, bg = c.bg } }
    end
  else
    lines[#lines + 1] = pad_right(" Scanning workspace files...", inner_w)
    spans[#lines] = { { start = 0, len = #lines[#lines], fg = c.comment, bg = c.bg } }
  end

  local h = math.min(win_h - 4, #lines + 2)
  local col = math.max(0, math.floor((win_w - w) / 2))
  local row = math.max(0, math.floor((win_h - h) / 2))

  local title = " Buffer & Workspace Stats "
  local footer = "q/Esc close"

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
      on_key = function(ev)
        local key = ev.key or 0
        if key == 27 or key == 3 or ev.char == "q" then
          close_stats()
          return true
        end
        return true
      end,
    })
  else
    jot.ui.float.configure(state.win, { col = col, row = row, width = w, height = h })
  end

  if is_open() then
    jot.ui.buffer.set_lines(state.buf, 0, -1, false, lines)
    for idx, row_spans in pairs(spans) do
      jot.ui.float.set_spans(state.win, idx, row_spans)
    end
  end
  pcall(jot.editor.request_redraw)
end

local function open_stats()
  if is_open() then
    close_stats()
    return
  end
  state.ws_lines = nil
  paint()

  local ws = "."
  pcall(function()
    local p = jot.workspace.path()
    if type(p) == "string" and p ~= "" and p ~= "." then ws = p end
  end)
  if ws == "." then
    local f = jot.buffer.current_file()
    if type(f) == "string" and f ~= "" then ws = fs.parent(f) or "." end
  end
  jot.job.capture("rg --files . 2>/dev/null || find . -maxdepth 4 -type f 2>/dev/null", ws, function(res)
    if not is_open() then return end
    local out = (res and type(res.output) == "string") and res.output or ""
    local counts = {}
    local total_files = 0
    for line in (out .. "\n"):gmatch("(.-)\n") do
      if line ~= "" then
        total_files = total_files + 1
        local ext = line:match("%.([^/%.]+)$") or "(none)"
        counts[ext] = (counts[ext] or 0) + 1
      end
    end
    local sorted = {}
    for ext, n in pairs(counts) do
      sorted[#sorted + 1] = { ext = ext, n = n }
    end
    table.sort(sorted, function(a, b)
      if a.n ~= b.n then return a.n > b.n end
      return a.ext < b.ext
    end)
    local top = {}
    for i = 1, math.min(5, #sorted) do
      top[#top + 1] = string.format(".%s (%d)", sorted[i].ext, sorted[i].n)
    end
    state.ws_lines = {
      string.format("Workspace: %d files", total_files),
      #top > 0 and ("Top types: " .. table.concat(top, ", ")) or "Top types: none",
    }
    paint()
  end)
end

jot.command("Stats", open_stats, "Show buffer and workspace code metrics")
jot.keymap.set("n", "Space u i", open_stats, "Buffer & project stats")

jot.stats = {
  open = open_stats,
  close = close_stats,
  collect = collect_buffer_stats,
}

return jot.stats
