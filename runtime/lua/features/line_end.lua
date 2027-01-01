-- Comment-aware end-of-line punctuation toggle (features/line_end.lua):
-- toggles trailing ';' (Space s ;) or ',' (Space s ,) on the cursor line or
-- visual selection without moving the cursor or breaking trailing comments.

local function find_comment_start(line, ft)
  ft = (ft or ""):gsub("^%.", ""):lower()
  local markers
  if ft == "py" or ft == "python" or ft == "sh" or ft == "bash" or ft == "zsh"
      or ft == "rb" or ft == "ruby" or ft == "yaml" or ft == "yml" or ft == "toml" then
    markers = { "#" }
  elseif ft == "lua" or ft == "sql" or ft == "hs" then
    markers = { "--" }
  else
    markers = { "//" }
  end

  local quote = nil
  local i = 1
  local n = #line
  while i <= n do
    local ch = line:sub(i, i)
    if quote then
      if ch == "\\" then
        i = i + 2
      elseif ch == quote then
        quote = nil
        i = i + 1
      else
        i = i + 1
      end
    else
      if ch == '"' or ch == "'" or ch == "`" then
        quote = ch
        i = i + 1
      else
        for _, m in ipairs(markers) do
          if line:sub(i, i + #m - 1) == m then
            return i
          end
        end
        i = i + 1
      end
    end
  end
  return nil
end

local function toggle_char_on_line(line, ch, ft)
  if not line:match("%S") then return line end
  local cpos = find_comment_start(line, ft)
  local code = cpos and line:sub(1, cpos - 1) or line
  local comment = cpos and line:sub(cpos) or ""
  local trimmed, trailing = code:match("^(.-)(%s*)$")
  if trimmed == "" then return line end
  if trimmed:sub(-1) == ch then
    trimmed = trimmed:sub(1, -2)
  else
    trimmed = trimmed .. ch
  end
  return trimmed .. trailing .. comment
end

local function toggle_eol(ch)
  local buf = jot.buffer.current()
  if not buf then return false end
  local row, col = jot.buffer.cursor()
  row = row or 1
  col = col or 1
  local ft = jot.buffer.filetype(buf) or ""
  local sel = jot.buffer.selection(buf)
  local s, e = row, row
  if type(sel) == "table" and sel.active then
    s = math.min(sel.start_line or row, sel.end_line or row)
    e = math.max(sel.start_line or row, sel.end_line or row)
  end

  local out = {}
  for r = s, e do
    local l = jot.buffer.get_line(r, buf) or ""
    out[#out + 1] = toggle_char_on_line(l, ch, ft)
  end
  jot.buffer.set_lines(s, e, out, buf)
  pcall(jot.buffer.clear_selection, buf)
  jot.cursor.set(row, col)
  return true
end

jot.command("ToggleSemi", function() toggle_eol(";") end, "Toggle trailing semicolon on line or selection")
jot.command("ToggleComma", function() toggle_eol(",") end, "Toggle trailing comma on line or selection")

jot.keymap.set({ "n", "v" }, "Space s ;", function() toggle_eol(";") end, "Toggle trailing ;")
jot.keymap.set({ "n", "v" }, "Space s ,", function() toggle_eol(",") end, "Toggle trailing ,")

jot.line_end = {
  toggle_semi = function() return toggle_eol(";") end,
  toggle_comma = function() return toggle_eol(",") end,
}

return jot.line_end
