local function rows(p)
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

local function bottom_panel(p)
  local screen = jot.screen
  local border = { fg = p.border, bg = p.bg }
  local right = p.x + p.w - 1
  screen.fill(p.x, p.y, p.w, p.h, { fg = p.fg, bg = p.bg })
  if p.rule then
    screen.fill(p.x, p.y - 1, p.w, 1, "─", border)
    if p.right_edge then screen.write(right, p.y - 1, "┐", border) end
  end
  if p.right_edge then screen.fill(right, p.y, 1, p.h, "│", border) end

  for _, tab in ipairs(p.tabs) do
    local bright = tab.active or tab.hovered
    screen.write(tab.x, p.header_y, tab.label, { fg = bright and p.active or p.inactive,
      bg = p.bg, bold = bright, underline = tab.active and 1 or 0,
      underline_fg = tab.active and p.focused or -1 })
  end
  screen.write(p.session_name_x, p.header_y, p.session_name,
    { fg = p.focused, bg = p.bg, bold = true })

  local glyphs = { "+", p.zoomed and "" or "", "" }
  local colors = { p.add, p.inactive, p.close }
  for _, action in ipairs(p.actions) do
    local index = action.kind + 1
    local style = { fg = action.hovered and p.focused or colors[index],
      bg = action.hovered and p.focused_bg or p.bg, bold = action.hovered }
    screen.fill(action.x - 1, p.header_y, 3, 1, style)
    screen.write(action.x, p.header_y, glyphs[index], style)
  end
  return true
end

local function floating_terminal(p)
  local screen = jot.screen
  local border = { fg = p.border, bg = p.bg }
  local right, bottom = p.x + p.w - 1, p.y + p.h - 1
  screen.fill(p.x, p.y, p.w, p.h, { fg = p.fg, bg = p.bg })
  screen.fill(p.x, p.y, p.w, 1, "─", border)
  screen.fill(p.x, bottom, p.w, 1, "─", border)
  screen.fill(p.x, p.y + 1, 1, p.h - 2, "│", border)
  screen.fill(right, p.y + 1, 1, p.h - 2, "│", border)
  screen.write(p.x, p.y, "┌", border)
  screen.write(p.x, bottom, "└", border)
  if p.w > 1 then
    screen.write(right, p.y, "┐", border)
    screen.write(right, bottom, "┘", border)
  end
  if p.w > 4 then
    screen.write(p.x + 2, p.y, (" Floating terminal "):sub(1, p.w - 4),
      { fg = p.focused, bg = p.bg, bold = true })
  end
  return true
end

local function sessions(p)
  local screen = jot.screen
  screen.fill(p.x - 1, p.y, 1, p.h, "│", { fg = p.separator, bg = p.bg })
  for i, session in ipairs(p.sessions) do
    local fg = session.focused and p.focused or (session.active and p.active or p.inactive)
    local label = session.focused and ("▏" .. session.label:sub(2)) or session.label
    local y = p.y + i - 1
    screen.fill(p.x, y, p.w, 1, { fg = fg, bg = p.bg })
    screen.write(p.x, y, label, { fg = fg, bg = p.bg, bold = session.active })
  end
  return true
end

local function problems(p)
  local screen = jot.screen
  local y = p.y
  local comment = { fg = p.comment, bg = p.bg }
  if p.summary ~= "" then
    screen.write(p.x, y, p.summary, comment)
    y = y + 1
  elseif #p.problems == 0 then
    screen.write(p.x, y, "No problems", comment)
  end
  local colors = { p.error, p.warning, p.info, p.hint }
  for _, problem in ipairs(p.problems) do
    local fg = colors[problem.severity] or p.fg
    local location = problem.location
    local show_location = #location + 6 < p.w
    local width = math.max(0, p.w - 3 - (show_location and #location + 2 or 0))
    local _, prefix = problem.label:find(": ", 1, true)
    local message = problem.label:sub((prefix or 0) + 1):sub(1, width)
    screen.write(p.x, y, problem.selected and "▌" or " ",
      { fg = problem.selected and p.accent or fg, bg = p.bg, bold = problem.selected })
    screen.write(p.x + 1, y, "● " .. message .. string.rep(" ", width - #message),
      { fg = fg, bg = p.bg, bold = problem.selected })
    if show_location then
      screen.write(p.x + width + 5, y, location,
        { fg = p.comment, bg = p.bg, bold = problem.selected })
    end
    y = y + 1
  end
  return true
end

return {
  rows = rows, bottom_panel = bottom_panel, floating_terminal = floating_terminal,
  sessions = sessions, problems = problems,
}
