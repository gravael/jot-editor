-- Popup - part of the Lua UI kit.
-- Split out of features/ui.lua so each surface stays small and
-- focused; features/ui.lua is the orchestrator that requires
-- every module and registers the handlers.
local h = require("jot_ui.helpers")
local close = h.close
local truncate = h.truncate
local pad = h.pad
local present_panel = h.present_panel
local function popup(p)
  if not p then
    close("popup")
    return true
  end
  local colors = p.colors or {}
  local fg = colors.fg or 7
  local bg = colors.panel_bg or colors.bg or 0
  local comment = colors.comment or 8
  local accent = colors.accent or 6

  local inner_w = math.max(1, p.w - 2)
  local inner_h = math.max(1, p.h - 2)
  local lines = p.lines or {}
  local scroll = math.max(0, p.scroll or 0)
  local rows = {}
  for i = 1, inner_h do
    local idx = scroll + i
    if idx > #lines then
      break
    end
    rows[#rows + 1] = { text = pad(truncate(lines[idx] or "", inner_w), inner_w), fg = fg, bg = bg }
  end
  local footer
  if #lines > inner_h then
    local last = math.min(#lines, scroll + inner_h)
    footer = tostring(scroll + 1) .. "-" .. tostring(last) .. "/" .. tostring(#lines)
  end
  return present_panel("popup",
                       p,
                       rows,
                       { title = p.title and p.title ~= "" and " " .. p.title or nil,
                         title_fg = accent,
                         footer = footer })
end

-- ---------------------------------------------------------------------------
-- Save-as / quit prompts
-- ---------------------------------------------------------------------------

local function save_prompt(p)
  if not p then
    close("save_prompt")
    return true
  end
  local colors = p.colors or {}
  local fg = colors.fg or 7
  local bg = colors.panel_bg or colors.bg or 0
  local inner_w = math.max(1, p.w - 2)
  local rows = {
    { text = pad(truncate(" Filename: " .. (p.input or ""), inner_w), inner_w), fg = fg, bg = bg },
  }
  return present_panel("save_prompt", p, rows, { title = " Save As", title_fg = fg })
end

local function rename_prompt(p)
  if not p then
    close("rename_prompt")
    return true
  end
  local colors = p.colors or {}
  local fg = colors.fg or 7
  local bg = colors.panel_bg or colors.bg or 0
  local inner_w = math.max(1, p.w - 2)
  local rows = {
    { text = pad(truncate(" New name: " .. (p.input or ""), inner_w), inner_w), fg = fg, bg = bg },
  }
  return present_panel("rename_prompt", p, rows, { title = " Rename Symbol", title_fg = fg })
end

local function quit_prompt(p)
  if not p then
    close("quit_prompt")
    return true
  end
  local colors = p.colors or {}
  local fg = colors.fg or 7
  local bg = colors.panel_bg or colors.bg or 0
  local inner_w = math.max(1, p.w - 2)
  local rows = {
    {
      text = pad(truncate(" Unsaved changes! Quit anyway? (y/n)", inner_w), inner_w),
      fg = fg,
      bg = bg,
    },
  }
  return present_panel("quit_prompt", p, rows, {})
end


local function hover_popup(p)
  if not p then close("hover_popup"); return true end

  local ui = require("jot.lib.ui")
  local colors = p.colors
  local rows = {}
  local in_fence, extension = false, ""
  local start, height = p.scroll or 0, math.max(0, p.h - 2)
  local index = 0
  for _, line in ipairs(p.lines or {}) do
    local fence = line:match("^%s*```(.*)$")
    if fence then
      in_fence = not in_fence
      extension = in_fence and ui.fence_extension(fence:match("^%s*([^%s]*)")) or ""
    else
      if index >= start + height then break end
      if index >= start then
        local text = h.truncate(line, math.max(0, p.w - 2))
        rows[#rows + 1] = { text = text, spans = ui.highlight_line(text, extension, colors) }
      end
      index = index + 1
    end
  end

  local options = {}
  if p.title and p.title ~= "" then options.title = " " .. p.title .. " " end
  if p.content_lines > height then
    options.footer = string.format("%d-%d/%d", start + 1, start + height, p.content_lines)
  end
  return h.present_panel("hover_popup", p, rows, options)
end

return {
  hover_popup = hover_popup,
  popup = popup,
  save_prompt = save_prompt,
  quit_prompt = quit_prompt,
  rename_prompt = rename_prompt,
}
