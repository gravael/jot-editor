-- Unsaved buffer diff & quick view toggles (features/unsaved_diff.lua):
-- Space g Shift+D / :UnsavedDiff shows a live diff between unsaved in-memory
-- buffer edits and the saved file on disk; Space u n / Space u l toggle
-- relative line numbers and word wrap.

local fs = require("jot.lib.fs")

local state = {
  win = nil,
  buf = nil,
  lines = {},
  scroll = 0,
  title = "",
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
  }
end

local function pad_right(s, width)
  if #s >= width then return s:sub(1, width) end
  return s .. string.rep(" ", width - #s)
end

local function is_open()
  return state.win ~= nil and jot.ui.float.is_valid(state.win)
end

local function close_diff()
  if state.win then pcall(jot.ui.float.close, state.win, true) end
  if state.buf then pcall(jot.ui.buffer.delete, state.buf) end
  state.win = nil
  state.buf = nil
  pcall(jot.editor.request_redraw)
end

local paint

local function handle_key(ev)
  local key = ev.key or 0
  if key == 27 or key == 3 or ev.char == "q" then
    close_diff()
    return true
  end
  if key == 1009 or ev.char == "j" then
    state.scroll = math.min(math.max(0, #state.lines - 4), state.scroll + 1)
    paint()
    return true
  end
  if key == 1008 or ev.char == "k" then
    state.scroll = math.max(0, state.scroll - 1)
    paint()
    return true
  end
  return true
end

paint = function()
  local vp = jot.viewport.info() or {}
  local win_w = (vp.window and vp.window.width) or 100
  local win_h = (vp.window and vp.window.height) or 26
  local w = math.max(50, math.min(104, math.floor(win_w * 0.82)))
  local h = math.max(8, math.min(22, math.floor(win_h * 0.72)))
  local col = math.max(0, math.floor((win_w - w) / 2))
  local row = math.max(0, math.floor((win_h - h) / 2))
  local inner_w = w - 2
  local inner_h = h - 2

  local c = palette()
  local lines = {}
  local spans = {}
  for i = 1, inner_h do
    local raw = (state.lines[state.scroll + i] or ""):gsub("\t", "  ")
    lines[i] = pad_right(raw:sub(1, inner_w), inner_w)
    local fg = c.fg
    local ch = raw:sub(1, 1)
    if ch == "+" and raw:sub(1, 3) ~= "+++" then
      fg = c.add
    elseif ch == "-" and raw:sub(1, 3) ~= "---" then
      fg = c.del
    elseif raw:sub(1, 2) == "@@" then
      fg = c.hunk
    elseif raw:sub(1, 3) == "---" or raw:sub(1, 3) == "+++" then
      fg = c.comment
    end
    spans[i] = { { start = 0, len = #lines[i], fg = fg, bg = c.bg } }
  end

  local title = " " .. state.title .. " "
  local footer = "j/k scroll  q/Esc close"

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

local function show_unsaved_diff()
  if is_open() then
    close_diff()
    return true
  end
  local buf = jot.buffer.current()
  local path = jot.buffer.current_file() or ""
  if not buf or path == "" then
    jot.notify("UnsavedDiff: buffer has no file on disk")
    return false
  end
  local buf_lines = jot.buffer.lines(buf)
  if type(buf_lines) ~= "table" then return false end
  local tmp = string.format("/tmp/jot-unsaved-%d-%d.tmp", buf, os.time() % 100000)
  pcall(jot.file.write, tmp, table.concat(buf_lines, "\n") .. "\n")
  state.title = "Unsaved Diff: " .. fs.name(path)
  state.lines = { "Computing diff..." }
  state.scroll = 0
  paint()

  local cmd = string.format("diff -u %s %s; rm -f %s", shell_quote(path), shell_quote(tmp), shell_quote(tmp))
  jot.job.capture(cmd, fs.parent(path) or ".", function(res)
    if not is_open() then return end
    local out = (res and type(res.output) == "string") and res.output or ""
    if out == "" then
      state.lines = { "(no unsaved differences from disk)" }
    else
      local parsed = {}
      for line in (out .. "\n"):gmatch("(.-)\n") do
        parsed[#parsed + 1] = line
      end
      state.lines = parsed
    end
    paint()
  end)
  return true
end

local function toggle_bool_config(key, label)
  local cur = false
  pcall(function() cur = jot.config.get_bool(key, false) end)
  local next_val = not cur
  pcall(jot.config.set, key, next_val and "true" or "false")
  pcall(jot.editor.request_redraw)
  jot.notify(label .. ": " .. (next_val and "on" or "off"))
  return next_val
end

jot.command("UnsavedDiff", show_unsaved_diff, "Show diff between unsaved buffer edits and disk")
jot.command("ToggleRelativeNumbers", function() toggle_bool_config("relative_line_numbers", "Relative numbers") end, "Toggle relative line numbers")
jot.command("ToggleWordWrap", function() toggle_bool_config("word_wrap", "Word wrap") end, "Toggle word wrap")
jot.command("Transparent", function() toggle_bool_config("transparent_background", "Transparent background") end, "Toggle transparent background")

jot.keymap.set("n", "Space g Shift+D", show_unsaved_diff, "Diff unsaved vs disk")
jot.keymap.set("n", "Space u n", function() toggle_bool_config("relative_line_numbers", "Relative numbers") end, "Toggle relative numbers")
jot.keymap.set("n", "Space u l", function() toggle_bool_config("word_wrap", "Word wrap") end, "Toggle word wrap")
jot.keymap.set("n", "Space u Shift+T", function() toggle_bool_config("transparent_background", "Transparent background") end, "Toggle transparent background")

jot.unsaved_diff = {
  open = show_unsaved_diff,
  close = close_diff,
}

return jot.unsaved_diff
