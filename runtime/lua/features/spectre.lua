-- Project search & replace (features/spectre.lua): floating ripgrep-backed
-- multi-file search and replace with live -/+ diff preview, Space f x / :Spectre.

local fs = require("jot.lib.fs")

local MAX_MATCHES = 150
local DEBOUNCE_MS = 100

local state = {
  win = nil,
  buf = nil,
  root = "",
  find = "",
  replace = "",
  focus = "find", -- "find" or "replace"
  matches = {},
  selected = 1,
  req_seq = 0,
  searching = false,
  pending_timer = false,
}

local function shell_quote(s)
  return "'" .. tostring(s):gsub("'", "'\\''") .. "'"
end

local function escape_lua_pattern(s)
  return (s:gsub("([%(%)%.%%%+%-%*%?%[%]%^%$])", "%%%1"))
end

local function literal_replace_all(line, needle, repl)
  if needle == "" then
    return line, 0
  end
  local pat = escape_lua_pattern(needle)
  local safe_repl = repl:gsub("%%", "%%%%")
  return line:gsub(pat, safe_repl)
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

local function close_panel()
  state.req_seq = state.req_seq + 1
  if state.win then pcall(jot.ui.float.close, state.win, true) end
  if state.buf then pcall(jot.ui.buffer.delete, state.buf) end
  state.win = nil
  state.buf = nil
  state.matches = {}
  state.selected = 1
  state.searching = false
  pcall(jot.editor.request_redraw)
end

local paint

