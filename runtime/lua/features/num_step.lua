-- Smart number, hex, binary & ISO-date stepper (features/num_step.lua):
-- ] n increments and [ n decrements decimals, negatives, 0x hex, 0b binary,
-- or YYYY-MM-DD dates under or after the cursor on the current line.

local function step_date(date_str, delta)
  local y, m, d = date_str:match("^(%d%d%d%d)%-(%d%d)%-(%d%d)$")
  if not y then return nil end
  local t = os.time({ year = tonumber(y), month = tonumber(m), day = tonumber(d), hour = 12 })
  if not t then return nil end
  return os.date("%Y-%m-%d", t + delta * 86400)
end

local function format_bin(v, min_width)
  if v < 0 then v = 0 end
  local bits = {}
  local n = math.floor(v)
  if n == 0 then
    bits[1] = "0"
  else
    while n > 0 do
      bits[#bits + 1] = tostring(n % 2)
      n = math.floor(n / 2)
    end
  end
  local s = table.concat(bits):reverse()
  if #s < min_width then
    s = string.rep("0", min_width - #s) .. s
  end
  return s
end

local function find_steppable(line, col)
  local matches = {}
  local function scan(pat, kind)
    local pos = 1
    while true do
      local s, e = line:find(pat, pos)
      if not s then break end
      matches[#matches + 1] = { s = s, e = e, kind = kind, text = line:sub(s, e) }
      pos = e + 1
    end
  end
  scan("%d%d%d%d%-%d%d%-%d%d", "date")
  scan("0[xX]%x+", "hex")
  scan("0[bB][01]+", "bin")
  scan("%-?%d+", "dec")

  -- Prefer higher-specificity tokens (date/hex/bin) covering cursor or nearest at/after col.
  local best = nil
  local prio = { date = 4, hex = 3, bin = 2, dec = 1 }
  for _, m in ipairs(matches) do
    local covers = col >= m.s and col <= m.e
    if covers then
      if not best or not best.covers or prio[m.kind] > prio[best.kind] then
        m.covers = true
        best = m
      end
    elseif not best or (not best.covers and m.s >= col and (best.s < col or m.s < best.s or (m.s == best.s and prio[m.kind] > prio[best.kind]))) then
      if m.s >= col then
        best = m
      end
    end
  end
  if not best and #matches > 0 then
    table.sort(matches, function(a, b)
      if a.s ~= b.s then return a.s < b.s end
      return prio[a.kind] > prio[b.kind]
    end)
    best = matches[1]
  end
  return best
end

local function step_token(m, delta)
  if m.kind == "date" then
    return step_date(m.text, delta)
  elseif m.kind == "hex" then
    local prefix = m.text:sub(1, 2)
    local digits = m.text:sub(3)
    local val = tonumber(digits, 16)
    if not val then return nil end
    local next_v = math.max(0, val + delta)
    local fmt = digits:match("[A-F]") and ("%0" .. #digits .. "X") or ("%0" .. #digits .. "x")
    return prefix .. string.format(fmt, next_v)
  elseif m.kind == "bin" then
    local prefix = m.text:sub(1, 2)
    local digits = m.text:sub(3)
    local val = tonumber(digits, 2)
    if not val then return nil end
    return prefix .. format_bin(val + delta, #digits)
  else
    local val = tonumber(m.text)
    if not val then return nil end
    return tostring(val + delta)
  end
end

local function step_number(delta)
  local buf = jot.buffer.current()
  if not buf then return false end
  local row, col = jot.buffer.cursor()
  row = row or 1
  col = col or 1
  local line = jot.buffer.get_line(row, buf) or ""
  local m = find_steppable(line, col)
  if not m then
    jot.notify("StepNumber: no number or date on line")
    return false
  end
  local repl = step_token(m, delta)
  if not repl then return false end
  local updated = line:sub(1, m.s - 1) .. repl .. line:sub(m.e + 1)
  jot.buffer.set_line(row, updated, buf)
  jot.cursor.set(row, m.s)
  return true
end

jot.command("StepNumber", function(arg)
  local d = tonumber(arg) or 1
  step_number(d)
end, "Increment or decrement number, hex, binary, or ISO date on cursor line")

jot.keymap.set("n", "] n", function() step_number(1) end, "Increment number / date")
jot.keymap.set("n", "[ n", function() step_number(-1) end, "Decrement number / date")

jot.num_step = {
  inc = function() return step_number(1) end,
  dec = function() return step_number(-1) end,
  step = step_number,
}

return jot.num_step
