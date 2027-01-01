-- Quick test runner float (features/quick_test.lua): auto-detects and runs
-- tests for the current file in a scrollable pass/fail float, Space r t.

local fs = require("jot.lib.fs")

local state = {
  win = nil,
  buf = nil,
  cmd = "",
  dir = "",
  lines = {},
  scroll = 0,
  running = false,
  exit_code = nil,
}

local function shell_quote(s)
  return "'" .. tostring(s):gsub("'", "'\\''") .. "'"
end

local function file_exists(path)
  local f = io.open(path, "r")
  if f then f:close(); return true end
  return false
end

local function resolve_root(path)
  local ok, ws = pcall(jot.workspace.path)
  if ok and type(ws) == "string" and ws ~= "" and ws ~= "." and fs.is_absolute(ws) then
    return fs.normalize(ws)
  end
  local p = fs.parent(path)
  return (p and p ~= "") and fs.normalize(p) or (os.getenv("PWD") or ".")
end

local function detect_test_command(path, root)
  local name = fs.name(path)
  local ext = (name:match("%.([^%.]+)$") or ""):lower()
  if ext == "py" then
    if name:match("_probe%.py$") then
      return "python3 " .. shell_quote(path), root
    end
    return "pytest -q " .. shell_quote(path) .. " 2>&1 || python3 -m unittest " .. shell_quote(path), root
  elseif ext == "go" then
    return "go test -v ./...", fs.parent(path) or root
  elseif ext == "rs" then
    return "cargo test", root
  elseif ext == "ts" or ext == "tsx" or ext == "js" or ext == "jsx" then
    if file_exists(fs.join(root, "package.json")) then
      return "npm test -- " .. shell_quote(path), root
    end
    return "node --test " .. shell_quote(path), root
  elseif ext == "lua" then
    local stem = name:gsub("%.lua$", "")
    local probe = fs.join(fs.join(root, "test"), stem .. "_probe.py")
    if file_exists(probe) then
      return "python3 " .. shell_quote(probe), root
    end
    return "lua " .. shell_quote(path), root
  elseif ext == "sh" then
    return "bash " .. shell_quote(path), root
  end
  return nil, root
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
    pass = "#66bb6a",
    fail = "#e06c75",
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

local function close_runner()
  if state.win then pcall(jot.ui.float.close, state.win, true) end
  if state.buf then pcall(jot.ui.buffer.delete, state.buf) end
  state.win = nil
  state.buf = nil
  pcall(jot.editor.request_redraw)
end

local paint
local execute_cmd

local function handle_key(ev)
  local key = ev.key or 0
  if key == 27 or key == 3 or ev.char == "q" then
    close_runner()
    return true
  end
  if ev.char == "r" then
    execute_cmd()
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
  local win_h = (vp.window and vp.window.height) or 28
  local w = math.max(54, math.min(108, math.floor(win_w * 0.84)))
  local h = math.max(10, math.min(22, math.floor(win_h * 0.70)))
  local col = math.max(0, math.floor((win_w - w) / 2))
  local row = math.max(0, math.floor((win_h - h) / 2))
  local inner_w = w - 2
  local inner_h = h - 2

  local c = palette()
  local status = state.running and "RUNNING" or (state.exit_code == 0 and "PASS" or ("FAIL (" .. tostring(state.exit_code) .. ")"))
  local status_fg = state.running and c.accent or (state.exit_code == 0 and c.pass or c.fail)

  local lines = {}
  local spans = {}
  local hdr = " [" .. status .. "] $ " .. state.cmd
  lines[1] = pad_right(hdr:sub(1, inner_w), inner_w)
  spans[1] = {
    { start = 0, len = #status + 3, fg = status_fg, bg = c.bg, bold = true },
    { start = #status + 3, len = math.max(0, #lines[1] - (#status + 3)), fg = c.comment, bg = c.bg },
  }
  lines[2] = string.rep("─", inner_w)
  spans[2] = { { start = 0, len = inner_w, fg = c.border, bg = c.bg } }

  local body_rows = math.max(1, inner_h - 2)
  for i = 1, body_rows do
    local raw = state.lines[state.scroll + i] or ""
    local clean = raw:gsub("\t", "  "):gsub("\r", "")
    lines[i + 2] = pad_right(clean:sub(1, inner_w), inner_w)
    local fg = c.fg
    local low = clean:lower()
    if low:find("pass") or low:find("ok") then
      fg = c.pass
    elseif low:find("fail") or low:find("error") or low:find("assert") then
      fg = c.fail
    end
    spans[i + 2] = { { start = 0, len = #lines[i + 2], fg = fg, bg = c.bg } }
  end

  local title = " Test Runner (" .. status .. ") "
  local footer = "r rerun  j/k scroll  q/Esc close"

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
      title_fg = status_fg,
      footer_fg = c.comment,
      on_key = handle_key,
    })
  else
    jot.ui.float.configure(state.win, { col = col, row = row, width = w, height = h, title = title, title_fg = status_fg })
  end

  if is_open() then
    jot.ui.buffer.set_lines(state.buf, 0, -1, false, lines)
    for idx, row_spans in pairs(spans) do
      jot.ui.float.set_spans(state.win, idx, row_spans)
    end
  end
  pcall(jot.editor.request_redraw)
end

execute_cmd = function()
  if state.cmd == "" then return end
  state.running = true
  state.exit_code = nil
  state.lines = { "Running..." }
  state.scroll = 0
  paint()
  jot.job.capture(state.cmd .. " 2>&1", state.dir, function(res)
    if not is_open() then return end
    state.running = false
    state.exit_code = (res and res.exit_code) or 1
    local out = (res and type(res.output) == "string") and res.output or ""
    local parsed = {}
    for line in (out .. "\n"):gmatch("(.-)\n") do
      parsed[#parsed + 1] = line
    end
    if #parsed == 0 then parsed = { "(no output)" } end
    state.lines = parsed
    paint()
  end)
end

local function run_test(custom_cmd)
  local path = jot.buffer.current_file() or ""
  local root = resolve_root(path)
  if type(custom_cmd) == "string" and custom_cmd:match("%S") then
    state.cmd = custom_cmd:match("^%s*(.-)%s*$")
    state.dir = root
  else
    if path == "" then
      jot.notify("RunTest: save file or pass :RunTest <cmd>")
      return false
    end
    local cmd, dir = detect_test_command(path, root)
    if not cmd then
      jot.notify("RunTest: no runner for " .. fs.name(path))
      return false
    end
    state.cmd = cmd
    state.dir = dir
  end
  execute_cmd()
  return true
end

jot.command("RunTest", run_test, "Run test suite for current file (or custom command)")
jot.keymap.set("n", "Space r t", function() run_test("") end, "Run test for file")

jot.quick_test = {
  run = run_test,
  close = close_runner,
}

return jot.quick_test
