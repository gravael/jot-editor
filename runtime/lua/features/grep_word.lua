-- Grep & Replace word under cursor across project (features/grep_word.lua):
-- Space f Shift+G launches LiveGrep prefilled with the word/selection under cursor;
-- Space f Shift+X launches Spectre Search & Replace prefilled with it.

local function is_word_byte(b)
  if not b then return false end
  return (b >= 65 and b <= 90) or (b >= 97 and b <= 122) or (b >= 48 and b <= 57) or b == 95
end

local function token_at_cursor()
  local sel = jot.buffer.get_selection()
  if type(sel) == "string" and sel ~= "" and not sel:find("\n", 1, true) then
    return sel:match("^%s*(.-)%s*$")
  end
  local buf = jot.buffer.current()
  if not buf then return nil end
  local row, col = jot.buffer.cursor()
  row = row or 1
  col = col or 1
  local line = jot.buffer.get_line(row, buf) or ""
  if #line == 0 then return nil end
  local c = math.max(1, math.min(#line, col))
  if not is_word_byte(line:byte(c)) and c > 1 and is_word_byte(line:byte(c - 1)) then
    c = c - 1
  end
  if not is_word_byte(line:byte(c)) then return nil end
  local s, e = c, c
  while s > 1 and is_word_byte(line:byte(s - 1)) do s = s - 1 end
  while e < #line and is_word_byte(line:byte(e + 1)) do e = e + 1 end
  return line:sub(s, e)
end

local function grep_word()
  local tok = token_at_cursor()
  if not tok or tok == "" then
    jot.notify("GrepWord: place cursor on a word or select text")
    return false
  end
  if jot.live_grep and type(jot.live_grep.open) == "function" then
    jot.live_grep.open(tok)
    return true
  end
  return false
end

local function replace_word_project()
  local tok = token_at_cursor()
  if not tok or tok == "" then
    jot.notify("ReplaceWordProject: place cursor on a word or select text")
    return false
  end
  if jot.spectre and type(jot.spectre.open) == "function" then
    jot.spectre.open(tok)
    return true
  end
  return false
end

jot.command("GrepWord", grep_word, "Live grep project for word or selection under cursor")
jot.command("ReplaceWordProject", replace_word_project, "Open Spectre search & replace for word under cursor")

jot.keymap.set({ "n", "v" }, "Space f Shift+G", grep_word, "Grep word under cursor")
jot.keymap.set({ "n", "v" }, "Space f Shift+X", replace_word_project, "Replace word in project")

jot.grep_word = {
  grep = grep_word,
  replace = replace_word_project,
}

return jot.grep_word
