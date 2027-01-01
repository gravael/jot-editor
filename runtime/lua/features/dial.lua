-- Smart word & checkbox toggle (features/dial.lua): flips booleans, operators,
-- visibility modifiers, log levels, and markdown checkboxes at the cursor.

local CYCLES = {
  { "true", "false" },
  { "True", "False" },
  { "TRUE", "FALSE" },
  { "yes", "no" },
  { "Yes", "No" },
  { "YES", "NO" },
  { "on", "off" },
  { "ON", "OFF" },
  { "enable", "disable" },
  { "enabled", "disabled" },
  { "public", "private", "protected" },
  { "const", "let", "var" },
  { "and", "or" },
  { "left", "right" },
  { "top", "bottom" },
  { "width", "height" },
  { "min", "max" },
  { "start", "end" },
  { "debug", "info", "warn", "error" },
  { "DEBUG", "INFO", "WARN", "ERROR" },
  { "show", "hide" },
  { "open", "close" },
  { "add", "remove" },
  { "push", "pop" },
  { "asc", "desc" },
  { "ASC", "DESC" },
}

local OP_PAIRS = {
  { "===", "!==" },
  { "!==", "===" },
  { "==", "!=" },
  { "!=", "==" },
  { "<=", ">=" },
  { ">=", "<=" },
  { "&&", "||" },
  { "||", "&&" },
}

local NEXT_WORD = {}
for _, group in ipairs(CYCLES) do
  for i, w in ipairs(group) do
    NEXT_WORD[w] = group[(i % #group) + 1]
  end
end

local function is_word_byte(b)
  if not b then return false end
  return (b >= 65 and b <= 90) or (b >= 97 and b <= 122) or (b >= 48 and b <= 57) or b == 95
end

local function toggle_at_cursor()
  local buf = jot.buffer.current()
  if not buf then return false end
  local row, col = jot.buffer.cursor()
  row = row or 1
  col = col or 1
  local line = jot.buffer.get_line(row, buf)
  if type(line) ~= "string" or line == "" then
    return false
  end

  -- 1. Markdown checkbox anywhere on the current line: `- [ ]` <-> `- [x]`.
  local cb_pre, mark, cb_suf = line:match("^(%s*[-*+]%s+%[)([ xX])(%].*)$")
  if cb_pre then
    local flipped = (mark == " ") and "x" or " "
    jot.buffer.set_line(row, cb_pre .. flipped .. cb_suf, buf)
    return true
  end

  -- 2. Word under cursor (or right next to it).
  local c = math.max(1, math.min(#line, col))
  if is_word_byte(line:byte(c)) then
    local s, e = c, c
    while s > 1 and is_word_byte(line:byte(s - 1)) do s = s - 1 end
    while e < #line and is_word_byte(line:byte(e + 1)) do e = e + 1 end
    local word = line:sub(s, e)
    local repl = NEXT_WORD[word]
    if repl then
      local updated = line:sub(1, s - 1) .. repl .. line:sub(e + 1)
      jot.buffer.set_line(row, updated, buf)
      jot.cursor.set(row, s)
      return true
    end
  end

  -- 3. Multi-character operator under cursor.
  for _, pair in ipairs(OP_PAIRS) do
    local op, repl = pair[1], pair[2]
    local len = #op
    for start_i = math.max(1, c - len + 1), math.min(#line - len + 1, c) do
      if line:sub(start_i, start_i + len - 1) == op then
        local updated = line:sub(1, start_i - 1) .. repl .. line:sub(start_i + len)
        jot.buffer.set_line(row, updated, buf)
        jot.cursor.set(row, start_i)
        return true
      end
    end
  end

  -- 4. Fallback: first toggleable word anywhere on the line.
  local idx = 1
  while idx <= #line do
    if is_word_byte(line:byte(idx)) then
      local e = idx
      while e < #line and is_word_byte(line:byte(e + 1)) do e = e + 1 end
      local word = line:sub(idx, e)
      local repl = NEXT_WORD[word]
      if repl then
        local updated = line:sub(1, idx - 1) .. repl .. line:sub(e + 1)
        jot.buffer.set_line(row, updated, buf)
        jot.cursor.set(row, idx)
        return true
      end
      idx = e + 1
    else
      idx = idx + 1
    end
  end

  jot.notify("ToggleWord: nothing toggleable on line")
  return false
end

jot.command("ToggleWord", toggle_at_cursor, "Flip boolean, operator, keyword, or checkbox at cursor")
jot.keymap.set("n", "Space c x", toggle_at_cursor, "Toggle word / checkbox")

jot.dial = {
  toggle = toggle_at_cursor,
}

return jot.dial
