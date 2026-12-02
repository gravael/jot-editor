local ui = require("jot.lib.ui")

local function paint(p)
  local screen = jot.screen
  local x, y = p.x, p.y
  local fg, bg = p.fg, p.bg
  local plain = { fg = fg, bg = bg }
  local number = { fg = p.number_fg, bg = bg }
  local tint = { fg = fg, bg = p.cursor_line_bg }
  screen.fill(x, y, p.w, p.h, plain)

  if p.unsupported or p.placeholder then
    local text = "Unsupported Type"
    local width = p.w
    if p.placeholder then
      text = "Open or create empty file to start editing."
      width = p.content_width
      local available = math.max(1, width - 4)
      if #text > available then
        text = available > 3 and text:sub(1, available - 3) .. "..." or text:sub(1, available)
      end
    elseif ui.width(text) > width then
      text = ui.take(text, math.max(0, width - 1)) .. "…"
    end
    screen.write(x + math.max(0, math.floor((width - ui.width(text)) / 2)),
      y + math.floor(p.h / 2), text, { fg = p.comment, bg = bg })
    if p.unsupported then return true end
  end

  for i = 1, #p.rows, 3 do
    local row = y + (i - 1) / 3
    local line = p.rows[i]
    if line < 0 then
      number.fg, number.bg = p.number_fg, bg
      screen.write(x + 1, row, "~", number)
    else
      local band, diagnostic = p.rows[i + 1], p.rows[i + 2]
      local on_cursor = line == p.cursor_line
      local highlight = on_cursor and p.highlight_cursor_line
      if band >= 0 then
        tint.bg = band
        screen.fill(x, row, p.content_width, 1, tint)
      elseif highlight then
        tint.bg = p.cursor_line_bg
        screen.fill(x + 1, row, math.min(p.gutter_width, p.content_width - 1), 1, tint)
      end
      number.bg = band >= 0 and band or (highlight and p.cursor_line_bg or p.number_bg)
      number.fg = on_cursor and p.cursor_number_fg or (diagnostic >= 0 and diagnostic or p.number_fg)
      local display_number = line + 1
      if p.relative_numbers and not on_cursor then display_number = math.abs(line - p.cursor_line) end
      screen.write(x + 1, row, tostring(display_number) .. " ", number)
    end
  end
  return true
end

local function minimap(p)
  local screen = jot.screen
  local style = { fg = p.fg, bg = p.bg }
  screen.fill(p.x, p.y, p.w, p.h, style)
  if p.lines == 0 then return true end

  local ratio = math.min(1, p.h / p.lines)
  screen.fill(p.x, p.y + math.floor(p.scroll * ratio), p.w,
    math.max(1, math.floor(p.viewport_height * ratio)), { fg = p.fg, bg = p.selection_bg })

  local indices = {}
  for row = 1, p.h do indices[row] = math.floor((row - 1) / ratio) end
  for row, line in ipairs(p.sample(indices)) do
    local text, colors = line[1], line[2]
    for start = 1, #text, 4 do
      local offset = text:sub(start, start + 3):find("%S")
      if offset then
        local color = colors[start + offset - 1]
        style.fg = color and color ~= 0 and color or p.fg
        screen.write(p.x + (start - 1) / 4, p.y + row - 1, "█", style)
      end
    end
  end
  return true
end

local function selection(p)
  local screen = jot.screen
  local cursor = { fg = p.fg, bg = p.bg }
  local extra = { fg = p.cursor_fg, bg = p.cursor_bg }
  local selected = { bg = p.selection_bg }
  for x = p.x, p.x + p.width - 1 do
    if x == p.cursor_x then
      screen.write(x, p.y, " ", cursor)
    else
      local existing = screen.cell(x, p.y)
      local glyph = existing and existing.text ~= "" and existing.text or " "
      if p.point_carets[x] then
        extra.bold = existing and existing.bold or false
        screen.write(x, p.y, glyph, extra)
      else
        selected.fg = existing and existing.fg or p.selection_fg
        selected.bold = existing and existing.bold or false
        selected.italic = existing and existing.italic or false
        selected.underline = existing and existing.underline or 0
        selected.underline_fg = existing and existing.underline_fg or -1
        screen.write(x, p.y, glyph, selected)
      end
    end
  end
  return true
end

local function text(p)
  local write = jot.screen.write
  local style = {}
  local runs = p.runs
  for i = 1, #runs, 11 do
    style.fg, style.bg = runs[i + 3], runs[i + 4]
    local weight = runs[i + 5]
    style.bold, style.italic = weight % 2 == 1, weight >= 2
    style.underline, style.underline_fg = runs[i + 6], runs[i + 7]
    style.fg_rgb, style.bg_rgb = runs[i + 8], runs[i + 9]
    style.dim = runs[i + 10] ~= 0
    write(runs[i], runs[i + 1], runs[i + 2], style)
  end
  return true
end

local function fold_suffix(p)
  local text = "… " .. tostring(p.count) .. " lines"
  if #text <= p.available then
    jot.screen.write(p.x, p.y, text, { fg = p.fg, bg = p.bg })
  end
  return true
end

return { paint = paint, text = text, minimap = minimap, selection = selection, fold_suffix = fold_suffix }
