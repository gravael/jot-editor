-- Extract expression to variable (features/extract_var.lua): extracts visual
-- selection (or RHS expression on cursor line) into a language-appropriate
-- variable declaration directly above, Space c e / :ExtractVar [name].

local state = {
  win = nil,
  buf = nil,
  target_buf = nil,
  row = 1,
  expr = "",
  start_col = 1,
  end_col = 1,
  name = "val",
}

local function decl_for(ft, indent, name, expr)
  ft = (ft or ""):gsub("^%.", ""):lower()
  if ft == "py" or ft == "python" then
    return indent .. name .. " = " .. expr
  elseif ft == "lua" then
    return indent .. "local " .. name .. " = " .. expr
  elseif ft == "js" or ft == "jsx" or ft == "ts" or ft == "tsx" or ft == "javascript" or ft == "typescript" then
    return indent .. "const " .. name .. " = " .. expr .. ";"
  elseif ft == "rs" or ft == "rust" then
    return indent .. "let " .. name .. " = " .. expr .. ";"
  elseif ft == "go" then
    return indent .. name .. " := " .. expr
  elseif ft == "cpp" or ft == "cc" or ft == "cxx" or ft == "hpp" or ft == "h" then
    return indent .. "const auto " .. name .. " = " .. expr .. ";"
  end
  return indent .. name .. " = " .. expr
end

local function apply_extract(buf, row, start_col, end_col, expr, var_name)
  if not buf or var_name == "" or expr == "" then return false end
  local line = jot.buffer.get_line(row, buf) or ""
  local indent = line:match("^(%s*)") or ""
  local ft = jot.buffer.filetype(buf) or ""
  local decl = decl_for(ft, indent, var_name, expr)
  local replaced = line:sub(1, start_col - 1) .. var_name .. line:sub(end_col + 1)
  jot.buffer.set_lines(row, row, { decl, replaced }, buf)
  pcall(jot.buffer.clear_selection, buf)
  jot.cursor.set(row, #indent + 1)
  jot.notify("Extracted variable '" .. var_name .. "'")
  return true
end

local function is_ctrl_letter(ev, lower_byte)
  local key = ev.key or 0
  local ctrl_code = lower_byte - 96
  return key == ctrl_code or (ev.ctrl and (key == lower_byte or key == lower_byte - 32))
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
    ok = "#66bb6a",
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

local function close_prompt()
  if state.win then pcall(jot.ui.float.close, state.win, true) end
  if state.buf then pcall(jot.ui.buffer.delete, state.buf) end
  state.win = nil
  state.buf = nil
  pcall(jot.editor.request_redraw)
end

local paint

local function handle_key(ev)
  local key = ev.key or 0
  if key == 27 or is_ctrl_letter(ev, 99) then
    close_prompt()
    return true
  end
  if key == 13 or key == 10 then
    local name = state.name:match("^%s*(.-)%s*$")
    local b, r, sc, ec, expr = state.target_buf, state.row, state.start_col, state.end_col, state.expr
    close_prompt()
    if name ~= "" then
      apply_extract(b, r, sc, ec, expr, name)
    end
    return true
  end
  if is_ctrl_letter(ev, 117) then
    state.name = ""
    paint()
    return true
  end
  if key == 8 or key == 127 then
    if #state.name > 0 then
      state.name = state.name:sub(1, #state.name - 1)
      paint()
    end
    return true
  end
  if type(ev.char) == "string" and #ev.char == 1 then
    state.name = state.name .. ev.char
    paint()
    return true
  end
  return true
end

paint = function()
  local vp = jot.viewport.info() or {}
  local win_w = (vp.window and vp.window.width) or 90
  local win_h = (vp.window and vp.window.height) or 24
  local w = math.max(44, math.min(68, win_w - 8))
  local h = 4
  local col = math.max(0, math.floor((win_w - w) / 2))
  local row = math.max(0, math.floor((win_h - h) / 2))
  local inner_w = w - 2

  local c = palette()
  local prefix = " Name: "
  local line1 = pad_right(prefix .. state.name, inner_w)
  local preview = " Expr: " .. state.expr:sub(1, math.max(1, inner_w - 8))
  local line2 = pad_right(preview, inner_w)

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
      title = " Extract Variable ",
      fg = c.fg,
      bg = c.bg,
      border_fg = c.border,
      title_fg = c.accent,
      on_key = handle_key,
    })
  else
    jot.ui.float.configure(state.win, { col = col, row = row, width = w, height = h })
  end

  if is_open() then
    jot.ui.buffer.set_lines(state.buf, 0, -1, false, { line1, line2 })
    jot.ui.float.set_spans(state.win, 1, {
      { start = 0, len = #prefix, fg = c.accent, bg = c.bg, bold = true },
      { start = #prefix, len = #state.name, fg = c.ok, bg = c.bg, bold = true },
    })
    jot.ui.float.set_spans(state.win, 2, {
      { start = 0, len = #line2, fg = c.comment, bg = c.bg },
    })
  end
  pcall(jot.editor.request_redraw)
end

local function extract_var(direct_name)
  local buf = jot.buffer.current()
  if not buf then return false end
  local row = select(1, jot.buffer.cursor()) or 1
  local line = jot.buffer.get_line(row, buf) or ""
  local sel = jot.buffer.selection(buf)
  local sc, ec, expr

  if type(sel) == "table" and sel.active and sel.start_line == sel.end_line then
    row = sel.start_line
    line = jot.buffer.get_line(row, buf) or ""
    sc = math.min(sel.start_col or 1, sel.end_col or 1)
    ec = math.max(sel.start_col or 1, sel.end_col or 1) - 1
    if ec < sc then ec = sc end
    expr = line:sub(sc, ec)
  else
    -- Fallback in Normal mode: extract expression inside `return <expr>` or right of `=`.
    local ret_s, ret_e = line:find("^%s*return%s+")
    if ret_s then
      sc = ret_e + 1
      ec = #line
      if line:sub(ec, ec) == ";" then ec = ec - 1 end
      expr = line:sub(sc, ec)
    else
      local eq = line:find("=", 1, true)
      if eq and line:sub(eq + 1, eq + 1) ~= "=" then
        local rhs = line:sub(eq + 1)
        local lead = rhs:match("^%s*()") or 1
        sc = eq + lead
        ec = #line
        if line:sub(ec, ec) == ";" then ec = ec - 1 end
        expr = line:sub(sc, ec)
      end
    end
  end

  if not expr or expr:gsub("%s+", "") == "" then
    jot.notify("ExtractVar: select an expression or place cursor on return/assignment line")
    return false
  end

  if type(direct_name) == "string" and direct_name:match("%S") then
    return apply_extract(buf, row, sc, ec, expr, direct_name:match("^%s*(.-)%s*$"))
  end

  state.target_buf = buf
  state.row = row
  state.start_col = sc
  state.end_col = ec
  state.expr = expr
  state.name = "extracted"
  paint()
  return true
end

jot.command("ExtractVar", extract_var, "Extract selection or expression into a local variable")
jot.keymap.set({ "n", "v" }, "Space c e", function() extract_var("") end, "Extract variable")

jot.extract_var = {
  extract = extract_var,
}

return jot.extract_var
