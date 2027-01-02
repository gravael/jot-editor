local function utf8_cells(s)
  local n = 0
  for _ in (s or ""):gmatch("[%z\1-\127\194-\244][\128-\191]*") do
    n = n + 1
  end
  return n
end

local function utf8_trunc(s, max_cells)
  if max_cells <= 0 then return "" end
  if utf8_cells(s) <= max_cells then return s end
  local out = {}
  local count = 0
  for ch in s:gmatch("[%z\1-\127\194-\244][\128-\191]*") do
    if count >= max_cells - 1 then break end
    out[#out + 1] = ch
    count = count + 1
  end
  out[#out + 1] = "…"
  return table.concat(out)
end

local function rows(p)
  local write = jot.screen.write
  local base = #p.rows >= p.h and p.top_row or 0
  local selection = p.selection
  local link = p.link
  local style = { fg = p.fg, bg = p.bg }
  if p.inactive then
    write(p.x, p.y, ("Terminal exited. Press any key to restart or Space t n for a new shell."):sub(1, p.w), style)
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
      local stride = 4
      local start = math.max(0, #cells / stride - p.w)
      local hovered = link and full_row == link.row
      for index = start * stride + 1, #cells, stride do
        local col = (index - 1) / stride
        local attrs = cells[index + 3] or 0
        local underlined = hovered and col >= link.left and col < link.right
        local cell_ul = (attrs % 16 >= 8) and 2 or ((attrs % 8 >= 4) and 1 or 0)
        style.fg = cells[index + 1]
        style.bg = col >= left and col < right and p.selection_bg or cells[index + 2]
        style.bold = (attrs % 2) == 1
        style.italic = (attrs % 4) >= 2
        style.underline = underlined and 1 or cell_ul
        style.underline_fg = underlined and p.link_fg or -1
        write(p.x + col - start, y, cells[index], style)
      end
    else
      local start = math.max(0, #text - p.w)
      style.fg, style.bg, style.bold, style.italic, style.underline, style.underline_fg =
        p.fg, p.bg, false, false, 0, -1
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
  local hbg = p.header_bg or p.bg
  local border_bg = p.default_bg or p.bg
  local accent = p.accent or p.focused_bg or p.active
  local rule_fg = p.terminal_focused and accent or p.border
  local rule_style = { fg = rule_fg, bg = border_bg }
  local edge_style = { fg = p.border, bg = border_bg }
  local right = p.x + p.w - 1

  screen.fill(p.x, p.y, p.w, p.h, { fg = p.fg, bg = p.bg })
  screen.fill(p.x, p.header_y, p.w, 1, { fg = p.fg, bg = hbg })
  if p.rule then
    -- Flush bottom hairline (▁) sits directly on top of the panel header with
    -- zero empty gap inside and zero panel background leaking above.
    screen.fill(p.x, p.y - 1, p.w, 1, "▁", rule_style)
    local sw = p.sidebar_w or 0
    if sw > 1 and p.sidebar_bg then
      screen.fill(p.x, p.y - 1, math.min(sw - 1, p.w), 1, "▁", { fg = rule_fg, bg = p.sidebar_bg })
    end
  end
  if p.right_edge then screen.fill(right, p.y, 1, p.h, "▕", { fg = p.border, bg = p.bg }) end

  for _, tab in ipairs(p.tabs) do
    local bright = tab.active or tab.hovered
    screen.write(tab.x, p.header_y, tab.label, {
      fg = bright and p.active or p.inactive,
      bg = hbg,
      bold = bright,
      underline = tab.active and 1 or 0,
      underline_fg = tab.active and accent or -1,
    })
  end

  local action_left = p.x + p.w - 1
  for _, action in ipairs(p.actions) do
    if action.x - 1 < action_left then action_left = action.x - 1 end
  end

  if p.session_name and p.session_name ~= "" then
    local sx = p.session_name_x
    if sx - 2 > 0 and sx - 2 < action_left then
      screen.write(sx - 2, p.header_y, "│", { fg = p.separator or p.border, bg = hbg })
    end
    local badge = "  " .. p.session_name .. " "
    local badge_w = utf8_cells(badge)
    if sx + badge_w <= action_left then
      local badge_style = p.terminal_focused
        and { fg = p.focused, bg = p.focused_bg, bold = true }
        or { fg = p.active, bg = p.active_bg or hbg, bold = false }
      screen.write(sx, p.header_y, badge, badge_style)
      local cx = sx + badge_w + 1

      if not p.terminal_active then
        local tag = "exited"
        if cx + #tag + 3 <= action_left then
          screen.write(cx, p.header_y, "● ", { fg = p.close, bg = hbg, bold = true })
          screen.write(cx + 2, p.header_y, tag, { fg = p.active, bg = hbg, bold = true })
          cx = cx + #tag + 3
        end
      elseif (p.scroll_offset or 0) > 0 then
        local tag = " ↑" .. tostring(p.scroll_offset) .. " "
        local tag_w = utf8_cells(tag)
        if cx + tag_w <= action_left then
          screen.write(cx, p.header_y, tag, { fg = p.focused, bg = p.focused_bg, bold = true })
          cx = cx + tag_w + 1
        end
      elseif p.session_detail and p.session_detail ~= "" and p.session_detail ~= p.session_name then
        local avail = action_left - cx - 1
        if avail >= 6 then
          screen.write(cx, p.header_y, utf8_trunc(p.session_detail, avail), { fg = p.inactive, bg = hbg })
        end
      end
    end
  end

  local glyphs = { "+", "", "", p.zoomed and "" or "", "" }
  local colors = { p.add, p.inactive, p.inactive, p.inactive, p.close }
  for _, action in ipairs(p.actions) do
    local index = action.kind + 1
    local style = {
      fg = action.hovered and p.focused or colors[index],
      bg = action.hovered and p.focused_bg or hbg,
      bold = action.hovered,
    }
    screen.fill(action.x - 1, p.header_y, 3, 1, style)
    screen.write(action.x, p.header_y, glyphs[index], style)
  end
  return true
end

local function floating_terminal(p)
  local screen = jot.screen
  local accent = p.accent or p.focused_bg or p.fg
  local border_fg = p.is_focused and accent or p.border
  local border_bg = p.default_bg or p.bg
  local border = { fg = border_fg, bg = border_bg }
  local right, bottom = p.x + p.w - 1, p.y + p.h - 1
  if p.w > 2 and p.h > 2 then
    screen.fill(p.x + 1, p.y + 1, p.w - 2, p.h - 2, { fg = p.fg, bg = p.bg })
    screen.fill(p.x + 1, p.y, p.w - 2, 1, "▁", border)
    screen.fill(p.x + 1, bottom, p.w - 2, 1, "▔", border)
    screen.fill(p.x, p.y + 1, 1, p.h - 2, "▕", border)
    screen.fill(right, p.y + 1, 1, p.h - 2, "▏", border)
  end
  screen.write(p.x, p.y, " ", border)
  screen.write(p.x, bottom, " ", border)
  if p.w > 1 then
    screen.write(right, p.y, " ", border)
    screen.write(right, bottom, " ", border)
  end
  if p.w > 8 then
    local raw_title = (p.title and p.title ~= "") and p.title or "Floating terminal"
    local pill = "  " .. utf8_trunc(raw_title, math.max(1, p.w - 10)) .. " "
    screen.write(p.x + 2, p.y, pill, { fg = p.focused, bg = p.focused_bg, bold = true })
  end
  if (p.scroll_offset or 0) > 0 and p.w > 24 then
    local tag = " ↑" .. tostring(p.scroll_offset) .. " "
    local tag_w = utf8_cells(tag)
    screen.write(right - tag_w - 1, p.y, tag, { fg = p.focused, bg = p.focused_bg, bold = true })
  end
  if p.w >= 26 then
    local hint = p.altscreen and " Ctrl+\\ hide " or " Esc hide "
    screen.write(right - #hint - 1, bottom, hint, { fg = p.inactive or p.border, bg = border_bg })
  end
  return true
end

local function sessions(p)
  local screen = jot.screen
  local accent = p.accent or p.active
  local active_bg = p.active_bg or p.bg
  screen.fill(p.x - 1, p.y, 1, p.h, "│", { fg = p.separator, bg = p.bg })
  for i, session in ipairs(p.sessions) do
    local y = p.y + i - 1
    local row_bg = session.focused and active_bg or p.bg
    local fg = session.active and p.active or p.inactive
    screen.fill(p.x, y, p.w, 1, { fg = fg, bg = row_bg })
    if session.focused then
      screen.write(p.x, y, "▏", { fg = accent, bg = row_bg, bold = true })
      screen.write(p.x + 1, y, session.label:sub(2), { fg = fg, bg = row_bg, bold = true })
    else
      screen.write(p.x, y, session.label, { fg = fg, bg = row_bg, bold = session.active })
    end
    local close_fg = (not session.alive or session.active) and p.close or p.inactive
    screen.write(p.x + p.w - 1, y, "×", { fg = close_fg, bg = row_bg })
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
