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

return { minibuffer = minibuffer, image_view = image_view }