local function run_search()
  local q = state.find
  state.req_seq = state.req_seq + 1
  local seq = state.req_seq
  if #q < 1 then
    state.matches = {}
    state.selected = 1
    state.searching = false
    paint()
    return
  end
  state.searching = true
  paint()
  local root = state.root
  local cmd = string.format(
    "rg --vimgrep --no-heading --fixed-strings --max-count 40 -- %s . 2>/dev/null | head -n %d",
    shell_quote(q),
    MAX_MATCHES
  )
  jot.job.capture(cmd, root, function(res)
    if seq ~= state.req_seq or not is_open() then
      return
    end
    state.searching = false
    local out = (res and type(res.output) == "string") and res.output or ""
    local seen_lines = {}
    local parsed = {}
    for line in (out .. "\n"):gmatch("(.-)\n") do
      local rel, lno, col, text = line:match("^([^:]+):(%d+):(%d+):(.*)$")
      if rel and lno then
        rel = rel:gsub("^%./", "")
        local abs = fs.is_absolute(rel) and rel or fs.join(root, rel)
        local key = abs .. ":" .. lno
        if not seen_lines[key] then
          seen_lines[key] = true
          parsed[#parsed + 1] = {
            rel = rel,
            abs = abs,
            line = tonumber(lno) or 1,
            col = tonumber(col) or 1,
            text = text or "",
          }
        end
      end
    end
    state.matches = parsed
    state.selected = math.max(1, math.min(state.selected, math.max(1, #parsed)))
    paint()
  end)
end

local function schedule_search()
  if state.pending_timer then return end
  state.pending_timer = true
  if jot.timer and type(jot.timer.set_timeout) == "function" then
    jot.timer.set_timeout(DEBOUNCE_MS, function()
      state.pending_timer = false
      if is_open() then run_search() end
    end)
  else
    state.pending_timer = false
    run_search()
  end
end

local function sync_open_buffer_line(abs_path, line_no, new_text)
  local list = jot.buffer.list() or {}
  for _, b in ipairs(list) do
    if b.path == abs_path then
      pcall(jot.buffer.set_line, line_no, new_text, b.index)
      return true
    end
  end
  return false
end

local function replace_in_file(abs_path, target_lines)
  local ok, raw = pcall(jot.file.read, abs_path)
  if not ok or type(raw) ~= "string" then
    return 0
  end
  local trailing_nl = raw:sub(-1) == "\n"
  local lines = {}
  for line in (raw .. "\n"):gmatch("(.-)\n") do
    lines[#lines + 1] = line
  end
  if trailing_nl and #lines > 0 and lines[#lines] == "" then
    lines[#lines] = nil
  end

  local changed = 0
  for _, lno in ipairs(target_lines) do
    if lines[lno] then
      local updated, count = literal_replace_all(lines[lno], state.find, state.replace)
      if count > 0 then
        lines[lno] = updated
        changed = changed + count
        sync_open_buffer_line(abs_path, lno, updated)
      end
    end
  end
  if changed > 0 then
    local body = table.concat(lines, "\n") .. (trailing_nl and "\n" or "")
    pcall(jot.file.write, abs_path, body)
  end
  return changed
end

local function apply_selected()
  local m = state.matches[state.selected]
  if not m or state.find == "" then return end
  local n = replace_in_file(m.abs, { m.line })
  jot.notify(string.format("Spectre: replaced %d occurrence%s in %s", n, n == 1 and "" or "s", m.rel))
  run_search()
end

local function apply_all()
  if state.find == "" or #state.matches == 0 then return end
  local by_file = {}
  local file_order = {}
  for _, m in ipairs(state.matches) do
    if not by_file[m.abs] then
      by_file[m.abs] = {}
      file_order[#file_order + 1] = m.abs
    end
    local bucket = by_file[m.abs]
    bucket[#bucket + 1] = m.line
  end
  local total = 0
  for _, abs in ipairs(file_order) do
    total = total + replace_in_file(abs, by_file[abs])
  end
  jot.notify(string.format("Spectre: replaced %d occurrence%s across %d file%s",
    total, total == 1 and "" or "s", #file_order, #file_order == 1 and "" or "s"))
  run_search()
end

local function handle_key(ev)
  local key = ev.key or 0
  if key == 27 or is_ctrl_letter(ev, 99) then
    close_panel()
    return true
  end
  if key == 9 then -- Tab switches between Find and Replace inputs
    state.focus = state.focus == "find" and "replace" or "find"
    paint()
    return true
  end
  if key == 13 or key == 10 then
    local m = state.matches[state.selected]
    close_panel()
    if m then
      jot.file.open(m.abs)
      jot.cursor.set(m.line, m.col)
      pcall(jot.editor.request_redraw)
    end
    return true
  end
  if is_ctrl_letter(ev, 114) then -- Ctrl+R: replace selected line
    apply_selected()
    return true
  end
  if is_ctrl_letter(ev, 97) then -- Ctrl+A: replace all matches
    apply_all()
    return true
  end
  if key == 1009 or is_ctrl_letter(ev, 110) or is_ctrl_letter(ev, 106) then
    if #state.matches > 0 then
      state.selected = (state.selected % #state.matches) + 1
      paint()
    end
    return true
  end
  if key == 1008 or is_ctrl_letter(ev, 112) or is_ctrl_letter(ev, 107) then
    if #state.matches > 0 then
      state.selected = ((state.selected - 2) % #state.matches) + 1
      paint()
    end
    return true
  end
  if is_ctrl_letter(ev, 117) then
    if state.focus == "find" then
      state.find = ""
      run_search()
    else
      state.replace = ""
      paint()
    end
    return true
  end
  if key == 8 or key == 127 then
    if state.focus == "find" then
      if #state.find > 0 then
        state.find = state.find:sub(1, #state.find - 1)
        schedule_search()
        paint()
      end
    else
      if #state.replace > 0 then
        state.replace = state.replace:sub(1, #state.replace - 1)
        paint()
      end
    end
    return true
  end
  if type(ev.char) == "string" and #ev.char == 1 then
    if state.focus == "find" then
      state.find = state.find .. ev.char
      schedule_search()
    else
      state.replace = state.replace .. ev.char
    end
    paint()
    return true
  end
  return true
end

paint = function()
  local vp = jot.viewport.info() or {}
  local win_w = (vp.window and vp.window.width) or 100
  local win_h = (vp.window and vp.window.height) or 30
  local w = math.max(54, math.min(108, math.floor(win_w * 0.85)))
  local h = math.max(14, math.min(26, math.floor(win_h * 0.76)))
  local col = math.max(0, math.floor((win_w - w) / 2))
  local row = math.max(0, math.floor((win_h - h) / 2))
  local inner_w = w - 2
  local inner_h = h - 2

  local c = palette()
  local lines = {}
  local spans = {}

  local find_marker = state.focus == "find" and ">" or " "
  local repl_marker = state.focus == "replace" and ">" or " "
  local status = state.searching and "searching..." or string.format("%d match%s", #state.matches, #state.matches == 1 and "" or "es")

  local f_prefix = string.format("%s Find:    ", find_marker)
  local f_val = trunc(state.find, math.max(1, inner_w - #f_prefix - #status - 2))
  local f_gap = math.max(1, inner_w - #f_prefix - #f_val - #status - 1)
  lines[1] = f_prefix .. f_val .. string.rep(" ", f_gap) .. status .. " "
  spans[1] = {
    { start = 0, len = #f_prefix, fg = state.focus == "find" and c.accent or c.comment, bg = c.bg, bold = state.focus == "find" },
    { start = #f_prefix, len = #f_val, fg = c.fg, bg = c.bg },
    { start = #f_prefix + #f_val + f_gap, len = #status, fg = c.comment, bg = c.bg },
  }

  local r_prefix = string.format("%s Replace: ", repl_marker)
  local r_val = trunc(state.replace, math.max(1, inner_w - #r_prefix - 1))
  lines[2] = pad_right(r_prefix .. r_val, inner_w)
  spans[2] = {
    { start = 0, len = #r_prefix, fg = state.focus == "replace" and c.accent or c.comment, bg = c.bg, bold = state.focus == "replace" },
    { start = #r_prefix, len = #r_val, fg = c.add, bg = c.bg },
  }

  lines[3] = string.rep("─", inner_w)
  spans[3] = { { start = 0, len = #lines[3], fg = c.border, bg = c.bg } }

  local body_rows = math.max(2, inner_h - 3)
  -- Each match takes 3 rows (header, -old, +new) when fits, else compact 2 rows.
  local per_item = 3
  local visible_items = math.max(1, math.floor(body_rows / per_item))
  local scroll = 0
  if state.selected > visible_items then
    scroll = state.selected - visible_items
  end

  local row_idx = 4
  if #state.matches == 0 then
    local msg = state.find == "" and "  Type search text, press Tab for Replace"
      or (state.searching and "  Searching..." or "  No matches found")
    lines[row_idx] = pad_right(msg, inner_w)
    spans[row_idx] = { { start = 0, len = #lines[row_idx], fg = c.comment, bg = c.bg } }
    row_idx = row_idx + 1
  else
    for i = 1, visible_items do
      local m = state.matches[scroll + i]
      if not m then break end
      local is_sel = (scroll + i) == state.selected
      local hdr = pad_right(trunc(string.format("%s %s:%d", is_sel and ">" or " ", m.rel, m.line), inner_w), inner_w)
      lines[row_idx] = hdr
      spans[row_idx] = {
        { start = 0, len = #hdr, fg = is_sel and c.sel_fg or c.accent, bg = is_sel and c.sel_bg or c.bg, bold = is_sel },
      }
      row_idx = row_idx + 1

      if row_idx <= inner_h then
        local old_s = pad_right(trunc("  - " .. m.text:gsub("^%s+", ""), inner_w), inner_w)
        lines[row_idx] = old_s
        spans[row_idx] = { { start = 0, len = #old_s, fg = c.del, bg = c.bg } }
        row_idx = row_idx + 1
      end
      if row_idx <= inner_h then
        local replaced = literal_replace_all(m.text, state.find, state.replace)
        local new_s = pad_right(trunc("  + " .. replaced:gsub("^%s+", ""), inner_w), inner_w)
        lines[row_idx] = new_s
        spans[row_idx] = { { start = 0, len = #new_s, fg = c.add, bg = c.bg } }
        row_idx = row_idx + 1
      end
    end
  end
  while row_idx <= inner_h do
    lines[row_idx] = string.rep(" ", inner_w)
    row_idx = row_idx + 1
  end

  local title = " Search & Replace "
  local footer = "Tab field  Ctrl+R replace one  Ctrl+A replace all  Enter open  Esc quit"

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

local function open_panel(initial)
  if is_open() then
    close_panel()
    return
  end
  state.root = resolve_root()
  state.find = type(initial) == "string" and initial or ""
  state.replace = ""
  state.focus = "find"
  state.matches = {}
  state.selected = 1
  state.searching = false
  paint()
  if state.find ~= "" then
    run_search()
  end
end

jot.command("Spectre", function(arg) open_panel(arg) end, "Interactive project search and replace")
jot.command("ReplaceProject", function(arg) open_panel(arg) end, "Interactive project search and replace")
jot.keymap.set("n", "Space f x", function() open_panel("") end, "Search & replace")

jot.spectre = {
  open = open_panel,
  close = close_panel,
}

return jot.spectre
