-- Smart quote cycler (features/quote_cycle.lua): cycles the string literal
-- under or on the cursor line between "...", '...', and `...`, Space s '.

local NEXT_QUOTE = { ['"'] = "'", ["'"] = "`", ["`"] = '"' }

local function find_quoted_span(line, col)
  local spans = {}
  local i = 1
  local n = #line
  while i <= n do
    local ch = line:sub(i, i)
    if ch == '"' or ch == "'" or ch == "`" then
      local q = ch
      local j = i + 1
      while j <= n do
        local c = line:sub(j, j)
        if c == "\\" then
          j = j + 2
        elseif c == q then
          spans[#spans + 1] = { s = i, e = j, q = q }
          i = j
          break
        else
          j = j + 1
        end
      end
    end
    i = i + 1
  end
  for _, sp in ipairs(spans) do
    if col >= sp.s and col <= sp.e then
      return sp
    end
  end
  return spans[1]
end

local function reescape(inner, old_q, new_q)
  -- Unescape previously escaped old_q, then escape unescaped occurrences of new_q.
  local unescaped = inner:gsub("\\" .. old_q, old_q)
  local out = {}
  local i = 1
  while i <= #unescaped do
    local ch = unescaped:sub(i, i)
    if ch == "\\" and i < #unescaped then
      out[#out + 1] = unescaped:sub(i, i + 1)
      i = i + 2
    elseif ch == new_q then
      out[#out + 1] = "\\" .. new_q
      i = i + 1
    else
      out[#out + 1] = ch
      i = i + 1
    end
  end
  return table.concat(out)
end

local function cycle_quotes()
  local buf = jot.buffer.current()
  if not buf then return false end
  local row, col = jot.buffer.cursor()
  row = row or 1
  col = col or 1
  local line = jot.buffer.get_line(row, buf) or ""
  local sp = find_quoted_span(line, col)
  if not sp then
    jot.notify("CycleQuotes: no quoted string found on line")
    return false
  end
  local next_q = NEXT_QUOTE[sp.q] or '"'
  local inner = line:sub(sp.s + 1, sp.e - 1)
  local body = reescape(inner, sp.q, next_q)
  local updated = line:sub(1, sp.s - 1) .. next_q .. body .. next_q .. line:sub(sp.e + 1)
  jot.buffer.set_line(row, updated, buf)
  jot.cursor.set(row, sp.s)
  return true
end

jot.command("CycleQuotes", cycle_quotes, "Cycle string quotes between double, single, and backtick")
jot.keymap.set("n", "Space s '", cycle_quotes, "Cycle string quotes")

jot.quote_cycle = {
  cycle = cycle_quotes,
}

return jot.quote_cycle
