-- Smart split/join (features/splitjoin.lua): toggles bracketed lists, calls,
-- and objects between single-line and multi-line form, Space c j / :SplitJoin.

local OPEN_TO_CLOSE = { ["("] = ")", ["["] = "]", ["{"] = "}" }
local CLOSE_TO_OPEN = { [")"] = "(", ["]"] = "[", ["}"] = "{" }

local function trim(s)
  return (s:gsub("^%s+", ""):gsub("%s+$", ""))
end

-- Split `body` on top-level commas, respecting nested brackets and quoted strings.
local function split_top_level(body)
  local parts = {}
  local depth = 0
  local quote = nil
  local start = 1
  local i = 1
  while i <= #body do
    local ch = body:sub(i, i)
    if quote then
      if ch == "\\" then
        i = i + 1
      elseif ch == quote then
        quote = nil
      end
    else
      if ch == '"' or ch == "'" or ch == "`" then
        quote = ch
      elseif OPEN_TO_CLOSE[ch] then
        depth = depth + 1
      elseif CLOSE_TO_OPEN[ch] then
        depth = math.max(0, depth - 1)
      elseif ch == "," and depth == 0 then
        local seg = trim(body:sub(start, i - 1))
        if seg ~= "" then
          parts[#parts + 1] = seg
        end
        start = i + 1
      end
    end
    i = i + 1
  end
  local tail = trim(body:sub(start))
  if tail ~= "" then
    parts[#parts + 1] = tail
  end
  return parts
end

-- Locate enclosing (or same-line) bracket pair around (row, col) in `lines`.
local function find_bracket_pair(lines, row, col)
  local line = lines[row] or ""
  -- First try finding an enclosing pair spanning 1 or more lines by scanning
  -- backward from cursor for an unmatched opener, then forward for its closer.
  local stack = {}
  local open_row, open_col, open_ch = nil, nil, nil
  local quote = nil

  -- Scan current line forward first to see if cursor sits right on an opener.
  local cur_ch = line:sub(col, col)
  if OPEN_TO_CLOSE[cur_ch] then
    open_row, open_col, open_ch = row, col, cur_ch
  else
    -- Backward scan up to 80 lines for the innermost enclosing opener.
    local min_r = math.max(1, row - 80)
    for r = row, min_r, -1 do
      local l = lines[r] or ""
      local c_end = (r == row) and math.min(#l, col) or #l
      for c = c_end, 1, -1 do
        local ch = l:sub(c, c)
        if CLOSE_TO_OPEN[ch] then
          stack[#stack + 1] = ch
        elseif OPEN_TO_CLOSE[ch] then
          if #stack > 0 and CLOSE_TO_OPEN[stack[#stack]] == ch then
            stack[#stack] = nil
          else
            open_row, open_col, open_ch = r, c, ch
            break
          end
        end
      end
      if open_row then break end
    end
  end

  -- Fallback: find first bracket pair on the current line.
  if not open_row then
    for c = 1, #line do
      local ch = line:sub(c, c)
      if OPEN_TO_CLOSE[ch] then
        open_row, open_col, open_ch = row, c, ch
        break
      end
    end
  end
  if not open_row then
    return nil
  end

  local want_close = OPEN_TO_CLOSE[open_ch]
  local depth = 0
  quote = nil
  local max_r = math.min(#lines, open_row + 80)
  for r = open_row, max_r do
    local l = lines[r] or ""
    local c_start = (r == open_row) and open_col or 1
    local c = c_start
    while c <= #l do
      local ch = l:sub(c, c)
      if quote then
        if ch == "\\" then
          c = c + 1
        elseif ch == quote then
          quote = nil
        end
      else
        if ch == '"' or ch == "'" or ch == "`" then
          quote = ch
        elseif ch == open_ch then
          depth = depth + 1
        elseif ch == want_close then
          depth = depth - 1
          if depth == 0 then
            return {
              open_row = open_row,
              open_col = open_col,
              close_row = r,
              close_col = c,
              open_ch = open_ch,
              close_ch = want_close,
            }
          end
        end
      end
      c = c + 1
    end
  end
  return nil
end

local function toggle_split_join()
  local buf = jot.buffer.current()
  if not buf then return false end
  local lines = jot.buffer.lines(buf)
  if type(lines) ~= "table" or #lines == 0 then return false end
  local row, col = jot.buffer.cursor()
  row = row or 1
  col = col or 1

  local pair = find_bracket_pair(lines, row, col)
  if not pair then
    jot.notify("SplitJoin: no bracket block found")
    return false
  end

  local first_line = lines[pair.open_row] or ""
  local last_line = lines[pair.close_row] or ""
  local base_indent = first_line:match("^(%s*)") or ""
  local indent_w = 2
  pcall(function()
    local w = jot.buffer.get_option("tab_size") or jot.config.get_number("tab_size", 2)
    if type(w) == "number" and w >= 1 and w <= 8 then indent_w = w end
  end)
  local step = string.rep(" ", indent_w)

  local prefix = first_line:sub(1, pair.open_col)
  local suffix = last_line:sub(pair.close_col)

  if pair.open_row == pair.close_row then
    -- Single-line -> multi-line.
    local body = first_line:sub(pair.open_col + 1, pair.close_col - 1)
    local items = split_top_level(body)
    if #items == 0 then
      jot.notify("SplitJoin: empty block")
      return false
    end
    local out = { prefix }
    for i, item in ipairs(items) do
      local trailing = (i < #items) and "," or ""
      out[#out + 1] = base_indent .. step .. item .. trailing
    end
    out[#out + 1] = base_indent .. suffix
    jot.buffer.set_lines(pair.open_row, pair.close_row, out, buf)
    jot.cursor.set(pair.open_row, pair.open_col)
    return true
  else
    -- Multi-line -> single-line.
    local chunks = {}
    local first_rest = first_line:sub(pair.open_col + 1)
    if trim(first_rest) ~= "" then chunks[#chunks + 1] = trim(first_rest) end
    for r = pair.open_row + 1, pair.close_row - 1 do
      local t = trim(lines[r] or "")
      if t ~= "" then chunks[#chunks + 1] = t end
    end
    local last_head = last_line:sub(1, pair.close_col - 1)
    if trim(last_head) ~= "" then chunks[#chunks + 1] = trim(last_head) end
    local items = split_top_level(table.concat(chunks, " "))
    local inner = table.concat(items, ", ")
    local pad_space = (pair.open_ch == "{" and inner ~= "") and " " or ""
    local joined = prefix .. pad_space .. inner .. pad_space .. suffix
    jot.buffer.set_lines(pair.open_row, pair.close_row, { joined }, buf)
    jot.cursor.set(pair.open_row, pair.open_col)
    return true
  end
end

jot.command("SplitJoin", toggle_split_join, "Toggle bracket block between single-line and multi-line")
jot.keymap.set("n", "Space c j", toggle_split_join, "Split / join block")

jot.splitjoin = {
  toggle = toggle_split_join,
}

return jot.splitjoin
