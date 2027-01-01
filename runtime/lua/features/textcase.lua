-- Case switcher (features/textcase.lua): convert or cycle word/selection across
-- snake_case, camelCase, PascalCase, kebab-case, and UPPER_SNAKE.

local function split_words(text)
  local words = {}
  local cur = {}
  local len = #text

  local function flush()
    if #cur > 0 then
      words[#words + 1] = table.concat(cur):lower()
      cur = {}
    end
  end

  for i = 1, len do
    local ch = text:sub(i, i)
    local b = ch:byte()
    local is_upper = b >= 65 and b <= 90
    local is_lower = b >= 97 and b <= 122
    local is_digit = b >= 48 and b <= 57
    if not (is_upper or is_lower or is_digit) then
      flush()
    else
      if #cur > 0 and is_upper then
        local prev = cur[#cur]:byte()
        local prev_lower_or_digit = (prev >= 97 and prev <= 122) or (prev >= 48 and prev <= 57)
        local next_b = i < len and text:byte(i + 1) or nil
        local next_lower = next_b and (next_b >= 97 and next_b <= 122)
        if prev_lower_or_digit or (prev >= 65 and prev <= 90 and next_lower) then
          flush()
        end
      end
      cur[#cur + 1] = ch
    end
  end
  flush()
  return words
end

local function capitalize(word)
  if #word == 0 then
    return ""
  end
  return word:sub(1, 1):upper() .. word:sub(2):lower()
end

local FORMATS = {
  snake = function(words)
    return table.concat(words, "_")
  end,
  camel = function(words)
    local out = { words[1] or "" }
    for i = 2, #words do
      out[#out + 1] = capitalize(words[i])
    end
    return table.concat(out)
  end,
  pascal = function(words)
    local out = {}
    for i = 1, #words do
      out[#out + 1] = capitalize(words[i])
    end
    return table.concat(out)
  end,
  kebab = function(words)
    return table.concat(words, "-")
  end,
  upper = function(words)
    return table.concat(words, "_"):upper()
  end,
}

local CYCLE = { "snake", "camel", "pascal", "kebab", "upper" }

local function detect_case(text)
  if text:find("-", 1, true) then
    return "kebab"
  end
  if text:find("_", 1, true) then
    if text == text:upper() and text:find("%u") then
      return "upper"
    end
    return "snake"
  end
  if text == text:upper() and text:find("%u") then
    return "upper"
  end
  if text:sub(1, 1):match("%u") then
    return "pascal"
  end
  if text:find("%u") then
    return "camel"
  end
  return "snake"
end

local function is_ident_byte(b)
  if not b then
    return false
  end
  return (b >= 48 and b <= 57) or (b >= 65 and b <= 90) or (b >= 97 and b <= 122)
    or b == 95 or b == 45
end

local function target_range()
  local sel = jot.buffer.selection()
  if sel and sel.active then
    local sl, sc, el, ec = sel.start_line, sel.start_col, sel.end_line, sel.end_col
    if el < sl or (el == sl and ec < sc) then
      sl, el = el, sl
      sc, ec = ec, sc
    end
    local text = jot.buffer.get_selection() or ""
    if #text > 0 then
      return sl, sc, el, ec, text, true
    end
  end
  local row, col = jot.buffer.cursor()
  local line = jot.buffer.get_line(row) or ""
  local len = #line
  if len == 0 then
    return nil
  end
  local c = math.max(1, math.min(col, len))
  if not is_ident_byte(line:byte(c)) then
    if c > 1 and is_ident_byte(line:byte(c - 1)) then
      c = c - 1
    else
      return nil
    end
  end
  local s = c
  while s > 1 and is_ident_byte(line:byte(s - 1)) do
    s = s - 1
  end
  local e = c
  while e < len and is_ident_byte(line:byte(e + 1)) do
    e = e + 1
  end
  return row, s, row, e + 1, line:sub(s, e), false
end

local function transform(kind)
  local sl, sc, el, ec, text, had_sel = target_range()
  if not sl or #text == 0 then
    return false
  end
  local words = split_words(text)
  if #words == 0 then
    return false
  end
  local target = kind
  if not target or target == "cycle" then
    local cur = detect_case(text)
    local next_idx = 1
    for i, name in ipairs(CYCLE) do
      if name == cur then
        next_idx = (i % #CYCLE) + 1
        break
      end
    end
    target = CYCLE[next_idx]
  end
  local fmt = FORMATS[target]
  if not fmt then
    return false
  end
  local replacement = fmt(words)
  if replacement == text and kind == "cycle" then
    -- Single lowercase word: skip snake -> pascal -> upper.
    replacement = FORMATS.pascal(words)
  end
  jot.buffer.apply_edit(sl, sc, el, ec, replacement)
  if had_sel then
    jot.buffer.clear_selection()
    pcall(jot.mode.set, "normal")
  end
  jot.cursor.set(sl, sc)
  return true
end

jot.command("CaseCycle", function() transform("cycle") end, "Cycle identifier case")
jot.command("CaseSnake", function() transform("snake") end, "Convert to snake_case")
jot.command("CaseCamel", function() transform("camel") end, "Convert to camelCase")
jot.command("CasePascal", function() transform("pascal") end, "Convert to PascalCase")
jot.command("CaseKebab", function() transform("kebab") end, "Convert to kebab-case")
jot.command("CaseUpper", function() transform("upper") end, "Convert to UPPER_SNAKE")

jot.keymap.set({ "n", "v" }, "Space c v", function() transform("cycle") end, "Cycle identifier case")

jot.textcase = {
  transform = transform,
  split_words = split_words,
}

return jot.textcase
