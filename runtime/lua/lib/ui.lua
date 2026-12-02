-- Layout for Lua UI: the cell math a float or a panel otherwise rewrites.
--
-- Terminals count cells, Lua strings count bytes, and a wide glyph takes two of
-- one and three of the other. Every function here measures through M.width, so
-- CJK names, combining marks and plain ASCII line up in the same table.
--
-- `open` and `list` sit on top of `jot.ui.buffer` and `jot.ui.float`: they size
-- the box from its content, center it, catch the keys, and tear the buffer down
-- with the window. A plugin that needs a dashboard, a help card or a menu
-- writes the lines and lets this place them.
local M = {}

local ESC = 27
local ENTER = 13
local UP = 1008
local DOWN = 1009

-- Ranges that occupy no column: combining marks, joiners, variation selectors.
local function zero_width(cp)
  return (cp >= 0x0300 and cp <= 0x036F)
      or (cp >= 0x1AB0 and cp <= 0x1AFF)
      or (cp >= 0x1DC0 and cp <= 0x1DFF)
      or (cp >= 0x20D0 and cp <= 0x20FF)
      or (cp >= 0xFE00 and cp <= 0xFE0F)
      or (cp >= 0xFE20 and cp <= 0xFE2F)
      or cp == 0x200D
      or cp == 0xFEFF
end

-- Cells one codepoint takes: 2 for the East Asian wide blocks and emoji, 0 for
-- the marks above, 1 for everything else.
function M.rune_width(cp)
  if zero_width(cp) then
    return 0
  end
  if cp >= 0x1100 and (cp <= 0x115F or cp == 0x2329 or cp == 0x232A
      or (cp >= 0x2E80 and cp <= 0xA4CF and cp ~= 0x303F)
      or (cp >= 0xAC00 and cp <= 0xD7A3) or (cp >= 0xF900 and cp <= 0xFAFF)
      or (cp >= 0xFE30 and cp <= 0xFE4F) or (cp >= 0xFF00 and cp <= 0xFF60)
      or (cp >= 0xFFE0 and cp <= 0xFFE6) or (cp >= 0x1F300 and cp <= 0x1FAFF)
      or (cp >= 0x20000 and cp <= 0x3FFFD)) then
    return 2
  end
  return 1
end

