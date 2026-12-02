return function(p)
  local screen = jot.screen
  local colors = p.colors
  local gutter = { fg = colors.comment, bg = colors.inactive_bg }
  local y = p.y

  local function label(x, text, width)
    if x < 0 or text == "" then return end
    if width > 0 then screen.fill(x, y, width, 1, gutter) end
    screen.write(x, y, text, gutter)
  end

  if p.pane then screen.fill(p.x, y, p.w, 1, { fg = colors.inactive_fg, bg = colors.inactive_bg }) end
  label(p.left_x, p.left_label, p.left_width)
  for _, tab in ipairs(p.tabs) do
    local fg, bg = colors.inactive_fg, colors.inactive_bg
    if tab.active then
      fg, bg = colors.active_fg, colors.active_bg
    elseif tab.hovered and not p.dragging then
      fg, bg = colors.hover_fg, colors.hover_bg
    elseif tab.git_fg then
      fg, bg = tab.git_fg, tab.git_bg
    end

    local style = { fg = fg, bg = bg, bold = tab.active, italic = tab.preview }
    if p.pane then
      screen.write(tab.x, y, "▌", { fg = tab.active and colors.border or colors.separator,
        bg = bg, bold = tab.active })
    else
      screen.fill(tab.x, y, tab.width, 1, { fg = fg, bg = bg })
    end
    if tab.jump ~= "" then
      screen.write(tab.x + 1, y, tab.jump, { fg = colors.target, bg = bg })
    elseif tab.icon ~= "" then
      style.fg = tab.icon_fg >= 0 and tab.icon_fg or fg
      screen.write(tab.x + 1, y, tab.icon, style)
      style.fg = fg
    end
    screen.write(tab.label_x, y, tab.label, style)
    if tab.marker_x and tab.marker_x >= 0 then
      if tab.pinned then screen.write(tab.marker_x, y, "󰣔", { fg = colors.pin, bg = bg }) end
      if tab.elsewhere then
        screen.write(tab.marker_x + (tab.pinned and 1 or 0), y, "", { fg = colors.other, bg = bg })
      end
    end
    local close = not tab.hidden_close and (p.pane or tab.active or tab.hovered)
    screen.write(tab.close_x, y, close and "×" or " ",
      { fg = tab.active and colors.close or colors.comment, bg = bg })
  end
  if p.right_width > 0 then screen.fill(p.right_x, y, p.right_width, 1, gutter) end
  label(p.overflow_x, p.overflow_label, 0)
  if p.drop_x >= 0 then
    screen.write(p.drop_x, y, "│", { fg = colors.drop, bg = colors.active_bg, bold = p.pane })
  end
  return true
end
