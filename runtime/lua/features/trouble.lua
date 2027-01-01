-- Trouble panel (features/trouble.lua): unified right-dock panel for buffer
-- Diagnostics, Symbols, and TODO markers with j/k navigation and Enter jump.

local PANEL = "Trouble"
local MODES = { "diagnostics", "symbols", "todos" }
local TODO_KEYWORDS = { "FIXME", "BUG", "TODO", "HACK", "NOTE", "WARN" }

local state = {
  mode = "diagnostics",
  selected = 1,
  items = {},
}

local function palette()
  local p = {}
  pcall(function() p = jot.theme.palette() or {} end)
  local function fg(slot, fallback)
    return type(p[slot]) == "table" and type(p[slot].fg) == "number" and p[slot].fg or fallback
  end
  return {
    fg = fg("default", -1),
    comment = fg("comment", 8),
    accent = fg("keyword", 6),
    err = fg("diagnostic_error", 1),
    warn = fg("diagnostic_warning", 3),
    info = fg("diagnostic_info", 4),
    hint = fg("diagnostic_hint", 6),
    sym = fg("function_name", fg("type", 2)),
  }
end

local function collect_diagnostics()
  local out = {}
  local ok, list = pcall(jot.diagnostics.get)
  if not ok or type(list) ~= "table" then
    return out
  end
  for _, d in ipairs(list) do
    local sev = tonumber(d.severity) or 1
    local badge = sev == 1 and "E" or (sev == 2 and "W" or (sev == 3 and "I" or "H"))
    out[#out + 1] = {
      line = tonumber(d.line) or 1,
      col = tonumber(d.col) or 1,
      badge = badge,
      severity = sev,
      label = tostring(d.message or ""):gsub("\n", " "),
    }
  end
  table.sort(out, function(a, b)
    if a.severity ~= b.severity then return a.severity < b.severity end
    return a.line < b.line
  end)
  return out
end

local function collect_symbols()
  local out = {}
  local ok, list = pcall(jot.symbols.list)
  if not ok or type(list) ~= "table" then
    return out
  end
  for _, s in ipairs(list) do
    local kind = tostring(s.kind or "sym")
    out[#out + 1] = {
      line = tonumber(s.line) or 1,
      col = tonumber(s.column or s.col) or 1,
      badge = kind:sub(1, 3),
      label = tostring(s.name or s.detail or ""),
    }
  end
  return out
end

local function collect_todos()
  local out = {}
  local buf = jot.buffer.current()
  if not buf then
    return out
  end
  local ok, lines = pcall(jot.buffer.lines, buf)
  if not ok or type(lines) ~= "table" then
    return out
  end
  for lnum, line in ipairs(lines) do
    for _, kw in ipairs(TODO_KEYWORDS) do
      local pos = line:find(kw .. ":", 1, true) or line:find(kw .. " ", 1, true)
      if pos then
        local trimmed = line:sub(pos):match("^%s*(.-)%s*$")
        out[#out + 1] = {
          line = lnum,
          col = pos,
          badge = kw,
          label = trimmed,
        }
        break
      end
    end
  end
  return out
end