-- A string's runes as {char, width} pairs. Bytes that are not UTF-8 count one
-- cell each instead of raising: a float renders whatever a job printed.
local function codepoints(text)
  local out = {}
  if text == nil or text == "" then
    return out
  end
  text = tostring(text)
  if utf8.len(text) == nil then
    for i = 1, #text do
      out[#out + 1] = { text:sub(i, i), 1 }
    end
    return out
  end
  for _, cp in utf8.codes(text) do
    out[#out + 1] = { utf8.char(cp), M.rune_width(cp) }
  end
  return out
end

function M.width(text)
  local cells = 0
  for _, r in ipairs(codepoints(text)) do
    cells = cells + r[2]
  end
  return cells
end

function M.runes(text)
  if text == nil then
    return 0
  end
  text = tostring(text)
  return utf8.len(text) or #text
end

-- Rune-safe prefix of at most `cells` columns.
function M.take(text, cells)
  if not text or cells <= 0 then
    return ""
  end
  local out = {}
  local used = 0
  for _, r in ipairs(codepoints(text)) do
    if used + r[2] > cells then
      return table.concat(out)
    end
    out[#out + 1] = r[1]
    used = used + r[2]
  end
  return tostring(text)
end

-- The part of `text` covering `cells` columns from `start` (0-based). A wide
-- glyph that crosses the start is included whole, so the slice never returns a
-- broken sequence.
function M.slice(text, start, cells)
  if not text or cells <= 0 then
    return ""
  end
  start = math.max(0, start or 0)
  local out = {}
  local pos = 0
  local stop = start + cells
  for _, r in ipairs(codepoints(text)) do
    local from, to = pos, pos + r[2]
    pos = to
    if to > start and from < stop then
      out[#out + 1] = r[1]
    end
    if pos >= stop then
      break
    end
  end
  return table.concat(out)
end

-- At most `cells` columns, ending in `suffix` when anything was cut. Pass ""
-- for a plain prefix.
-- At most `n` runes, for the callers that count characters rather than cells.
function M.truncate_runes(text, n)
  text = text and tostring(text) or ""
  if n < 0 then
    n = 0
  end
  local out = {}
  local count = 0
  for _, r in ipairs(codepoints(text)) do
    if count >= n then
      return table.concat(out)
    end
    out[#out + 1] = r[1]
    count = count + 1
  end
  return text
end

function M.pad_runes(text, n)
  text = text and tostring(text) or ""
  n = math.max(0, n or 0)
  local count = M.runes(text)
  if count >= n then
    return M.truncate_runes(text, n)
  end
  return text .. string.rep(" ", n - count)
end

function M.truncate(text, cells, suffix)
  text = text and tostring(text) or ""
  if cells <= 0 then
    return ""
  end
  if M.width(text) <= cells then
    return text
  end
  suffix = suffix == nil and "…" or tostring(suffix)
  local room = cells - M.width(suffix)
  if room <= 0 then
    return M.take(suffix, cells)
  end
  return M.take(text, room) .. suffix
end

-- Pads to exactly `cells` columns: `align` is "left" (default), "right" or
-- "center". Text wider than the box is cut with no suffix, because a padded
-- row that overshoots would push the next column out of line.
function M.pad(text, cells, align)
  text = text and tostring(text) or ""
  cells = math.max(0, cells or 0)
  local used = M.width(text)
  if used > cells then
    return M.take(text, cells)
  end
  local gap = cells - used
  if align == "right" then
    return string.rep(" ", gap) .. text
  end
  if align == "center" then
    local left = math.floor(gap / 2)
    return string.rep(" ", left) .. text .. string.rep(" ", gap - left)
  end
  return text .. string.rep(" ", gap)
end

-- One row with `left` at the start and `right` at the end, `cells` wide. The
-- left text gives way first, because the right one is usually the count.
function M.bar(left, right, cells)
  left = left and tostring(left) or ""
  right = right and tostring(right) or ""
  cells = math.max(0, cells or 0)
  local right_w = M.width(right)
  if right_w >= cells then
    return M.take(right, cells)
  end
  local left_w = cells - right_w
  local gap = left_w - M.width(left)
  if gap < 0 then
    left = M.take(left, left_w)
    gap = left_w - M.width(left)
  end
  return left .. string.rep(" ", math.max(0, gap)) .. right
end

-- Words wrapped to `cells` columns. An explicit newline starts a new row, and a
-- word longer than the row is cut rather than pushed past the edge.
function M.wrap(text, cells)
  cells = math.max(1, cells or 1)
  local out = {}
  for paragraph in (tostring(text or "") .. "\n"):gmatch("(.-)\n") do
    if paragraph == "" then
      out[#out + 1] = ""
    else
      local line = ""
      for word in paragraph:gmatch("%S+") do
        local rest = word
        while M.width(rest) > cells do
          if line ~= "" then
            out[#out + 1] = line
            line = ""
          end
          local head = M.take(rest, math.max(cells, 2))
          out[#out + 1] = head
          rest = rest:sub(#head + 1)
        end
        if rest ~= "" then
          if line == "" then
            line = rest
          elseif M.width(line) + 1 + M.width(rest) <= cells then
            line = line .. " " .. rest
          else
            out[#out + 1] = line
            line = rest
          end
        end
      end
      if line ~= "" then
        out[#out + 1] = line
      end
    end
  end
  return out
end

-- Rows of cells aligned into columns. `rows` is a list of lists of strings;
-- `opts.headers` is an optional first row, `opts.gap` the spaces between
-- columns (2), `opts.width` a total to fit into, and `opts.align` a per-column
-- "left"/"right"/"center" list or one string for all.
function M.table(rows, opts)
  opts = opts or {}
  local gap = opts.gap or 2
  local all = {}
  if opts.headers then
    all[#all + 1] = opts.headers
  end
  for _, row in ipairs(rows or {}) do
    all[#all + 1] = row
  end
  local columns = 0
  for _, row in ipairs(all) do
    columns = math.max(columns, #row)
  end
  if columns == 0 then
    return {}
  end
  local widths = {}
  for c = 1, columns do
    widths[c] = 0
  end
  for _, row in ipairs(all) do
    for c = 1, columns do
      widths[c] = math.max(widths[c], M.width(row[c]))
    end
  end
  if opts.width then
    local function total()
      local n = gap * (columns - 1)
      for c = 1, columns do
        n = n + widths[c]
      end
      return n
    end
    while total() > opts.width do
      local widest = 1
      for c = 2, columns do
        if widths[c] > widths[widest] then
          widest = c
        end
      end
      if widths[widest] <= 1 then
        break
      end
      widths[widest] = widths[widest] - 1
    end
  end
  local lines = {}
  for _, row in ipairs(all) do
    local cells = {}
    for c = 1, columns do
      local align = type(opts.align) == "table" and opts.align[c] or opts.align
      cells[#cells + 1] = M.pad(row[c], widths[c], align)
    end
    lines[#lines + 1] = table.concat(cells, string.rep(" ", gap))
  end
  return lines
end

-- Replaces every line of a scratch buffer. The buffer starts with one empty
-- line, and set_lines is end-exclusive, so the count is read rather than
-- guessed with -1.
local function buffer_lines(buf)
  return jot.ui.buffer.get_lines(buf, 0, -1, false) or {}
end

local function replace_lines(buf, lines)
  local current = buffer_lines(buf)
  if #lines == 0 then
    lines = { "" }
  end
  return jot.ui.buffer.set_lines(buf, 0, #current, true, lines)
end

local function screen_size()
  local ok, info = pcall(jot.viewport.info)
  local window = ok and info and info.window or nil
  local width = window and window.width or 80
  local height = window and window.height or 24
  local status = window and window.status_height or 1
  return math.max(1, width), math.max(1, height - status)
end

local function title_text(title)
  if not title or title == "" then
    return nil
  end
  title = tostring(title)
  if title:sub(1, 1) ~= " " then
    title = " " .. title
  end
  if title:sub(-1) ~= " " then
    title = title .. " "
  end
  return title
end

local function close_handle(handle)
  if handle.win and jot.ui.float.is_valid(handle.win) then
    jot.ui.float.close(handle.win)
  end
  if handle.buf then
    jot.ui.buffer.delete(handle.buf)
  end
  handle.win = nil
  handle.buf = nil
end

-- A float sized from its lines: `open{ title, lines, width, height }`.
--
-- Width and height are cells including the border; omit them to fit the
-- content. The box is centered unless `row`/`col` say otherwise, and it is
-- clamped to the editor area. Esc closes it, `quit_key` (default "q") does the
-- same, and `on_key(event, handle)` sees keys first and can return true to
-- take one. Every other key is swallowed, so the editor behind does not react;
-- pass `pass_keys = true` to let them through.
function M.open(opts)
  opts = opts or {}
  local vw, vh = screen_size()
  local lines = {}
  for _, line in ipairs(opts.lines or {}) do
    lines[#lines + 1] = tostring(line)
  end
  local title = title_text(opts.title)
  local width = opts.width
  if not width then
    local inner = title and M.width(title) or 0
    for _, line in ipairs(lines) do
      inner = math.max(inner, M.width(line))
    end
    width = inner + 2
  end
  width = math.max(3, math.min(width, vw))
  local inner_w = width - 2
  for i, line in ipairs(lines) do
    lines[i] = M.truncate(line, inner_w, "")
  end
  local height = opts.height or (#lines + 2)
  height = math.max(3, math.min(height, vh))
  local rows = height - 2
  while #lines > rows do
    table.remove(lines)
  end
  while #lines < rows do
    lines[#lines + 1] = ""
  end
  local row = opts.row or math.floor((vh - height) / 2)
  local col = opts.col or math.floor((vw - width) / 2)
  local buf = jot.ui.buffer.create(false, true)
  replace_lines(buf, lines)
  local handle = { buf = buf }
  handle.win = jot.ui.float.open(buf, {
    relative = "editor",
    row = math.max(0, row),
    col = math.max(0, col),
    width = width,
    height = height,
    border = opts.border or "rounded",
    title = title,
    fg = opts.fg,
    bg = opts.bg,
    zindex = opts.zindex,
  })
  local quit = opts.quit_key == nil and "q" or opts.quit_key
  local quit_code = quit and #quit == 1 and quit:byte() or nil
  handle.set_lines = function(next_lines)
    local next_rows = {}
    for _, line in ipairs(next_lines or {}) do
      next_rows[#next_rows + 1] = M.truncate(tostring(line), inner_w, "")
    end
    while #next_rows < rows do
      next_rows[#next_rows + 1] = ""
    end
    replace_lines(buf, next_rows)
  end
  handle.append = function(line)
    local current = buffer_lines(buf)
    jot.ui.buffer.set_lines(buf, #current, #current, true, { tostring(line) })
  end
  handle.close = function()
    close_handle(handle)
  end
  jot.ui.float.on_key(handle.win, function(event)
    if opts.on_key and opts.on_key(event, handle) then
      return true
    end
    if event.key == ESC or (quit_code and event.key == quit_code) then
      handle.close()
      return true
    end
    return not opts.pass_keys
  end)
  return handle
end

-- A pickable list: `list{ title, items, on_select }`.
--
-- Rows are strings or `{ label = ..., detail = ... }`. `on_select(item, index)`
-- runs on Enter; the list closes after it unless `keep_open` is set. Movement
-- is j/k, the arrow keys, or Ctrl+N/Ctrl+P, and the window scrolls under the
-- selection.
function M.list(opts)
  opts = opts or {}
  local vw, vh = screen_size()
  local items = opts.items or {}
  local labels = {}
  local details = {}
  local inner = 0
  for i, item in ipairs(items) do
    local label, detail
    if type(item) == "table" then
      label = tostring(item.label or item.text or "")
      detail = item.detail and tostring(item.detail) or nil
    else
      label = tostring(item)
    end
    labels[i] = label
    details[i] = detail
    local n = M.width(label) + 2
    if detail then
      n = n + 1 + M.width(detail)
    end
    inner = math.max(inner, n)
  end
  local title = title_text(opts.title)
  if title then
    inner = math.max(inner, M.width(title))
  end
  local width = math.max(4, math.min(opts.width or (inner + 2), vw))
  local visible = opts.height or math.min(math.max(#items, 1), 12)
  local height = math.min(visible + 2, vh)
  local rows = height - 2
  local selected = opts.selected or 1
  if selected < 1 then
    selected = 1
  end
  if selected > #items and #items > 0 then
    selected = #items
  end
  local top = 1
  local row = opts.row or math.floor((vh - height) / 2)
  local col = opts.col or math.floor((vw - width) / 2)
  local buf = jot.ui.buffer.create(false, true)
  local handle = { buf = buf }
  local inner_w = width - 2
  local next_code = string.byte("j")
  local prev_code = string.byte("k")

  local function render()
    local lines = {}
    if top > selected then
      top = selected
    end
    if selected >= top + rows then
      top = selected - rows + 1
    end
    for r = 1, rows do
      local i = top + r - 1
      if i > #items then
        lines[r] = ""
      else
        local marker = i == selected and "> " or "  "
        local label = marker .. labels[i]
        local detail = details[i]
        local body
        if detail and M.width(label) + 1 + M.width(detail) <= inner_w then
          body = M.bar(label, detail, inner_w)
        else
          body = M.pad(label, inner_w)
        end
        lines[r] = body
      end
    end
    replace_lines(buf, lines)
  end

  handle.win = jot.ui.float.open(buf, {
    relative = "editor",
    row = math.max(0, row),
    col = math.max(0, col),
    width = width,
    height = height,
    border = opts.border or "rounded",
    title = title,
    fg = opts.fg,
    bg = opts.bg,
    zindex = opts.zindex,
  })
  handle.selected = function()
    return items[selected], selected
  end
  handle.index = function()
    return selected
  end
  handle.refresh = render
  handle.close = function()
    close_handle(handle)
  end
  handle.select = function(index)
    if #items == 0 then
      return
    end
    selected = math.max(1, math.min(index, #items))
    render()
  end
  render()

  jot.ui.float.on_key(handle.win, function(event)
    if opts.on_key and opts.on_key(event, handle) then
      return true
    end
    local key = event.key
    local ctrl = event.ctrl
    if key == ESC then
      handle.close()
      return true
    end
    if key == DOWN or key == next_code or (ctrl and key == 14) then
      handle.select(selected + 1)
      return true
    end
    if key == UP or key == prev_code or (ctrl and key == 16) then
      handle.select(selected - 1)
      return true
    end
    if key == ENTER then
      local item = items[selected]
      if opts.on_select and item ~= nil then
        opts.on_select(item, selected)
      end
      if not opts.keep_open then
        handle.close()
      end
      return true
    end
    return not opts.pass_keys
  end)
  return handle
end

-- Maps a markdown fence language tag to a file extension the syntax
-- highlighter understands.
function M.fence_extension(lang)
  lang = lang:lower():gsub("^%s+", ""):gsub("%s+$", "")
  local map = {
    ["c++"] = ".cpp", cpp = ".cpp", cc = ".cpp", cxx = ".cpp",
    c = ".c",
    ["python"] = ".py", py = ".py",
    ["javascript"] = ".js", js = ".js", jsx = ".jsx",
    ["typescript"] = ".ts", ts = ".ts", tsx = ".tsx",
    ["rust"] = ".rs", rs = ".rs",
    ["go"] = ".go", golang = ".go",
    ["bash"] = ".sh", sh = ".sh", ["shell"] = ".sh", zsh = ".sh",
    json = ".json", html = ".html", css = ".css", xml = ".xml",
    ["yaml"] = ".yaml", yml = ".yaml", toml = ".toml",
    ["markdown"] = ".md", md = ".md",
    cmake = ".cmake",
    ["make"] = ".make", makefile = ".make", dockerfile = ".dockerfile",
    lua = ".lua",
  }
  return map[lang] or ""
end

-- Highlights one code line via jot.syntax.highlight and maps the returned
-- token kinds to theme colors. Returns {{start, len, fg}, ...} with byte
-- offsets into `ln` (empty when nothing matches).
function M.highlight_line(ln, ext, colors)
  local spans = {}
  if ext == "" or not colors or not jot or type(jot.syntax) ~= "table" then
    return spans
  end
  local ok, caps = pcall(jot.syntax.highlight, ext, ln)
  if not ok or type(caps) ~= "table" then
    return spans
  end
  for _, cap in ipairs(caps) do
    if type(cap) == "table" and cap.kind then
      local color = colors[cap.kind]
      if color then
        spans[#spans + 1] = { start = cap.start, len = cap.len, fg = color }
      end
    end
  end
  return spans
end

return M
