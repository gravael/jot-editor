-- Git gutter signs and hunk actions (features/git_signs.lua): shows added,
-- modified, and deleted lines in the left gutter via git diff, with ]h/[h
-- navigation, hunk preview float, in-buffer hunk reset, and hunk staging.

local fs = require("jot.lib.fs")

local PRIORITY = 35
local DEBOUNCE_MS = 120
local INSTANCE_TAG = tostring(math.floor((os.clock() * 1e6) % 1000000)) .. "-" .. tostring(os.time() % 100000)

local enabled = true
local safe_env = os.getenv("JOT_SAFE_MODE")
if safe_env and safe_env ~= "" and safe_env ~= "0" then
  enabled = false
end

local state = {
  -- Per-buffer decoration IDs we own so we never wipe other plugins' marks.
  deco_ids = {},
  -- Per-buffer parsed hunks: { old_start, old_count, new_start, new_count, kind, old_lines, new_lines, header }
  hunks = {},
  -- Watched .git/index paths -> watch id.
  watches = {},
  req_seq = {},
  pending_timer = false,
  preview_win = nil,
  preview_buf = nil,
}

local function shell_quote(s)
  return "'" .. tostring(s):gsub("'", "'\\''") .. "'"
end

local function sign_colors()
  local theme = {}
  pcall(function() theme = jot.theme.palette() or {} end)
  local function pick(slot, field, fallback)
    local v = type(theme[slot]) == "table" and theme[slot][field]
    return type(v) == "number" and v >= 0 and v or fallback
  end
  return {
    add = "#66bb6a",
    change = "#e5b567",
    delete = "#e06c75",
    fg = pick("default", "fg", -1),
    bg = pick("default", "bg", -1),
    border = pick("panel_border", "fg", 8),
    comment = pick("comment", "fg", 8),
    accent = pick("keyword", "fg", 6),
  }
end

local function clear_buf_signs(buf)
  local ids = state.deco_ids[buf]
  if ids then
    for _, id in ipairs(ids) do
      pcall(jot.decoration.delete, buf, id)
    end
  end
  state.deco_ids[buf] = {}
end

local function parse_unified_diff(diff_text)
  local hunks = {}
  if type(diff_text) ~= "string" or diff_text == "" then
    return hunks
  end
  local cur = nil
  for line in (diff_text .. "\n"):gmatch("(.-)\n") do
    local os_s, oc_s, ns_s, nc_s = line:match("^@@ %-(%d+),?(%d*) %+(%d+),?(%d*) @@")
    if os_s then
      local old_start = tonumber(os_s) or 1
      local old_count = (oc_s ~= "" and tonumber(oc_s)) or 1
      local new_start = tonumber(ns_s) or 1
      local new_count = (nc_s ~= "" and tonumber(nc_s)) or 1
      local kind = "change"
      if old_count == 0 and new_count > 0 then
        kind = "add"
      elseif new_count == 0 and old_count > 0 then
        kind = "delete"
      end
      cur = {
        old_start = old_start,
        old_count = old_count,
        new_start = new_start,
        new_count = new_count,
        kind = kind,
        header = line,
        old_lines = {},
        new_lines = {},
        diff_lines = { line },
      }
      hunks[#hunks + 1] = cur
    elseif cur then
      local prefix = line:sub(1, 1)
      if prefix == "+" and line:sub(1, 3) ~= "+++" then
        cur.new_lines[#cur.new_lines + 1] = line:sub(2)
        cur.diff_lines[#cur.diff_lines + 1] = line
      elseif prefix == "-" and line:sub(1, 3) ~= "---" then
        cur.old_lines[#cur.old_lines + 1] = line:sub(2)
        cur.diff_lines[#cur.diff_lines + 1] = line
      elseif prefix == "\\" then
        cur.diff_lines[#cur.diff_lines + 1] = line
      end
    end
  end
  return hunks
end

local function paint_hunks(buf, hunks)
  clear_buf_signs(buf)
  state.hunks[buf] = hunks
  if #hunks == 0 then
    pcall(jot.editor.request_redraw)
    return
  end
  local line_total = 0
  pcall(function() line_total = jot.buffer.line_count(buf) end)
  if line_total <= 0 then
    return
  end
  local c = sign_colors()
  local ids = {}
  for _, h in ipairs(hunks) do
    if h.kind == "delete" then
      local row = math.max(1, math.min(line_total, h.new_start > 0 and h.new_start or 1))
      local id = jot.decoration.set(buf, {
        row = row,
        col = 1,
        width = 0,
        sign = "▁",
        sign_fg = c.delete,
        priority = PRIORITY,
      })
      if id and id ~= false and id ~= 0 then
        ids[#ids + 1] = id
      end
    else
      local fg = h.kind == "add" and c.add or c.change
      local first = math.max(1, h.new_start)
      local last = math.min(line_total, first + math.max(1, h.new_count) - 1)
      for row = first, last do
        local id = jot.decoration.set(buf, {
          row = row,
          col = 1,
          width = 0,
          sign = "▎",
          sign_fg = fg,
          priority = PRIORITY,
        })
        if id and id ~= false and id ~= 0 then
          ids[#ids + 1] = id
        end
      end
    end
  end
  state.deco_ids[buf] = ids
  pcall(jot.editor.request_redraw)
end

local function ensure_git_watch(dir, refresh_fn)
  if not jot.file or type(jot.file.watch) ~= "function" then
    return
  end
  local check_cmd = "git -C " .. shell_quote(dir) .. " rev-parse --git-dir 2>/dev/null"
  jot.job.capture(check_cmd, dir, function(res)
    if not res or not res.ok or type(res.output) ~= "string" then
      return
    end
    local git_dir = res.output:gsub("%s+$", "")
    if git_dir == "" then
      return
    end
    if not fs.is_absolute(git_dir) then
      git_dir = fs.join(dir, git_dir)
    end
    local index_path = fs.join(git_dir, "index")
    if state.watches[index_path] then
      return
    end
    local wid = jot.file.watch(index_path, function()
      refresh_fn()
    end)
    if wid then
      state.watches[index_path] = wid
    end
  end)
end

local function is_enabled()
  if not enabled then
    return false
  end
  local ok, v = pcall(jot.config.get_bool, "git_signs", true)
  if ok and v == false then
    return false
  end
  return true
end

local function refresh_current()
  local buf = nil
  pcall(function() buf = jot.buffer.current() end)
  if not buf then
    return
  end
  if not is_enabled() then
    clear_buf_signs(buf)
    state.hunks[buf] = {}
    return
  end
  local path = ""
  pcall(function() path = jot.buffer.current_file() or "" end)
  if path == "" then
    clear_buf_signs(buf)
    state.hunks[buf] = {}
    return
  end
  local dir = fs.parent(path)
  if not dir or dir == "" then
    dir = "."
  end
  ensure_git_watch(dir, refresh_current)

  local seq = (state.req_seq[buf] or 0) + 1
  state.req_seq[buf] = seq

  -- Diff current in-memory buffer text against git index (or HEAD) so unsaved
  -- edits update gutter signs immediately without waiting for save.
  local buf_lines = jot.buffer.lines(buf)
  if type(buf_lines) ~= "table" then
    return
  end
  local tmp_path = string.format("/tmp/jot-gitsigns-%s-%d-%d.tmp", INSTANCE_TAG, buf, seq)
  local wrote = pcall(jot.file.write, tmp_path, table.concat(buf_lines, "\n") .. "\n")
  if not wrote then
    return
  end
  local cmd = string.format(
    "git -C %s show :./%s 2>/dev/null > %s.head && diff -u -U0 %s.head %s; rm -f %s %s.head",
    shell_quote(dir),
    shell_quote(fs.name(path)),
    shell_quote(tmp_path),
    shell_quote(tmp_path),
    shell_quote(tmp_path),
    shell_quote(tmp_path),
    shell_quote(tmp_path)
  )
  jot.job.capture(cmd, dir, function(res)
    if state.req_seq[buf] ~= seq then
      return
    end
    local out = (res and type(res.output) == "string") and res.output or ""
    local hunks = parse_unified_diff(out)
    paint_hunks(buf, hunks)
  end)
end

local function schedule_refresh()
  if state.pending_timer then
    return
  end
  state.pending_timer = true
  if jot.timer and type(jot.timer.set_timeout) == "function" then
    jot.timer.set_timeout(DEBOUNCE_MS, function()
      state.pending_timer = false
      refresh_current()
    end)
  else
    state.pending_timer = false
    refresh_current()
  end
end

local function hunk_at_cursor()
  local buf = jot.buffer.current()
  local hunks = buf and state.hunks[buf] or {}
  if #hunks == 0 then
    return nil, buf
  end
  local row = select(1, jot.buffer.cursor()) or 1
  for _, h in ipairs(hunks) do
    local start_l = math.max(1, h.new_start)
    local end_l = h.kind == "delete" and start_l or (start_l + math.max(1, h.new_count) - 1)
    if row >= start_l and row <= end_l then
      return h, buf
    end
  end
  return nil, buf
end

local function jump_hunk(delta)
  local buf = jot.buffer.current()
  local hunks = buf and state.hunks[buf] or {}
  if #hunks == 0 then
    jot.notify("GitSigns: no hunks in buffer")
    return false
  end
  local row = select(1, jot.buffer.cursor()) or 1
  local target = nil
  if delta > 0 then
    for _, h in ipairs(hunks) do
      local l = math.max(1, h.new_start)
      if l > row then
        target = l
        break
      end
    end
    if not target then
      target = math.max(1, hunks[1].new_start)
    end
  else
    for i = #hunks, 1, -1 do
      local l = math.max(1, hunks[i].new_start)
      if l < row then
        target = l
        break
      end
    end
    if not target then
      target = math.max(1, hunks[#hunks].new_start)
    end
  end
  jot.cursor.set(target, 1)
  pcall(jot.editor.request_redraw)
  return true
end

local function close_preview()
  if state.preview_win then
    pcall(jot.ui.float.close, state.preview_win, true)
  end
  if state.preview_buf then
    pcall(jot.ui.buffer.delete, state.preview_buf)
  end
  state.preview_win = nil
  state.preview_buf = nil
  pcall(jot.editor.request_redraw)
end

local function preview_hunk()
  if state.preview_win and jot.ui.float.is_valid(state.preview_win) then
    close_preview()
    return
  end
  local h = hunk_at_cursor()
  if not h then
    jot.notify("GitSigns: no hunk on cursor line")
    return
  end
  local c = sign_colors()
  local vp = jot.viewport.info() or {}
  local win_w = (vp.window and vp.window.width) or 80
  local win_h = (vp.window and vp.window.height) or 24
  local lines = {}
  local max_len = 28
  for _, l in ipairs(h.diff_lines) do
    local clean = l:gsub("\t", "  ")
    lines[#lines + 1] = clean
    if #clean > max_len then
      max_len = #clean
    end
  end
  local w = math.min(win_w - 4, math.max(32, max_len + 4))
  local h_box = math.min(math.max(4, #lines + 2), math.max(6, math.floor(win_h * 0.5)))
  local col = math.max(1, math.floor((win_w - w) / 2))
  local row = math.max(1, math.floor((win_h - h_box) / 2))

  state.preview_buf = jot.ui.buffer.create(false, true)
  state.preview_win = jot.ui.float.open(state.preview_buf, {
    relative = "editor",
    col = col,
    row = row,
    width = w,
    height = h_box,
    border = "single",
    focusable = true,
    zindex = 68,
    title = " Hunk Preview (" .. h.kind .. ") ",
    footer = "q/Esc close  r reset hunk",
    fg = c.fg,
    bg = c.bg,
    border_fg = c.border,
    title_fg = c.accent,
    footer_fg = c.comment,
    on_key = function(ev)
      local key = ev.key or 0
      if key == 27 or key == 3 or ev.char == "q" or ev.char == "p" then
        close_preview()
        return true
      end
      if ev.char == "r" then
        close_preview()
        jot.git_signs.reset_hunk()
        return true
      end
      return true
    end,
  })
  if state.preview_win then
    jot.ui.buffer.set_lines(state.preview_buf, 0, -1, false, lines)
    for idx, text in ipairs(lines) do
      local ch = text:sub(1, 1)
      local fg = c.fg
      if ch == "+" then
        fg = c.add
      elseif ch == "-" then
        fg = c.delete
      elseif ch == "@" then
        fg = c.accent
      end
      jot.ui.float.set_spans(state.preview_win, idx, {
        { start = 0, len = #text, fg = fg, bg = c.bg },
      })
    end
  end
  pcall(jot.editor.request_redraw)
end

local function reset_hunk()
  local h, buf = hunk_at_cursor()
  if not h or not buf then
    jot.notify("GitSigns: no hunk on cursor line")
    return false
  end
  if h.kind == "add" then
    local first = math.max(1, h.new_start)
    local last = first + math.max(1, h.new_count) - 1
    jot.buffer.set_lines(first, last, {}, buf)
  elseif h.kind == "delete" then
    -- Insert deleted lines back after new_start (or at line 1 when new_start == 0).
    local insert_at = h.new_start + 1
    jot.buffer.set_lines(insert_at, insert_at - 1, h.old_lines, buf)
  else
    local first = math.max(1, h.new_start)
    local last = first + math.max(1, h.new_count) - 1
    jot.buffer.set_lines(first, last, h.old_lines, buf)
  end
  jot.notify("GitSigns: hunk reset")
  refresh_current()
  return true
end

local function stage_file()
  local path = jot.buffer.current_file()
  if type(path) ~= "string" or path == "" then
    return
  end
  local dir = fs.parent(path) or "."
  jot.job.capture("git -C " .. shell_quote(dir) .. " add " .. shell_quote(path), dir, function(res)
    if res and res.ok then
      jot.notify("GitSigns: staged " .. fs.name(path))
      refresh_current()
    else
      jot.notify("GitSigns: stage failed")
    end
  end)
end

local function toggle_signs()
  enabled = not enabled
  refresh_current()
  jot.notify("GitSigns: " .. (enabled and "on" or "off"))
end

jot.autocmd("EditorEnter", function() schedule_refresh() end)
jot.autocmd("BufEnter", function() schedule_refresh() end)
jot.autocmd("BufSave", function() schedule_refresh() end)
jot.autocmd("BufChange", function() schedule_refresh() end)
jot.autocmd("FocusGained", function() schedule_refresh() end)
jot.autocmd("ColorScheme", function() schedule_refresh() end)

jot.command("GitSigns", toggle_signs, "Toggle git gutter signs")
jot.command("GitSignsRefresh", refresh_current, "Refresh git gutter signs")
jot.command("GitHunkNext", function() jump_hunk(1) end, "Jump to next git hunk")
jot.command("GitHunkPrev", function() jump_hunk(-1) end, "Jump to previous git hunk")
jot.command("GitHunkPreview", preview_hunk, "Preview git hunk at cursor")
jot.command("GitHunkReset", reset_hunk, "Reset git hunk at cursor in buffer")
jot.command("GitHunkStage", stage_file, "Stage current file changes")

jot.keymap.set("n", "] h", function() jump_hunk(1) end, "Next git hunk")
jot.keymap.set("n", "[ h", function() jump_hunk(-1) end, "Previous git hunk")
jot.keymap.set("n", "Space g p", preview_hunk, "Preview git hunk")
jot.keymap.set("n", "Space g r", reset_hunk, "Reset git hunk")
jot.keymap.set("n", "Space g a", stage_file, "Stage file")

jot.git_signs = {
  refresh = refresh_current,
  toggle = toggle_signs,
  next_hunk = function() return jump_hunk(1) end,
  prev_hunk = function() return jump_hunk(-1) end,
  preview_hunk = preview_hunk,
  reset_hunk = reset_hunk,
  hunks = function(buf)
    local b = buf or jot.buffer.current()
    return b and state.hunks[b] or {}
  end,
}

return jot.git_signs
