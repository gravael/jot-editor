-- Git stash manager (features/git_stash.lua): two-pane stash list and diff
-- viewer with apply, pop, drop, and quick push, Space g z / :GitStash.

local fs = require("jot.lib.fs")

local state = {
  win = nil,
  buf = nil,
  dir = "",
  stashes = {},
  selected = 1,
  diff_cache = {},
  diff_scroll = 0,
  loading = false,
}

local function shell_quote(s)
  return "'" .. tostring(s):gsub("'", "'\\''") .. "'"
end

local function resolve_dir()
  local ok, ws = pcall(jot.workspace.path)
  if ok and type(ws) == "string" and ws ~= "" and ws ~= "." and fs.is_absolute(ws) then
    return fs.normalize(ws)
  end
  local ok2, file = pcall(jot.buffer.current_file)
  if ok2 and type(file) == "string" and file ~= "" and fs.is_absolute(file) then
    local p = fs.parent(file)
    if p and p ~= "" then return fs.normalize(p) end
  end
  return os.getenv("PWD") or "."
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
  state.stashes = {}
  state.diff_cache = {}
  state.selected = 1
  state.diff_scroll = 0
  pcall(jot.editor.request_redraw)
end

local function refresh_editor()
  pcall(jot.git.refresh)
  if jot.auto_reload and type(jot.auto_reload.check) == "function" then
    pcall(jot.auto_reload.check)
  end
  if jot.git_signs and type(jot.git_signs.refresh) == "function" then
    pcall(jot.git_signs.refresh)
  end
  pcall(jot.editor.request_redraw)
end

local paint
local load_stashes

