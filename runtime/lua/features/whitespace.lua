-- Whitespace utilities (features/whitespace.lua): trim trailing spaces,
-- convert leading tabs/spaces (:Retab), and toggle trailing-space highlights.

local PRIORITY = 25
local show_marks = false
local deco_ids = {} -- buf -> { id, ... }

local function clear_marks(buf)
  local ids = deco_ids[buf]
  if ids then
    for _, id in ipairs(ids) do
      pcall(jot.decoration.delete, buf, id)
    end
  end
  deco_ids[buf] = {}
end

local function refresh_marks()
  local buf = jot.buffer.current()
  if not buf then return end
  clear_marks(buf)
  if not show_marks then
    pcall(jot.editor.request_redraw)
    return
  end
  local total = jot.buffer.line_count(buf)
  local ids = {}
  local limit = math.min(total, 5000)
  for r = 1, limit do
    local line = jot.buffer.get_line(r, buf)
    if type(line) == "string" and #line > 0 then
      local s, e = line:find("[ \t]+$")
      if s and e then
        local id = jot.decoration.set(buf, {
          row = r,
          col = s,
          width = e - s + 1,
          bg = "#7f2d34",
          priority = PRIORITY,
        })
        if id and id ~= false and id ~= 0 then
          ids[#ids + 1] = id
        end
      end
    end
  end
  deco_ids[buf] = ids
  pcall(jot.editor.request_redraw)
end

local function trim_trailing()
  local buf = jot.buffer.current()
  if not buf then return 0 end
  local lines = jot.buffer.lines(buf)
  if type(lines) ~= "table" or #lines == 0 then return 0 end
  local cleaned = 0
  local out = {}
  for i, line in ipairs(lines) do
    local trimmed = line:gsub("[ \t]+$", "")
    if trimmed ~= line then
      cleaned = cleaned + 1
    end
    out[i] = trimmed
  end
  if cleaned == 0 then
    jot.notify("TrimWhitespace: already clean")
    return 0
  end
  jot.buffer.set_lines(1, #lines, out, buf)
  if show_marks then refresh_marks() end
  jot.notify(string.format("Trimmed trailing whitespace on %d line%s", cleaned, cleaned == 1 and "" or "s"))
  return cleaned
end

local function retab(mode)
  local buf = jot.buffer.current()
  if not buf then return 0 end
  local lines = jot.buffer.lines(buf)
  if type(lines) ~= "table" or #lines == 0 then return 0 end
  local width = 2
  pcall(function()
    local w = jot.buffer.get_option("tab_size") or jot.config.get_number("tab_size", 2)
    if type(w) == "number" and w >= 1 and w <= 8 then width = w end
  end)
  local to_tabs = type(mode) == "string" and mode:lower():find("tab") ~= nil
  local spaces = string.rep(" ", width)
  local changed = 0
  local out = {}
  for i, line in ipairs(lines) do
    local indent, rest = line:match("^([ \t]*)(.*)$")
    local next_indent
    if to_tabs then
      local expanded = indent:gsub("\t", spaces)
      local ntabs = math.floor(#expanded / width)
      local rem = #expanded % width
      next_indent = string.rep("\t", ntabs) .. string.rep(" ", rem)
    else
      next_indent = indent:gsub("\t", spaces)
    end
    local updated = next_indent .. rest
    if updated ~= line then changed = changed + 1 end
    out[i] = updated
  end
  if changed == 0 then
    jot.notify("Retab: no indentation changes")
    return 0
  end
  jot.buffer.set_lines(1, #lines, out, buf)
  jot.notify(string.format("Retabbed %d line%s to %s", changed, changed == 1 and "" or "s", to_tabs and "tabs" or "spaces"))
  return changed
end

local function toggle_marks()
  show_marks = not show_marks
  refresh_marks()
  jot.notify("Trailing whitespace highlights: " .. (show_marks and "on" or "off"))
end

jot.autocmd("BufEnter", function() if show_marks then refresh_marks() end end)
jot.autocmd("BufChange", function() if show_marks then refresh_marks() end end)

jot.command("TrimWhitespace", trim_trailing, "Strip trailing whitespace across buffer")
jot.command("Retab", retab, "Convert leading indentation (spaces or tabs)")
jot.command("TrailingWhitespace", toggle_marks, "Toggle trailing whitespace highlights")

jot.keymap.set("n", "Space c Shift+W", trim_trailing, "Trim trailing whitespace")
jot.keymap.set("n", "Space u w", toggle_marks, "Toggle trailing whitespace")

jot.whitespace = {
  trim = trim_trailing,
  retab = retab,
  toggle_marks = toggle_marks,
}

return jot.whitespace