local function refresh_items()
  if state.mode == "diagnostics" then
    state.items = collect_diagnostics()
  elseif state.mode == "symbols" then
    state.items = collect_symbols()
  else
    state.items = collect_todos()
  end
  if #state.items == 0 then
    state.selected = 1
  else
    state.selected = math.max(1, math.min(state.selected, #state.items))
  end
end

local function jump_to(line, col)
  local l = math.max(1, tonumber(line) or 1)
  local c = math.max(1, tonumber(col) or 1)
  jot.cursor.set(l, c)
  pcall(jot.viewport.reveal, l)
  jot.editor.request_redraw()
end

local function build_rows()
  refresh_items()
  local c = palette()
  local rows = {}

  local function tab(label, active)
    return active and ("[" .. label .. "]") or (" " .. label .. " ")
  end
  rows[#rows + 1] = {
    text = tab("d:Diag", state.mode == "diagnostics")
      .. " " .. tab("s:Sym", state.mode == "symbols")
      .. " " .. tab("t:TODO", state.mode == "todos"),
    detail = tostring(#state.items),
    fg = c.accent,
    bold = true,
  }

  if #state.items == 0 then
    rows[#rows + 1] = {
      text = "  No " .. state.mode .. " in buffer",
      fg = c.comment,
    }
    return rows
  end

  for idx, item in ipairs(state.items) do
    local fg = c.fg
    if state.mode == "diagnostics" then
      fg = item.severity == 1 and c.err or (item.severity == 2 and c.warn or c.info)
    elseif state.mode == "symbols" then
      fg = c.sym
    else
      fg = (item.badge == "FIXME" or item.badge == "BUG") and c.err or c.warn
    end
    rows[#rows + 1] = {
      text = string.format(" %s %s", item.badge, item.label),
      detail = ":" .. tostring(item.line),
      fg = fg,
      bold = idx == state.selected,
      selected = idx == state.selected,
      action = string.format("jump:%d:%d", item.line, item.col),
    }
  end
  return rows
end

local function switch_mode(mode)
  state.mode = mode
  state.selected = 1
  jot.editor.request_redraw()
end

local function cycle_mode()
  for i, m in ipairs(MODES) do
    if m == state.mode then
      switch_mode(MODES[(i % #MODES) + 1])
      return
    end
  end
  switch_mode(MODES[1])
end

local function on_key(event)
  local key = event.key or ""
  if key == "J" or key == "Down" then
    if #state.items > 0 then
      state.selected = math.min(#state.items, state.selected + 1)
      jot.editor.request_redraw()
    end
    return true
  end
  if key == "K" or key == "Up" then
    if #state.items > 0 then
      state.selected = math.max(1, state.selected - 1)
      jot.editor.request_redraw()
    end
    return true
  end
  if key == "Enter" then
    local item = state.items[state.selected]
    if item then
      jump_to(item.line, item.col)
    end
    return true
  end
  if key == "D" then
    switch_mode("diagnostics")
    return true
  end
  if key == "S" then
    switch_mode("symbols")
    return true
  end
  if key == "T" then
    switch_mode("todos")
    return true
  end
  if key == "Tab" then
    cycle_mode()
    return true
  end
  if key == "R" then
    jot.editor.request_redraw()
    return true
  end
  if key == "Q" or key == "Esc" then
    pcall(jot.ui.close_panel)
    return true
  end
  return false
end

local function panel_callback(_name, event)
  if type(event) == "table" and type(event.action) == "string" then
    if event.action == "key" then
      return on_key(event)
    end
    local l, col = event.action:match("^jump:(%d+):(%d+)$")
    if l then
      jump_to(tonumber(l), tonumber(col))
    end
  end
  return build_rows()
end

local function open_panel(mode)
  if mode then
    state.mode = mode
    state.selected = 1
  end
  jot.ui.panel(PANEL, true)
  jot.editor.request_redraw()
end

local function toggle_panel()
  local vp = jot.viewport.info()
  if vp and vp.right_panel and vp.right_panel.visible and vp.right_panel.plugin == PANEL then
    pcall(jot.ui.close_panel)
  else
    open_panel(nil)
  end
end

jot.ui.register_panel(PANEL, panel_callback, PANEL)

jot.command("Trouble", function(arg)
  if arg == "symbols" or arg == "todos" or arg == "diagnostics" then
    open_panel(arg)
  else
    toggle_panel()
  end
end, "Toggle Trouble panel (diagnostics, symbols, todos)")
jot.command("TroubleDiagnostics", function() open_panel("diagnostics") end, "Trouble: diagnostics")
jot.command("TroubleSymbols", function() open_panel("symbols") end, "Trouble: symbols")
jot.command("TroubleTodos", function() open_panel("todos") end, "Trouble: TODO comments")

jot.keymap.set("n", "Space x t", toggle_panel, "Trouble panel")

jot.trouble = {
  toggle = toggle_panel,
  open = open_panel,
  rows = build_rows,
}

return jot.trouble