local function load_diff(item)
  if not item or state.diff_cache[item.ref] then return end
  state.diff_cache[item.ref] = { "Loading stash diff..." }
  local cmd = string.format("git -C %s stash show -p --no-color %s 2>/dev/null", shell_quote(state.dir), shell_quote(item.ref))
  jot.job.capture(cmd, state.dir, function(res)
    if not is_open() then return end
    local out = (res and type(res.output) == "string") and res.output or ""
    local lines = {}
    for line in (out .. "\n"):gmatch("(.-)\n") do
      lines[#lines + 1] = line:gsub("\t", "  ")
    end
    if #lines == 0 then lines = { "(empty stash)" } end
    state.diff_cache[item.ref] = lines
    paint()
  end)
end

local function run_stash_action(subcmd, item, verb)
  if not item then return end
  local cmd = string.format("git -C %s stash %s %s 2>&1", shell_quote(state.dir), subcmd, shell_quote(item.ref))
  jot.job.capture(cmd, state.dir, function(res)
    if res and res.ok then
      jot.notify(verb .. " " .. item.ref)
      refresh_editor()
      if is_open() then load_stashes() end
    else
      local msg = (res and res.output or (verb .. " failed")):gsub("\n.*", "")
      jot.notify("GitStash: " .. msg)
    end
  end)
end

local function save_stash(msg)
  local dir = resolve_dir()
  local extra = (type(msg) == "string" and msg:match("%S"))
    and (" -m " .. shell_quote(msg:match("^%s*(.-)%s*$")))
    or ""
  local cmd = "git -C " .. shell_quote(dir) .. " stash push" .. extra .. " 2>&1"
  jot.job.capture(cmd, dir, function(res)
    if res and res.ok then
      jot.notify("GitStash: saved changes")
      refresh_editor()
      if is_open() then load_stashes() end
    else
      local out = (res and res.output or "stash push failed"):gsub("\n.*", "")
      jot.notify("GitStash: " .. out)
    end
  end)
end

local function handle_key(ev)
  local key = ev.key or 0
  if key == 27 or is_ctrl_letter(ev, 99) or ev.char == "q" then
    close_viewer()
    return true
  end
  if key == 1009 or is_ctrl_letter(ev, 110) or ev.char == "j" then
    if #state.stashes > 0 then
      state.selected = (state.selected % #state.stashes) + 1
      state.diff_scroll = 0
      load_diff(state.stashes[state.selected])
      paint()
    end
    return true
  end
  if key == 1008 or is_ctrl_letter(ev, 112) or ev.char == "k" then
    if #state.stashes > 0 then
      state.selected = ((state.selected - 2) % #state.stashes) + 1
      state.diff_scroll = 0
      load_diff(state.stashes[state.selected])
      paint()
    end
    return true
  end
  if key == 13 or key == 10 or ev.char == "a" then
    local item = state.stashes[state.selected]
    close_viewer()
    run_stash_action("apply", item, "Applied")
    return true
  end
  if ev.char == "p" then
    local item = state.stashes[state.selected]
    close_viewer()
    run_stash_action("pop", item, "Popped")
    return true
  end
  if ev.char == "d" then
    run_stash_action("drop", state.stashes[state.selected], "Dropped")
    return true
  end
  if ev.char == "s" then
    save_stash("")
    return true
  end
  if is_ctrl_letter(ev, 100) then
    local cur = state.stashes[state.selected]
    local dlines = cur and state.diff_cache[cur.ref] or {}
    state.diff_scroll = math.min(math.max(0, #dlines - 4), state.diff_scroll + 5)
    paint()
    return true
  end
  if is_ctrl_letter(ev, 117) then
    state.diff_scroll = math.max(0, state.diff_scroll - 5)
    paint()
    return true
  end
  return true
end

paint = function()
  local vp = jot.viewport.info() or {}
  local win_w = (vp.window and vp.window.width) or 100
  local win_h = (vp.window and vp.window.height) or 30
  local w = math.max(56, math.min(114, math.floor(win_w * 0.86)))
  local h = math.max(12, math.min(24, math.floor(win_h * 0.75)))
  local col = math.max(0, math.floor((win_w - w) / 2))
  local row = math.max(0, math.floor((win_h - h) / 2))
  local inner_w = w - 2
  local inner_h = h - 2
  local left_w = math.floor(inner_w * 0.42)
  local right_w = inner_w - left_w - 1

  local c = palette()
  local lines = {}
  local spans = {}

  local cur = state.stashes[state.selected]
  local diff_lines = (cur and state.diff_cache[cur.ref]) or {}

  local scroll = 0
  if state.selected > inner_h then
    scroll = state.selected - inner_h
  end

  for i = 1, inner_h do
    local item = state.stashes[scroll + i]
    local is_sel = item ~= nil and (scroll + i) == state.selected
    local left_text
    if item then
      left_text = pad_right(trunc(string.format("%s %s %s", is_sel and ">" or " ", item.ref, item.msg), left_w), left_w)
    elseif i == 1 then
      left_text = pad_right(state.loading and "  Loading stashes..." or "  No stashes (press s to stash)", left_w)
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
    end
    row_spans[#row_spans + 1] = { start = bar_pos + #"│", len = #right_text, fg = dfg, bg = c.bg }
    spans[i] = row_spans
  end

  local title = string.format(" Git Stash (%d) ", #state.stashes)
  local footer = "Enter/a apply  p pop  d drop  s push  j/k move  q/Esc close"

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

load_stashes = function()
  state.loading = true
  state.diff_cache = {}
  paint()
  local cmd = "git -C " .. shell_quote(state.dir) .. " stash list --pretty=format:'%gd\t%s' 2>/dev/null"
  jot.job.capture(cmd, state.dir, function(res)
    if not is_open() then return end
    state.loading = false
    local out = (res and type(res.output) == "string") and res.output or ""
    local parsed = {}
    for line in (out .. "\n"):gmatch("(.-)\n") do
      local ref, msg = line:match("^([^\t]+)\t(.*)$")
      if ref then
        parsed[#parsed + 1] = { ref = ref, msg = msg or "" }
      end
    end
    state.stashes = parsed
    state.selected = math.max(1, math.min(state.selected, math.max(1, #parsed)))
    if #parsed > 0 then
      load_diff(parsed[state.selected])
    end
    paint()
  end)
end

local function open_stash()
  if is_open() then
    close_viewer()
    return
  end
  state.dir = resolve_dir()
  state.stashes = {}
  state.selected = 1
  state.diff_scroll = 0
  load_stashes()
end

jot.command("GitStash", open_stash, "Browse, apply, pop, push, or drop git stashes")
jot.command("GitStashSave", save_stash, "Push current changes to git stash")
jot.keymap.set("n", "Space g z", open_stash, "Git stash manager")

jot.git_stash = {
  open = open_stash,
  close = close_viewer,
  save = save_stash,
}

return jot.git_stash
