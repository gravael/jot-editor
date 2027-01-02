local ui = require("jot.lib.ui")

local function minibuffer(p)
  local screen = jot.screen
  local style = { fg = p.fg, bg = p.bg }
  screen.fill(0, p.y, p.w, 1, style)
  screen.write(0, p.y, ui.truncate(p.label .. p.input, p.w), style)
  local hint
  if p.matches > 0 then
    hint = p.matches .. " match(es)"
  elseif p.search then
    hint = p.regex and "regexp" or "plain"
  end
  if hint and ui.width(hint) + 2 < p.w then
    screen.write(p.w - ui.width(hint) - 1, p.y, hint, { fg = p.comment, bg = p.bg })
  end
  return true
end

local function image_view(p)
  local screen = jot.screen
  screen.fill(p.x, p.y, p.w, p.h, { fg = p.fg, bg = p.bg })
  local view = p.view
  if not view then return true end
  screen.fill(view.x, view.y, view.w, view.h, { fg = p.fg, bg = p.panel_bg })
  if view.status ~= "" then
    screen.write(view.x + 2, view.y, " " .. view.status .. " ", { fg = p.comment, bg = p.bg })
  end
  local style = { fg = p.fg, bg = p.bg }
  for row, cells in ipairs(view.preview) do
    local y = view.y + row
    if type(cells) == "string" then
      style.bg = p.bg
      screen.write(view.x + 1, y, cells, style)
    else
      for col, color in ipairs(cells) do
        style.bg = color
        screen.write(view.x + col, y, " ", style)
      end
    end
  end
  return true
end

local function pane_border(p)
  local screen = jot.screen
  local style = { fg = p.fg, bg = p.bg }
  local right, bottom = p.x + p.w - 1, p.y + p.h - 1
  if p.top then
    screen.fill(p.x, p.y, p.w, 1, "─", style)
    if p.left then screen.write(p.x, p.y, "┌", style) end
    if p.right and p.w > 1 then screen.write(right, p.y, "┐", style) end
  end
  if p.bottom then
    screen.fill(p.x, bottom, p.w, 1, "─", style)
    if p.left then screen.write(p.x, bottom, p.join_left and "┴" or "└", style) end
    if p.right and p.w > 1 then screen.write(right, bottom, p.join_right and "┴" or "┘", style) end
  end
  local start_row = p.y + (p.top and 1 or 0)
  local height = p.h - (p.top and 1 or 0) - (p.bottom and 1 or 0)
  if p.left then screen.fill(p.x, start_row, 1, height, "│", style) end
  if p.right then screen.fill(right, start_row, 1, height, p.flush_right and "▕" or "│", style) end
  return true
end

local function resize_guide(p)
  jot.screen.fill(p.x, p.y, p.w, p.h, p.w == 1 and "│" or "─",
    { fg = p.fg, bg = p.bg, bold = true })
  return true
end

local function menu_bar(p)
  local screen = jot.screen
  local normal = { fg = p.fg, bg = p.bg }
  local selected = { fg = p.selected_fg, bg = p.selected_bg, bold = true }
  screen.fill(0, 0, p.w, 1, normal)
  local x = 0
  for i, label in ipairs(p.labels) do
    local text = " " .. label .. " "
    screen.write(x, 0, text, i - 1 == p.selected and selected or normal)
    x = x + #text
  end
  return true
end

return {
  minibuffer = minibuffer, image_view = image_view,
  pane_border = pane_border, resize_guide = resize_guide, menu_bar = menu_bar,
}
