-- Surround (features/surround.lua): add, delete, and change surrounding pairs
-- (quotes, brackets, and HTML tags) on selections, words, or enclosing spans.

local PAIRS = {
  ["("] = { "(", ")" },
  [")"] = { "(", ")" },
  ["b"] = { "(", ")" },
  ["["] = { "[", "]" },
  ["]"] = { "[", "]" },
  ["{"] = { "{", "}" },
  ["}"] = { "{", "}" },
  ["B"] = { "{", "}" },
  ["<"] = { "<", ">" },
  [">"] = { "<", ">" },
  ['"'] = { '"', '"' },
  ["'"] = { "'", "'" },
  ["`"] = { "`", "`" },
}

local function pair_for(ch)
  local p = PAIRS[ch]
  if p then
    return p[1], p[2]
  end
  return ch, ch
end

local function is_word_byte(b)
  if not b then
    return false
  end
  return (b >= 48 and b <= 57) or (b >= 65 and b <= 90) or (b >= 97 and b <= 122) or b == 95
end

local function word_bounds_at(line, col)
  local len = #line
  if len == 0 then
    return nil
  end
  local c = math.max(1, math.min(col, len))
  if not is_word_byte(line:byte(c)) then
    if c > 1 and is_word_byte(line:byte(c - 1)) then
      c = c - 1
    else
      return nil
    end
  end
  local s = c
  while s > 1 and is_word_byte(line:byte(s - 1)) do
    s = s - 1
  end
  local e = c
  while e < len and is_word_byte(line:byte(e + 1)) do
    e = e + 1
  end
  return s, e + 1
end

local function find_enclosing_pair(line, col, open_ch, close_ch)
  local len = #line
  if len < 2 then
    return nil
  end
  local c = math.max(1, math.min(col, len))
  if open_ch == close_ch then
    local left = nil
    for i = c, 1, -1 do
      if line:sub(i, i) == open_ch then
        left = i
        break
      end
    end
    if not left then
      return nil
    end
    local right = nil
    for i = math.max(c, left + 1), len do
      if line:sub(i, i) == close_ch then
        right = i
        break
      end
    end
    if left and right and right > left then
      return left, right
    end
    return nil
  end

  local depth = 0
  local left = nil
  for i = c, 1, -1 do
    local ch = line:sub(i, i)
    if ch == close_ch and i < c then
      depth = depth + 1
    elseif ch == open_ch then
      if depth == 0 then
        left = i
        break
      end
      depth = depth - 1
    end
  end
  if not left then
    return nil
  end
  depth = 0
  for i = left + 1, len do
    local ch = line:sub(i, i)
    if ch == open_ch then
      depth = depth + 1
    elseif ch == close_ch then
      if depth == 0 then
        return left, i
      end
      depth = depth - 1
    end
  end
  return nil
end

local function find_enclosing_tag(line, col)
  local len = #line
  local c = math.max(1, math.min(col, len))
  local best_s, best_e, best_os, best_oe, best_cs, best_ce
  local pos = 1
  while pos <= len do
    local os, oe, tag = line:find("<([%w%-_]+)[^>]*>", pos)
    if not os then
      break
    end
    local close_pat = "</" .. tag .. ">"
    local cs, ce = line:find(close_pat, oe + 1, true)
    if cs and os <= c and c <= ce then
      if not best_s or os >= best_s then
        best_s, best_e = os, ce
        best_os, best_oe = os, oe
        best_cs, best_ce = cs, ce
      end
    end
    pos = oe + 1
  end
  if best_s then
    return best_os, best_oe, best_cs, best_ce
  end
  return nil
end

local function normalized_selection()
  local sel = jot.buffer.selection()
  if not sel or not sel.active then
    return nil
  end
  local sl, sc, el, ec = sel.start_line, sel.start_col, sel.end_line, sel.end_col
  if el < sl or (el == sl and ec < sc) then
    sl, el = el, sl
    sc, ec = ec, sc
  end
  return sl, sc, el, ec
end

