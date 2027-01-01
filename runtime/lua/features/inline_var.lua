-- Inline variable refactoring (features/inline_var.lua): inverse of ExtractVar.
-- Replaces subsequent whole-word usages of the variable declared on the cursor
-- line with its initializer expression and removes the declaration, Space c Shift+N.

local function is_word_byte(b)
  if not b then return false end
  return (b >= 65 and b <= 90) or (b >= 97 and b <= 122) or (b >= 48 and b <= 57) or b == 95
end

local function parse_decl(line)
  -- JS/TS/Rust: const/let/var name [: type] = expr;
  -- Lua: local name = expr
  -- C++: [const] auto/type name = expr;
  -- Go: name := expr
  -- Python: name = expr
  local lhs, rhs = line:match("^%s*(.-)%s*:?=%s*(.+)$")
  if not lhs or not rhs then return nil, nil end
  if rhs:sub(1, 1) == "=" then return nil, nil end -- skip `==`
  rhs = rhs:gsub("%s*;%s*$", ""):gsub("%s+$", "")
  -- Strip optional `: type` annotation on LHS.
  lhs = lhs:gsub("%s*:.*$", "")
  local name = lhs:match("([%a_][%w_]*)%s*$")
  if not name or rhs == "" then return nil, nil end
  return name, rhs
end

local function needs_parens(expr)
  if expr:match("^[%a_][%w_%.%(%)]*$") or expr:match("^%d+%.?%d*$")
      or expr:match('^".*"$') or expr:match("^'.*'$") then
    return false
  end
  return expr:find("[%+%-%*/]", 1) ~= nil
end

local function replace_whole_word(line, word, repl)
  local out = {}
  local pos = 1
  local hits = 0
  while pos <= #line do
    local s, e = line:find(word, pos, true)
    if not s then
      out[#out + 1] = line:sub(pos)
      break
    end
    local left_ok = (s == 1) or not is_word_byte(line:byte(s - 1))
    local right_ok = (e == #line) or not is_word_byte(line:byte(e + 1))
    if left_ok and right_ok then
      out[#out + 1] = line:sub(pos, s - 1)
      out[#out + 1] = repl
      hits = hits + 1
      pos = e + 1
    else
      out[#out + 1] = line:sub(pos, s)
      pos = s + 1
    end
  end
  return table.concat(out), hits
end

local function inline_var()
  local buf = jot.buffer.current()
  if not buf then return false end
  local row = select(1, jot.buffer.cursor()) or 1
  local lines = jot.buffer.lines(buf)
  if type(lines) ~= "table" or not lines[row] then return false end

  local name, expr = parse_decl(lines[row])
  if not name or not expr then
    jot.notify("InlineVar: cursor line is not a variable declaration")
    return false
  end

  local decl_indent = #(lines[row]:match("^(%s*)") or "")
  local repl = needs_parens(expr) and ("(" .. expr .. ")") or expr
  local total_hits = 0
  local updated = {}
  for i = 1, row - 1 do
    updated[#updated + 1] = lines[i]
  end

  -- Stop scanning once indentation dedents past the declaration's block or the
  -- variable is re-assigned.
  local active = true
  for i = row + 1, #lines do
    local l = lines[i]
    if active and l:match("%S") then
      local ind = #(l:match("^(%s*)") or "")
      if ind < decl_indent then
        active = false
      end
    end
    if active then
      local next_l, hits = replace_whole_word(l, name, repl)
      updated[#updated + 1] = next_l
      total_hits = total_hits + hits
    else
      updated[#updated + 1] = l
    end
  end

  if total_hits == 0 then
    jot.notify("InlineVar: no usages of '" .. name .. "' found below")
    return false
  end

  jot.buffer.set_lines(1, #lines, updated, buf)
  jot.cursor.set(math.min(row, #updated), 1)
  jot.notify(string.format("Inlined '%s' (%d usage%s)", name, total_hits, total_hits == 1 and "" or "s"))
  return true
end

jot.command("InlineVar", inline_var, "Inline variable declared on cursor line into its usages")
jot.keymap.set("n", "Space c Shift+N", inline_var, "Inline variable")

jot.inline_var = {
  inline = inline_var,
}

return jot.inline_var
