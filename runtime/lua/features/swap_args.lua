-- Smart argument / item swapper (features/swap_args.lua): swaps comma-separated
-- parameters or array items left ([ a) or right (] a), respecting nesting and strings.

local OPEN_TO_CLOSE = { ["("] = ")", ["["] = "]", ["{"] = "}" }
local CLOSE_TO_OPEN = { [")"] = "(", ["]"] = "[", ["}"] = "{" }

local function find_enclosing_on_line(line, col)
  local c = math.max(1, math.min(#line, col))
  local stack = {}
  local open_pos, open_ch = nil, nil
  for i = c, 1, -1 do
    local ch = line:sub(i, i)
    if CLOSE_TO_OPEN[ch] then
      stack[#stack + 1] = ch
    elseif OPEN_TO_CLOSE[ch] then
      if #stack > 0 and CLOSE_TO_OPEN[stack[#stack]] == ch then
        stack[#stack] = nil
      else
        open_pos, open_ch = i, ch
        break
      end
    end
  end
  if not open_pos then
    for i = 1, #line do
      local ch = line:sub(i, i)
      if OPEN_TO_CLOSE[ch] then
        open_pos, open_ch = i, ch
        break
      end
    end
  end
  if not open_pos then return nil end

  local want = OPEN_TO_CLOSE[open_ch]
  local depth = 0
  local quote = nil
  local i = open_pos
  while i <= #line do
    local ch = line:sub(i, i)
    if quote then
      if ch == "\\" then i = i + 1
      elseif ch == quote then quote = nil end
    else
      if ch == '"' or ch == "'" or ch == "`" then
        quote = ch
      elseif ch == open_ch then
        depth = depth + 1
      elseif ch == want then
        depth = depth - 1
        if depth == 0 then
          return open_pos, i
        end
      end
    end
    i = i + 1
  end
  return nil
end

local function parse_args(line, open_pos, close_pos)
  local items = {}
  local depth = 0
  local quote = nil
  local seg_start = open_pos + 1
  local i = open_pos + 1
  while i < close_pos do
    local ch = line:sub(i, i)
    if quote then
      if ch == "\\" then i = i + 1
      elseif ch == quote then quote = nil end
    else
      if ch == '"' or ch == "'" or ch == "`" then
        quote = ch
      elseif OPEN_TO_CLOSE[ch] then
        depth = depth + 1
      elseif CLOSE_TO_OPEN[ch] then
        depth = math.max(0, depth - 1)
      elseif ch == "," and depth == 0 then
        items[#items + 1] = { s = seg_start, e = i - 1 }
        seg_start = i + 1
      end
    end
    i = i + 1
  end
  items[#items + 1] = { s = seg_start, e = close_pos - 1 }
  for _, it in ipairs(items) do
    local raw = line:sub(it.s, it.e)
    local ls = raw:match("^%s*()") or 1
    local trimmed = raw:gsub("^%s+", ""):gsub("%s+$", "")
    it.lead = raw:sub(1, ls - 1)
    it.tail = raw:sub(ls + #trimmed)
    it.text = trimmed
  end
  return items
end

local function swap_arg(delta)
  local buf = jot.buffer.current()
  if not buf then return false end
  local row, col = jot.buffer.cursor()
  row = row or 1
  col = col or 1
  local line = jot.buffer.get_line(row, buf) or ""
  local open_pos, close_pos = find_enclosing_on_line(line, col)
  if not open_pos then
    jot.notify("SwapArg: no enclosing argument list on line")
    return false
  end
  local items = parse_args(line, open_pos, close_pos)
  if #items < 2 then
    jot.notify("SwapArg: need at least 2 arguments")
    return false
  end

  local idx = 1
  for i, it in ipairs(items) do
    if col >= it.s and col <= it.e + 1 then
      idx = i
      break
    end
  end
  local other = idx + delta
  if other < 1 or other > #items then
    return false
  end

  items[idx].text, items[other].text = items[other].text, items[idx].text
  local rebuilt = {}
  local cursor_col = open_pos + 1
  local cur_offset = open_pos + 1
  for i, it in ipairs(items) do
    local piece = it.lead .. it.text .. it.tail
    if i == other then
      cursor_col = cur_offset + #it.lead
    end
    rebuilt[#rebuilt + 1] = piece
    cur_offset = cur_offset + #piece + 1
  end

  local updated = line:sub(1, open_pos) .. table.concat(rebuilt, ",") .. line:sub(close_pos)
  jot.buffer.set_line(row, updated, buf)
  jot.cursor.set(row, cursor_col)
  return true
end

jot.command("SwapArgNext", function() swap_arg(1) end, "Swap argument under cursor with next argument")
jot.command("SwapArgPrev", function() swap_arg(-1) end, "Swap argument under cursor with previous argument")

jot.keymap.set("n", "] a", function() swap_arg(1) end, "Swap argument right")
jot.keymap.set("n", "[ a", function() swap_arg(-1) end, "Swap argument left")

jot.swap_args = {
  next = function() return swap_arg(1) end,
  prev = function() return swap_arg(-1) end,
}

return jot.swap_args
