-- Markdown table formatter & URL opener (features/markdown_tools.lua):
-- aligns pipe tables around cursor (Space c Shift+T / :FormatTable) and opens
-- the URL on the cursor line in the system browser (Space c u / :OpenUrl).

local function trim(s)
  return (s:gsub("^%s+", ""):gsub("%s+$", ""))
end

local function is_table_line(line)
  if type(line) ~= "string" then return false end
  local t = trim(line)
  return t:sub(1, 1) == "|" and t:sub(-1) == "|" and t:find("|", 2, true) ~= nil
end

local function parse_row(line)
  local t = trim(line)
  if t:sub(1, 1) == "|" then t = t:sub(2) end
  if t:sub(-1) == "|" then t = t:sub(1, -2) end
  local cells = {}
  local start = 1
  while true do
    local pos = t:find("|", start, true)
    if not pos then
      cells[#cells + 1] = trim(t:sub(start))
      break
    end
    cells[#cells + 1] = trim(t:sub(start, pos - 1))
    start = pos + 1
  end
  return cells
end

local function is_separator_row(cells)
  if #cells == 0 then return false end
  for _, c in ipairs(cells) do
    if not c:match("^:?%-+:?$") then
      return false
    end
  end
  return true
end

local function format_table()
  local buf = jot.buffer.current()
  if not buf then return false end
  local row = select(1, jot.buffer.cursor()) or 1
  local total = jot.buffer.line_count(buf)
  local cur = jot.buffer.get_line(row, buf) or ""
  if not is_table_line(cur) then
    jot.notify("FormatTable: cursor is not inside a markdown table")
    return false
  end

  local s = row
  while s > 1 and is_table_line(jot.buffer.get_line(s - 1, buf)) do
    s = s - 1
  end
  local e = row
  while e < total and is_table_line(jot.buffer.get_line(e + 1, buf)) do
    e = e + 1
  end

  local indent = (jot.buffer.get_line(s, buf) or ""):match("^(%s*)") or ""
  local parsed = {}
  local num_cols = 0
  for r = s, e do
    local cells = parse_row(jot.buffer.get_line(r, buf) or "")
    parsed[#parsed + 1] = cells
    if #cells > num_cols then num_cols = #cells end
  end

  local widths = {}
  for c = 1, num_cols do widths[c] = 3 end
  for _, cells in ipairs(parsed) do
    if not is_separator_row(cells) then
      for c = 1, num_cols do
        local w = #(cells[c] or "")
        if w > widths[c] then widths[c] = w end
      end
    end
  end

  local out = {}
  for _, cells in ipairs(parsed) do
    local sep = is_separator_row(cells)
    local parts = {}
    for c = 1, num_cols do
      local cell = cells[c] or ""
      if sep then
        local left_colon = cell:sub(1, 1) == ":"
        local right_colon = cell:sub(-1) == ":"
        local dashes = string.rep("-", math.max(1, widths[c] - (left_colon and 1 or 0) - (right_colon and 1 or 0)))
        parts[c] = (left_colon and ":" or "") .. dashes .. (right_colon and ":" or "")
      else
        parts[c] = cell .. string.rep(" ", widths[c] - #cell)
      end
    end
    out[#out + 1] = indent .. "| " .. table.concat(parts, " | ") .. " |"
  end

  jot.buffer.set_lines(s, e, out, buf)
  jot.notify(string.format("Formatted table (%d rows, %d cols)", #out, num_cols))
  return true
end

local function extract_url(line, col)
  if type(line) ~= "string" or line == "" then return nil end
  local best = nil
  local pos = 1
  while true do
    local s, e = line:find("https?://[^%s%)%]%>%\"%'`]+", pos)
    if not s then break end
    local url = line:sub(s, e):gsub("[.,;:!?]+$", "")
    if col and col >= s and col <= e then
      return url
    end
    if not best then best = url end
    pos = e + 1
  end
  return best
end

local function shell_quote(s)
  return "'" .. tostring(s):gsub("'", "'\\''") .. "'"
end

local function open_url()
  local buf = jot.buffer.current()
  if not buf then return false end
  local row, col = jot.buffer.cursor()
  local line = jot.buffer.get_line(row or 1, buf) or ""
  local url = extract_url(line, col)
  if not url then
    jot.notify("OpenUrl: no URL found on line")
    return false
  end
  local override = os.getenv("JOT_OPEN_URL_CMD")
  local opener = (override and override ~= "") and override or "xdg-open"
  jot.job.capture(opener .. " " .. shell_quote(url) .. " >/dev/null 2>&1 &", ".", function() end)
  jot.notify("Opening " .. url)
  return url
end

jot.command("FormatTable", format_table, "Align markdown pipe table around cursor")
jot.command("OpenUrl", open_url, "Open URL under cursor in browser")

jot.keymap.set("n", "Space c Shift+T", format_table, "Format markdown table")
jot.keymap.set("n", "Space c u", open_url, "Open URL on line")

jot.markdown_tools = {
  format_table = format_table,
  open_url = open_url,
  extract_url = extract_url,
}

return jot.markdown_tools
