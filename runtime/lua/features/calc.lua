-- Inline expression evaluator & calculator float (features/calc.lua):
-- evaluates math expressions inline (Space r e / :EvalLine) or inside an
-- interactive calculator float (Space r c / :Calc).

local state = {
  win = nil,
  buf = nil,
  expr = "",
  history = {},
}

local function make_env()
  return {
    abs = math.abs, acos = math.acos, asin = math.asin, atan = math.atan,
    ceil = math.ceil, cos = math.cos, deg = math.deg, exp = math.exp,
    floor = math.floor, fmod = math.fmod, log = math.log, max = math.max,
    min = math.min, modf = math.modf, pi = math.pi, pow = math.pow,
    rad = math.rad, sin = math.sin, sqrt = math.sqrt, tan = math.tan,
    hex = function(n) return string.format("0x%x", math.floor(n)) end,
    bin = function(n)
      n = math.floor(n)
      if n == 0 then return "0b0" end
      local bits = {}
      local v = math.abs(n)
      while v > 0 do
        bits[#bits + 1] = tostring(v % 2)
        v = math.floor(v / 2)
      end
      return (n < 0 and "-0b" or "0b") .. table.concat(bits):reverse()
    end,
    math = math,
  }
end

local function format_result(val)
  if type(val) == "number" then
    if val ~= val then return "nan" end
    if math.floor(val) == val and math.abs(val) < 1e15 then
      return string.format("%d", val)
    end
    return string.format("%.10g", val)
  end
  return tostring(val)
end

local function eval_expr(expr)
  if type(expr) ~= "string" then return nil, "empty" end
  local clean = expr:match("^%s*(.-)%s*$")
  if clean == "" then return nil, "empty" end
  -- Allow optional trailing '=' so typing `2 + 2 =` evaluates cleanly.
  clean = clean:gsub("%s*=%s*$", "")
  local fn, err = loadstring("return (" .. clean .. ")")
  if not fn then
    return nil, err
  end
  setfenv(fn, make_env())
  local ok, val = pcall(fn)
  if not ok or val == nil then
    return nil, tostring(val or "nil")
  end
  return format_result(val), nil
end

local function eval_line_or_selection()
  local sel = jot.buffer.get_selection()
  if type(sel) == "string" and sel ~= "" then
    local res, err = eval_expr(sel)
    if not res then
      jot.notify("Calc: " .. tostring(err))
      return false
    end
    jot.buffer.replace_selection(res)
    jot.notify("= " .. res)
    return true
  end
  local buf = jot.buffer.current()
  if not buf then return false end
  local row = select(1, jot.buffer.cursor()) or 1
  local line = jot.buffer.get_line(row, buf) or ""
  -- Strip leading comment prefix if user wrote e.g. `// 2 + 2` or `# 2 + 2`.
  local expr = line:gsub("^%s*[%/%#%-]+%s*", "")
  local res, err = eval_expr(expr)
  if not res then
    jot.notify("Calc: " .. tostring(err))
    return false
  end
  local updated = line:gsub("%s*=%s*[^=]*$", "") .. " = " .. res
  jot.buffer.set_line(row, updated, buf)
  jot.notify("= " .. res)
  return true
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
    result = "#66bb6a",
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

local function close_calc()
  if state.win then pcall(jot.ui.float.close, state.win, true) end
  if state.buf then pcall(jot.ui.buffer.delete, state.buf) end
  state.win = nil
  state.buf = nil
  pcall(jot.editor.request_redraw)
end

local paint

local function handle_key(ev)
  local key = ev.key or 0
  if key == 27 or key == 3 then
    close_calc()
    return true
  end
  if key == 13 or key == 10 then
    local res = eval_expr(state.expr)
    if res then
      table.insert(state.history, 1, { expr = state.expr, res = res })
      if #state.history > 20 then state.history[21] = nil end
      pcall(jot.clipboard.set, res)
      state.expr = ""
      paint()
    end
    return true
  end
  if key == 21 then -- Ctrl+U clear
    state.expr = ""
    paint()
    return true
  end
  if key == 8 or key == 127 then
    if #state.expr > 0 then
      state.expr = state.expr:sub(1, #state.expr - 1)
      paint()
    end
    return true
  end
  if type(ev.char) == "string" and #ev.char == 1 then
    state.expr = state.expr .. ev.char
    paint()
    return true
  end
  return true
end

paint = function()
  local vp = jot.viewport.info() or {}
  local win_w = (vp.window and vp.window.width) or 80
  local win_h = (vp.window and vp.window.height) or 24
  local w = math.max(44, math.min(68, win_w - 8))
  local h = math.min(14, math.max(7, #state.history + 6))
  local col = math.max(0, math.floor((win_w - w) / 2))
  local row = math.max(0, math.floor((win_h - h) / 2))
  local inner_w = w - 2
  local inner_h = h - 2

  local c = palette()
  local lines = {}
  local spans = {}

  local live = eval_expr(state.expr)
  local res_str = live and ("= " .. live .. " ") or ""
  local expr_str = " " .. state.expr
  local gap = math.max(1, inner_w - #expr_str - #res_str)
  lines[1] = pad_right(expr_str .. string.rep(" ", gap) .. res_str, inner_w)
  spans[1] = {
    { start = 0, len = #expr_str, fg = c.fg, bg = c.bg },
    { start = #expr_str + gap, len = #res_str, fg = c.result, bg = c.bg, bold = true },
  }

  lines[2] = string.rep("─", inner_w)
  spans[2] = { { start = 0, len = #lines[2], fg = c.border, bg = c.bg } }

  local hist_rows = math.max(1, inner_h - 2)
  for i = 1, hist_rows do
    local entry = state.history[i]
    if entry then
      local txt = string.format(" %s = %s", entry.expr, entry.res)
      lines[i + 2] = pad_right(txt, inner_w)
      spans[i + 2] = { { start = 0, len = #lines[i + 2], fg = c.comment, bg = c.bg } }
    elseif i == 1 then
      lines[i + 2] = pad_right(" e.g. 2^16, sqrt(144), hex(255)", inner_w)
      spans[i + 2] = { { start = 0, len = #lines[i + 2], fg = c.comment, bg = c.bg } }
    else
      lines[i + 2] = string.rep(" ", inner_w)
    end
  end

  local title = " Calculator "
  local footer = "Enter save & copy  Ctrl+U clear  Esc close"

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

local function open_calc(initial)
  if is_open() then
    close_calc()
    return
  end
  state.expr = type(initial) == "string" and initial or ""
  paint()
end

jot.command("Calc", function(arg) open_calc(arg) end, "Open interactive calculator float")
jot.command("EvalLine", eval_line_or_selection, "Evaluate math expression on cursor line or selection")
jot.keymap.set("n", "Space r c", function() open_calc("") end, "Calculator float")
jot.keymap.set({ "n", "v" }, "Space r e", eval_line_or_selection, "Evaluate expression")

jot.calc = {
  open = open_calc,
  close = close_calc,
  eval = eval_expr,
  eval_line = eval_line_or_selection,
}

return jot.calc
