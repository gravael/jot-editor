-- Git branch switcher (features/git_branches.lua): fuzzy branch picker with
-- commit subject preview, checkout, new branch creation, and delete, Space g c.

local fs = require("jot.lib.fs")

local state = {
  win = nil,
  buf = nil,
  dir = "",
  query = "",
  branches = {},
  filtered = {},
  selected = 1,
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
    current = "#66bb6a",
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

local function close_picker()
  if state.win then pcall(jot.ui.float.close, state.win, true) end
  if state.buf then pcall(jot.ui.buffer.delete, state.buf) end
  state.win = nil
  state.buf = nil
  state.query = ""
  state.branches = {}
  state.filtered = {}
  state.selected = 1
  pcall(jot.editor.request_redraw)
end

local function rebuild_filter()
  local q = state.query:lower()
  local out = {}
  for _, b in ipairs(state.branches) do
    if q == "" or b.name:lower():find(q, 1, true) or b.subject:lower():find(q, 1, true) then
      out[#out + 1] = b
    end
  end
  state.filtered = out
  state.selected = math.max(1, math.min(state.selected, math.max(1, #out)))
end

local function refresh_after_git()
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
local load_branches

local function checkout_branch(branch)
  if not branch then return end
  local cmd = "git -C " .. shell_quote(state.dir) .. " checkout " .. shell_quote(branch.name) .. " 2>&1"
  jot.job.capture(cmd, state.dir, function(res)
    if res and res.ok then
      jot.notify("Switched to branch " .. branch.name)
      refresh_after_git()
    else
      local msg = (res and res.output or "checkout failed"):gsub("\n.*", "")
      jot.notify("Git: " .. msg)
    end
  end)
end

local function create_branch(name)
  if type(name) ~= "string" or not name:match("%S") then
    jot.notify("GitBranchNew: provide a branch name")
    return
  end
  local clean = name:match("^%s*(.-)%s*$")
  local dir = resolve_dir()
  local cmd = "git -C " .. shell_quote(dir) .. " checkout -b " .. shell_quote(clean) .. " 2>&1"
  jot.job.capture(cmd, dir, function(res)
    if res and res.ok then
      jot.notify("Created and switched to " .. clean)
      refresh_after_git()
    else
      local msg = (res and res.output or "branch create failed"):gsub("\n.*", "")
      jot.notify("Git: " .. msg)
    end
  end)
end

local function delete_branch(branch)
  if not branch or branch.current then
    jot.notify("Git: cannot delete active branch")
    return
  end
  local cmd = "git -C " .. shell_quote(state.dir) .. " branch -d " .. shell_quote(branch.name) .. " 2>&1"
  jot.job.capture(cmd, state.dir, function(res)
    if res and res.ok then
      jot.notify("Deleted branch " .. branch.name)
      load_branches()
    else
      local msg = (res and res.output or "delete failed"):gsub("\n.*", "")
      jot.notify("Git: " .. msg)
    end
  end)
end

local function handle_key(ev)
  local key = ev.key or 0
  if key == 27 or is_ctrl_letter(ev, 99) then
    close_picker()
    return true
  end
  if key == 13 or key == 10 then
    local chosen = state.filtered[state.selected]
    close_picker()
    if chosen then
      checkout_branch(chosen)
    end
    return true
  end
  if key == 1009 or is_ctrl_letter(ev, 110) or is_ctrl_letter(ev, 106) then
    if #state.filtered > 0 then
      state.selected = (state.selected % #state.filtered) + 1
      paint()
    end
    return true
  end
  if key == 1008 or is_ctrl_letter(ev, 112) or is_ctrl_letter(ev, 107) then
    if #state.filtered > 0 then
      state.selected = ((state.selected - 2) % #state.filtered) + 1
      paint()
    end
    return true
  end
  if is_ctrl_letter(ev, 100) then -- Ctrl+D delete branch
    delete_branch(state.filtered[state.selected])
    return true
  end
  if is_ctrl_letter(ev, 117) then
    state.query = ""
    rebuild_filter()
    paint()
    return true
  end
  if key == 8 or key == 127 then
    if #state.query > 0 then
      state.query = state.query:sub(1, #state.query - 1)
      rebuild_filter()
      paint()
    end
    return true
  end
  if type(ev.char) == "string" and #ev.char == 1 then
    state.query = state.query .. ev.char
    rebuild_filter()
    paint()
    return true
  end
  return true
end

paint = function()
  local vp = jot.viewport.info() or {}
  local win_w = (vp.window and vp.window.width) or 100
  local win_h = (vp.window and vp.window.height) or 30
  local w = math.max(52, math.min(96, math.floor(win_w * 0.78)))
  local h = math.max(10, math.min(20, math.floor(win_h * 0.65)))
  local col = math.max(0, math.floor((win_w - w) / 2))
  local row = math.max(0, math.floor((win_h - h) / 2))
  local inner_w = w - 2
  local inner_h = h - 2
  local list_rows = math.max(1, inner_h - 2)

  local c = palette()
  local lines = {}
  local spans = {}

  local count_s = string.format("%d/%d ", #state.filtered, #state.branches)
  local prompt = state.query ~= "" and (" " .. trunc(state.query, inner_w - #count_s - 4))
    or " type to filter branches"
  local gap = math.max(1, inner_w - #prompt - #count_s)
  lines[1] = prompt .. string.rep(" ", gap) .. count_s
  spans[1] = {
    { start = 0, len = #prompt, fg = state.query ~= "" and c.fg or c.comment, bg = c.bg },
    { start = #prompt + gap, len = #count_s, fg = c.comment, bg = c.bg },
  }

  lines[2] = string.rep("─", inner_w)
  spans[2] = { { start = 0, len = #lines[2], fg = c.border, bg = c.bg } }

  local scroll = 0
  if state.selected > list_rows then
    scroll = state.selected - list_rows
  end

  local name_col_w = math.max(16, math.floor(inner_w * 0.36))
  for i = 1, list_rows do
    local b = state.filtered[scroll + i]
    local is_sel = b ~= nil and (scroll + i) == state.selected
    local lidx = i + 2
    if b then
      local left = pad_right(trunc(string.format("%s%s %s", is_sel and ">" or " ", b.current and "*" or " ", b.name), name_col_w), name_col_w)
      local right = pad_right(trunc(string.format(" %s  %s", b.age, b.subject), inner_w - name_col_w), inner_w - name_col_w)
      lines[lidx] = left .. right
      if is_sel then
        spans[lidx] = { { start = 0, len = #lines[lidx], fg = c.sel_fg, bg = c.sel_bg, bold = true } }
      else
        spans[lidx] = {
          { start = 0, len = #left, fg = b.current and c.current or c.fg, bg = c.bg, bold = b.current },
          { start = #left, len = #right, fg = c.comment, bg = c.bg },
        }
      end
    elseif i == 1 then
      lines[lidx] = pad_right(state.loading and "  Loading branches..." or "  No matching branches", inner_w)
      spans[lidx] = { { start = 0, len = #lines[lidx], fg = c.comment, bg = c.bg } }
    else
      lines[lidx] = string.rep(" ", inner_w)
    end
  end

  local title = string.format(" Git Branches (%d) ", #state.branches)
  local footer = "Enter checkout  Ctrl+N/P move  Ctrl+D delete  Esc quit"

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

load_branches = function()
  state.loading = true
  paint()
  local cmd = string.format(
    "git -C %s for-each-ref --sort=-committerdate --format='%%(HEAD)%%09%%(refname:short)%%09%%(committerdate:relative)%%09%%(contents:subject)' refs/heads/ 2>/dev/null",
    shell_quote(state.dir)
  )
  jot.job.capture(cmd, state.dir, function(res)
    if not is_open() then return end
    state.loading = false
    local out = (res and type(res.output) == "string") and res.output or ""
    local parsed = {}
    for line in (out .. "\n"):gmatch("(.-)\n") do
      local head, name, age, subj = line:match("^([^\t]*)\t([^\t]+)\t([^\t]*)\t(.*)$")
      if name then
        parsed[#parsed + 1] = {
          current = head == "*",
          name = name,
          age = age or "",
          subject = subj or "",
        }
      end
    end
    state.branches = parsed
    rebuild_filter()
    paint()
  end)
end

local function open_picker()
  if is_open() then
    close_picker()
    return
  end
  state.dir = resolve_dir()
  state.query = ""
  state.branches = {}
  state.filtered = {}
  state.selected = 1
  load_branches()
end

jot.command("GitBranches", open_picker, "Switch or delete git branches")
jot.command("GitBranchNew", create_branch, "Create and switch to a new git branch")
jot.keymap.set("n", "Space g c", open_picker, "Git branches")

jot.git_branches = {
  open = open_picker,
  close = close_picker,
  create = create_branch,
}

return jot.git_branches