local function apply_wrap(open_str, close_str)
  local sl, sc, el, ec = normalized_selection()
  if sl then
    local text = jot.buffer.get_selection() or ""
    if #text == 0 and sl == el then
      local line = jot.buffer.get_line(sl) or ""
      local last = math.min(#line, ec)
      text = line:sub(sc, last)
      ec = last + 1
    end
    jot.buffer.apply_edit(sl, sc, el, ec, open_str .. text .. close_str)
    jot.buffer.clear_selection()
    pcall(jot.mode.set, "normal")
    jot.cursor.set(sl, sc)
    return true
  end

  local row, col = jot.buffer.cursor()
  local line = jot.buffer.get_line(row) or ""
  local s, e = word_bounds_at(line, col)
  if not s then
    return false
  end
  local word = line:sub(s, e - 1)
  jot.buffer.apply_edit(row, s, row, e, open_str .. word .. close_str)
  jot.cursor.set(row, s)
  return true
end

local function apply_delete(target_ch)
  local row, col = jot.buffer.cursor()
  local line = jot.buffer.get_line(row) or ""
  if target_ch == "t" then
    local os, oe, cs, ce = find_enclosing_tag(line, col)
    if not os then
      jot.notify("No surrounding tag found")
      return false
    end
    local inner = line:sub(oe + 1, cs - 1)
    jot.buffer.apply_edit(row, os, row, ce + 1, inner)
    jot.cursor.set(row, os)
    return true
  end
  local o, c = pair_for(target_ch)
  local left, right = find_enclosing_pair(line, col, o, c)
  if not left then
    jot.notify("No surrounding " .. o .. c .. " found")
    return false
  end
  local inner = line:sub(left + 1, right - 1)
  jot.buffer.apply_edit(row, left, row, right + 1, inner)
  jot.cursor.set(row, left)
  return true
end

local function apply_change(old_ch, new_open, new_close)
  local row, col = jot.buffer.cursor()
  local line = jot.buffer.get_line(row) or ""
  if old_ch == "t" then
    local os, oe, cs, ce = find_enclosing_tag(line, col)
    if not os then
      jot.notify("No surrounding tag found")
      return false
    end
    local inner = line:sub(oe + 1, cs - 1)
    jot.buffer.apply_edit(row, os, row, ce + 1, new_open .. inner .. new_close)
    jot.cursor.set(row, os)
    return true
  end
  local o, c = pair_for(old_ch)
  local left, right = find_enclosing_pair(line, col, o, c)
  if not left then
    jot.notify("No surrounding " .. o .. c .. " found")
    return false
  end
  local inner = line:sub(left + 1, right - 1)
  jot.buffer.apply_edit(row, left, row, right + 1, new_open .. inner .. new_close)
  jot.cursor.set(row, left)
  return true
end

local function capture_char(prompt, cb)
  jot.notify(prompt)
  local handle
  handle = jot.input.push_mode({
    name = "surround",
    on_key = function(ev)
      local key = ev.key or 0
      if key == 27 or (ev.ctrl and (ev.char == "c" or ev.char == "C" or key == 3)) then
        jot.input.pop_mode(handle)
        jot.notify("")
        return true
      end
      if type(ev.char) == "string" and #ev.char == 1 and not ev.ctrl and not ev.alt then
        jot.input.pop_mode(handle)
        cb(ev.char)
        return true
      end
      return true
    end,
  })
end

local function capture_tag(prompt, cb)
  local tag = ""
  jot.notify(prompt .. "<>")
  local handle
  handle = jot.input.push_mode({
    name = "surround_tag",
    on_key = function(ev)
      local key = ev.key or 0
      if key == 27 or (ev.ctrl and (ev.char == "c" or ev.char == "C" or key == 3)) then
        jot.input.pop_mode(handle)
        jot.notify("")
        return true
      end
      if key == 13 or key == 10 then
        jot.input.pop_mode(handle)
        if tag ~= "" then
          cb("<" .. tag .. ">", "</" .. tag .. ">")
        end
        return true
      end
      if key == 8 or key == 127 or ev.name == "Backspace" then
        tag = tag:sub(1, math.max(0, #tag - 1))
        jot.notify(prompt .. "<" .. tag .. ">")
        return true
      end
      if type(ev.char) == "string" and ev.char:match("^[%w%-_]$") then
        tag = tag .. ev.char
        jot.notify(prompt .. "<" .. tag .. ">")
        return true
      end
      return true
    end,
  })
end

local function start_add(arg)
  if type(arg) == "string" and #arg > 0 then
    if arg == "t" then
      capture_tag("Surround tag: ", apply_wrap)
      return
    end
    local o, c = pair_for(arg:sub(1, 1))
    apply_wrap(o, c)
    return
  end
  capture_char("Surround add (pair or t for tag): ", function(ch)
    if ch == "t" then
      capture_tag("Surround tag: ", apply_wrap)
    else
      local o, c = pair_for(ch)
      apply_wrap(o, c)
    end
  end)
end

local function start_delete(arg)
  if type(arg) == "string" and #arg > 0 then
    apply_delete(arg:sub(1, 1))
    return
  end
  capture_char("Surround delete (pair or t for tag): ", apply_delete)
end

local function start_change(arg)
  if type(arg) == "string" and #arg >= 2 then
    local o, c = pair_for(arg:sub(2, 2))
    apply_change(arg:sub(1, 1), o, c)
    return
  end
  capture_char("Surround change from: ", function(old_ch)
    capture_char("Surround change to (pair or t for tag): ", function(new_ch)
      if new_ch == "t" then
        capture_tag("Surround tag: ", function(o, c)
          apply_change(old_ch, o, c)
        end)
      else
        local o, c = pair_for(new_ch)
        apply_change(old_ch, o, c)
      end
    end)
  end)
end

jot.command("SurroundAdd", start_add, "Wrap word or selection in a surrounding pair")
jot.command("SurroundDelete", start_delete, "Delete surrounding pair around cursor")
jot.command("SurroundChange", start_change, "Change surrounding pair around cursor")

jot.keymap.set("v", "Shift+S", function() start_add() end, "Surround selection")
jot.keymap.set({ "n", "v" }, "Space s y", function() start_add() end, "Surround add")
jot.keymap.set("n", "Space s x", function() start_delete() end, "Surround delete")
jot.keymap.set("n", "Space s h", function() start_change() end, "Surround change")

jot.surround = {
  add = start_add,
  delete = start_delete,
  change = start_change,
}

return jot.surround
