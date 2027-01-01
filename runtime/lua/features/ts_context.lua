-- Sticky scope context (features/ts_context.lua): pins the enclosing function,
-- class, or block header at the top of the viewport when its declaration has
-- scrolled above the first visible line.

local MAX_LOOKBACK = 400

local enabled = true
local cache_key = ""
local cached_header = nil

local function is_enabled()
  if not enabled then
    return false
  end
  local ok, v = pcall(jot.config.get_bool, "sticky_context", true)
  if ok and v == false then
    return false
  end
  return true
end

local function indent_of(line)
  local n = 0
  for i = 1, #line do
    local b = line:byte(i)
    if b == 32 then
      n = n + 1
    elseif b == 9 then
      n = n + 4
    else
      break
    end
  end
  return n
end

local function is_header_line(trimmed)
  if trimmed == "" or trimmed:sub(1, 2) == "//" or trimmed:sub(1, 2) == "--"
     or trimmed:sub(1, 1) == "#" or trimmed:sub(1, 1) == "*" then
    return false
  end
  if trimmed:match("^def%s+") or trimmed:match("^async%s+def%s+")
     or trimmed:match("^class%s+") or trimmed:match("^struct%s+")
     or trimmed:match("^enum%s+") or trimmed:match("^namespace%s+")
     or trimmed:match("^impl%s+") or trimmed:match("^trait%s+")
     or trimmed:match("^pub%s+fn%s+") or trimmed:match("^fn%s+")
     or trimmed:match("^func%s+") or trimmed:match("^local%s+function%s+")
     or trimmed:match("^function%s+") or trimmed:match("^export%s+") then
    return true
  end
  -- C/C++/JS/Java function or control-block header opening a brace.
  if trimmed:find("%(", 1) and (trimmed:sub(-1) == "{" or trimmed:sub(-1) == ")") then
    return true
  end
  return false
end

local function find_context(first_line)
  if first_line <= 1 then
    return nil
  end
  -- Find indentation reference on or just below first_line.
  local ref_indent = nil
  for row = first_line, math.min(first_line + 8, first_line + 20) do
    local line = jot.buffer.get_line(row)
    if not line then
      break
    end
    if line:match("%S") then
      ref_indent = indent_of(line)
      break
    end
  end
  if not ref_indent or ref_indent == 0 then
    return nil
  end

  local limit = math.max(1, first_line - MAX_LOOKBACK)
  local min_seen = ref_indent
  for row = first_line - 1, limit, -1 do
    local line = jot.buffer.get_line(row)
    if line and line:match("%S") then
      local ind = indent_of(line)
      local trimmed = line:match("^%s*(.-)%s*$")
      if ind < min_seen then
        min_seen = ind
        if is_header_line(trimmed) then
          return { line = row, text = trimmed }
        end
        if ind == 0 then
          break
        end
      end
    end
  end
  return nil
end

local function colors()
  local fg, bg = 15, 236
  pcall(function()
    local p = jot.theme.palette()
    if type(p) == "table" then
      if type(p.function_name) == "table" and type(p.function_name.fg) == "number" then
        fg = p.function_name.fg
      elseif type(p.keyword) == "table" and type(p.keyword.fg) == "number" then
        fg = p.keyword.fg
      elseif type(p.default) == "table" and type(p.default.fg) == "number" then
        fg = p.default.fg
      end
      if type(p.cursor_line) == "table" and type(p.cursor_line.bg) == "number" then
        bg = p.cursor_line.bg
      elseif type(p.status) == "table" and type(p.status.bg) == "number" then
        bg = p.status.bg
      end
    end
  end)
  return fg, bg
end

jot.screen.on_paint(function(w, h)
  if not is_enabled() then
    return
  end
  local ok_p, p_active = pcall(jot.picker.active)
  if ok_p and p_active then
    return
  end
  local vp = jot.viewport.info()
  if not vp or not vp.pane or not vp.buffer then
    return
  end
  local first_line = vp.buffer.first_line or 1
  local cursor_line = vp.buffer.cursor_line or 1
  local visible = vp.buffer.visible_lines or 0
  if first_line <= 1 or visible < 4 or cursor_line <= first_line then
    return
  end
  local buf = vp.pane.buffer or 0
  local key = tostring(buf) .. ":" .. tostring(first_line)
  if key ~= cache_key then
    cache_key = key
    cached_header = find_context(first_line)
  end
  if not cached_header then
    return
  end

  local pane = vp.pane
  local top_y = pane.y + math.max(0, (pane.height or 0) - visible)
  if top_y < 0 or top_y >= h then
    return
  end
  local px = pane.x or 0
  local pw = math.min(pane.width or 0, w - px)
  if pw < 8 then
    return
  end

  local fg, bg = colors()
  local label = string.format(" %d │ %s", cached_header.line, cached_header.text)
  if #label > pw then
    label = label:sub(1, math.max(1, pw - 1)) .. "…"
  elseif #label < pw then
    label = label .. string.rep(" ", pw - #label)
  end
  jot.screen.write(px, top_y, label, { fg = fg, bg = bg, bold = true })
end)

jot.autocmd("BufChange", function()
  cache_key = ""
end)
jot.autocmd("BufOpen", function()
  cache_key = ""
end)

local function toggle()
  enabled = not enabled
  cache_key = ""
  pcall(jot.screen.redraw)
  jot.notify(enabled and "Sticky context enabled" or "Sticky context disabled")
end

jot.command("ContextToggle", toggle, "Toggle sticky enclosing scope header")
jot.keymap.set("n", "Space u h", toggle, "Toggle sticky context")

jot.ts_context = {
  toggle = toggle,
  find_context = find_context,
}

return jot.ts_context
