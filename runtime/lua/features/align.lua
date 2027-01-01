-- Smart delimiter alignment (features/align.lua): aligns a visual selection
-- or contiguous block around the cursor on =, :, ,, or any custom delimiter.

local function rtrim(s)
  return (s:gsub("%s+$", ""))
end

local function ltrim(s)
  return (s:gsub("^%s+", ""))
end

local function find_range(buf, delim)
  local sel = jot.buffer.selection(buf)
  if type(sel) == "table" and sel.active then
    local s = math.min(sel.start_line or 1, sel.end_line or 1)
    local e = math.max(sel.start_line or 1, sel.end_line or 1)
    if e >= s then
      return s, e
    end
  end
  local row = select(1, jot.buffer.cursor()) or 1
  local total = jot.buffer.line_count(buf)
  local cur_line = jot.buffer.get_line(row, buf) or ""
  if not cur_line:find(delim, 1, true) then
    return nil, nil
  end
  local s = row
  while s > 1 do
    local l = jot.buffer.get_line(s - 1, buf) or ""
    if not l:find(delim, 1, true) then break end
    s = s - 1
  end
  local e = row
  while e < total do
    local l = jot.buffer.get_line(e + 1, buf) or ""
    if not l:find(delim, 1, true) then break end
    e = e + 1
  end
  return s, e
end

local function align_on(delim)
  if type(delim) ~= "string" or delim == "" then
    delim = "="
  end
  local buf = jot.buffer.current()
  if not buf then return false end
  local s, e = find_range(buf, delim)
  if not s or not e then
    jot.notify("Align: delimiter '" .. delim .. "' not found on cursor line")
    return false
  end

  local raw = {}
  local split = {}
  local max_left = 0
  local matched = 0
  for r = s, e do
    local line = jot.buffer.get_line(r, buf) or ""
    raw[#raw + 1] = line
    local pos = line:find(delim, 1, true)
    if pos then
      local left = rtrim(line:sub(1, pos - 1))
      local right = ltrim(line:sub(pos + #delim))
      split[#raw] = { left = left, right = right }
      if #left > max_left then
        max_left = #left
      end
      matched = matched + 1
    end
  end

  if matched < 2 then
    jot.notify("Align: need at least 2 lines containing '" .. delim .. "'")
    return false
  end

  local pad_before = (delim == ":" or delim == ",") and "" or " "
  local pad_after = " "
  local out = {}
  for i, line in ipairs(raw) do
    local sp = split[i]
    if sp then
      local gap = string.rep(" ", max_left - #sp.left)
      if sp.right == "" then
        out[i] = sp.left .. gap .. pad_before .. delim
      else
        out[i] = sp.left .. gap .. pad_before .. delim .. pad_after .. sp.right
      end
    else
      out[i] = line
    end
  end

  jot.buffer.set_lines(s, e, out, buf)
  pcall(jot.buffer.clear_selection, buf)
  jot.notify(string.format("Aligned %d lines on '%s'", matched, delim))
  return true
end

jot.command("Align", function(arg)
  local d = (type(arg) == "string" and arg ~= "") and arg:match("^%s*(.-)%s*$") or "="
  align_on(d)
end, "Align lines on a delimiter (default '=')")

jot.keymap.set({ "n", "v" }, "Space s =", function() align_on("=") end, "Align on =")
jot.keymap.set({ "n", "v" }, "Space s :", function() align_on(":") end, "Align on :")

jot.align = {
  align = align_on,
}

return jot.align
