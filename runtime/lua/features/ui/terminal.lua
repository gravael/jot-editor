return function(p)
  local write = jot.screen.write
  local base = #p.rows >= p.h and p.top_row or 0
  local selection = p.selection
  local link = p.link
  local style = { fg = p.fg, bg = p.bg }
  if p.inactive then
    write(p.x, p.y, ("[terminal inactive: shell failed or exited]"):sub(-p.w), style)
    if p.h > 1 then
      write(p.x, p.y + 1, ("[try :terminalnew or check $SHELL]"):sub(-p.w), style)
    end
    return true
  end

  for i, row in ipairs(p.rows) do
    local y = p.y + i - 1
    local full_row = base + i - 1
    local left, right = math.huge, -1
    if selection and full_row >= selection.top and full_row <= selection.bottom then
      left = full_row == selection.top and selection.left or 0
      right = full_row == selection.bottom and selection.right or math.huge
    end
    local text, cells = row[1], row[2]
    if cells then
      local start = math.max(0, #cells / 3 - p.w)
      local hovered = link and full_row == link.row
      for index = start * 3 + 1, #cells, 3 do
        local col = (index - 1) / 3
        local underlined = hovered and col >= link.left and col < link.right
        style.fg = cells[index + 1]
        style.bg = col >= left and col < right and p.selection_bg or cells[index + 2]
        style.underline = underlined and 1 or 0
        style.underline_fg = underlined and p.link_fg or -1
        write(p.x + col - start, y, cells[index], style)
      end
    else
      local start = math.max(0, #text - p.w)
      style.fg, style.bg, style.underline, style.underline_fg = p.fg, p.bg, 0, -1
      if left < right then
        for col = start, #text - 1 do
          style.bg = col >= left and col < right and p.selection_bg or p.bg
          write(p.x + col - start, y, text:sub(col + 1, col + 1), style)
        end
      else
        write(p.x, y, text:sub(start + 1), style)
      end
    end
  end
  return true
end
