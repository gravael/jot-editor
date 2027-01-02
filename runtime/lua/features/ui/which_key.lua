-- Which-key popup (features/ui/which_key.lua): bottom-anchored rounded
-- multi-column chord helper with centered breadcrumb, icons, and footer hints.
local ui = require("jot.lib.ui")

local function format_crumb(token)
  if token == "Space" or token == " " then
    return "␣"
  end
  return token
end

local function format_key(token)
  if token == "Space" or token == " " then
    return "␣"
  end
  local shift_single = token:match("^Shift%+(.)$")
  if shift_single then
    return shift_single:upper()
  end
  return token
end

-- Map group/action semantics to Nerd Font icon + theme color slot.
local function icon_for(item, colors)
  local label = (item.detail or ""):lower()
  local key = (item.key or ""):lower()

  local c_blue = colors["function"] or colors.diag_info or 6
  local c_green = colors.string or 2
  local c_orange = colors.diag_warning or colors.number or 3
  local c_red = colors.diag_error or colors.error or 1
  local c_cyan = colors.type or colors.diag_info or 6
  local c_accent = colors.accent or colors.keyword or 5

  if label:find("git") or label:find("hunk") or label:find("blame") or (item.group and key == "g") then
    return "󰊢", c_red
  end
  if label:find("find") or label:find("search") or label:find("grep") or (item.group and key == "f") then
    return "󰍉", c_green
  end
  if label:find("term") or (item.group and key == "t") then
    return "", c_accent
  end
  if label:find("debug") or label:find("break") or (item.group and key == "d") then
    return "", c_red
  end
  if label:find("session") or label:find("save") or (item.group and key == "q") then
    return "󰆓", c_blue
  end
  if label:find("pane") or label:find("split") or label:find("window") or label:find("zoom")
      or (item.group and key == "w") then
    return "", c_cyan
  end
  if label:find("diagnostic") or label:find("build") or label:find("compile") or label:find("trouble")
      or label:find("problem") or (item.group and key == "x") then
    return "󰁨", c_red
  end
  if label:find("ui") or label:find("toggle") or label:find("theme") or label:find("zen")
      or label:find("setting") or label:find("minimap") or (item.group and key == "u") then
    return "󰔡", c_orange
  end
  if label:find("explorer") or label:find("file") or label:find("buffer") or (item.group and key == "b") then
    return "󰈔", c_cyan
  end
  if label:find("code") or label:find("lsp") or label:find("definition") or label:find("symbol")
      or label:find("format") or label:find("rename") or label:find("hover") or (item.group and key == "c") then
    return "󰅩", c_blue
  end
  if label:find("harpoon") or label:find("mark") or label:find("bookmark") or (item.group and key == "h") then
    return "󰛢", c_orange
  end
  if label:find("surround") or label:find("select") or label:find("caret") or label:find("cursor")
      or (item.group and key == "s") then
    return "󰒆", c_accent
  end
  if label:find("scratch") or label:find("run") or (item.group and key == "r") then
    return "󰠮", c_green
  end
  if label:find("yank") or label:find("clip") then
    return "󰅍", c_cyan
  end
  if label:find("close") or label:find("delete") or label:find("drop") or label:find("kill") then
    return "󰖭", c_red
  end
  if item.group then
    return "󰉋", c_blue
  end
  return "󰘳", colors.comment or 8
end

local function which_key(p)
  if not p or not p.items or #p.items == 0 then
    return true
  end

  local screen = jot.screen
  local colors = p.colors or {}
  local sw = math.max(20, p.screen_w or 80)
  local sh = math.max(8, p.screen_h or 24)
  local status_h = p.status_h or 1

  local ground_bg = colors.default_bg or colors.panel_bg or colors.bg or 0
  local bg = colors.bg or ground_bg
  local fg = colors.default_fg or colors.fg or 7
  local comment = colors.comment or 8
  local border_fg = colors["function"] or colors.active_border or colors.border or 6
  local group_fg = colors["function"] or colors.accent or 6
  local key_fg = colors.default_fg or colors.fg or 7
  local action_fg = colors.fg or fg
  local sel_fg = colors.selection_fg or fg
  local sel_bg = colors.selection_bg or bg

  -- Actions first, then +Groups, each sorted alphabetically by key.
  local ordered = {}
  for i, item in ipairs(p.items) do
    ordered[i] = {
      key = item.key or "",
      detail = item.detail or "",
      group = item.group == true,
      orig_idx = i - 1,
    }
  end
  table.sort(ordered, function(a, b)
    if a.group ~= b.group then
      return not a.group
    end
    return a.key:lower() < b.key:lower()
  end)

  local margin_x = sw >= 60 and 2 or 1
  local box_w = math.max(24, sw - margin_x * 2)
  local inner_w = box_w - 2
  local pad_x = inner_w >= 48 and 2 or 1
  local content_w = math.max(12, inner_w - pad_x * 2)

  local min_col_w = 24
  local max_cols = math.min(5, math.max(1, math.floor(content_w / min_col_w)))
  local cols = math.min(#ordered, max_cols)
  local rows = math.ceil(#ordered / cols)

  -- Cap visible rows so the panel never overlaps the top chrome on short screens.
  local max_rows = math.max(1, sh - status_h - 6)
  local visible_rows = math.min(rows, max_rows)

  -- Top border + 1 top pad + visible_rows + 1 gap + 1 footer hint + bottom border.
  local box_h = visible_rows + 5
  local box_x = margin_x
  local box_y = math.max(1, sh - status_h - box_h - (sh >= 16 and 1 or 0))

  local plain = { fg = fg, bg = bg }
  local border_style = { fg = border_fg, bg = ground_bg }
  local corner_style = { fg = border_fg, bg = ground_bg }

  -- Fill interior with float surface and draw flush 1/8-block hairlines on ground.
  screen.fill(box_x + 1, box_y + 1, inner_w, box_h - 2, plain)
  screen.write(box_x, box_y, " ", corner_style)
  screen.write(box_x + 1, box_y, string.rep("▁", inner_w), border_style)
  screen.write(box_x + box_w - 1, box_y, " ", corner_style)
  screen.write(box_x, box_y + box_h - 1, " ", corner_style)
  screen.write(box_x + 1, box_y + box_h - 1, string.rep("▔", inner_w), border_style)
  screen.write(box_x + box_w - 1, box_y + box_h - 1, " ", corner_style)
  for r = 1, box_h - 2 do
    screen.write(box_x, box_y + r, "▕", border_style)
    screen.write(box_x + box_w - 1, box_y + r, "▏", border_style)
  end

  -- Centered top border breadcrumb (e.g. ` ␣ ` or ` ␣ › g (+Git) `).
  local crumbs = {}
  for _, seg in ipairs(p.path or {}) do
    crumbs[#crumbs + 1] = format_crumb(seg)
  end
  local title_text = table.concat(crumbs, " › ")
  if p.title and p.title ~= "" and #(p.path or {}) > 1 then
    title_text = title_text .. "  +" .. p.title
  end
  if (p.count or 0) > 0 then
    title_text = title_text .. " [" .. tostring(p.count) .. "]"
  end
  local crumb_badge = " " .. title_text .. " "
  local crumb_w = ui.width(crumb_badge)
  if crumb_w < inner_w - 2 then
    local cx = box_x + 1 + math.floor((inner_w - crumb_w) / 2)
    screen.write(cx, box_y, crumb_badge, { fg = fg, bg = ground_bg, bold = true })
  end

  -- Measure per-column key width for crisp arrow alignment.
  local col_w = math.floor(content_w / cols)
  local col_key_w = {}
  for c = 1, cols do
    local kw = 1
    for r = 1, visible_rows do
      local idx = (c - 1) * rows + r
      local it = ordered[idx]
      if it then
        local w = ui.width(format_key(it.key))
        if w > kw then kw = w end
      end
    end
    col_key_w[c] = math.min(kw, 8)
  end

  -- Draw items column-major (matching which-key.nvim layout).
  local start_y = box_y + 2
  local start_x = box_x + 1 + pad_x
  local selected = p.selected or -1

  for c = 1, cols do
    local cx = start_x + (c - 1) * col_w
    local kw = col_key_w[c]
    local cell_w = math.max(8, col_w - 1)
    for r = 1, visible_rows do
      local idx = (c - 1) * rows + r
      local item = ordered[idx]
      if item then
        local y = start_y + (r - 1)
        local is_sel = (item.orig_idx == selected and selected > 0)
        local row_bg = is_sel and sel_bg or bg
        if is_sel then
          screen.fill(cx, y, cell_w, 1, { fg = sel_fg, bg = row_bg })
        end

        local kstr = format_key(item.key)
        local kpad = math.max(0, kw - ui.width(kstr))
        local x = cx

        screen.write(x, y, string.rep(" ", kpad) .. kstr, {
          fg = is_sel and sel_fg or key_fg,
          bg = row_bg,
          bold = is_sel,
        })
        x = x + kw

        screen.write(x, y, " → ", { fg = is_sel and sel_fg or comment, bg = row_bg })
        x = x + 3

        local glyph, gcol = icon_for(item, colors)
        screen.write(x, y, glyph .. " ", { fg = is_sel and sel_fg or gcol, bg = row_bg })
        x = x + ui.width(glyph) + 1

        local label = item.detail
        if label == "" then
          label = item.group and item.key or ""
        end
        if item.group and label:sub(1, 1) ~= "+" then
          label = "+" .. label
        end
        local avail = math.max(1, (cx + cell_w) - x)
        label = ui.truncate(label, avail)
        screen.write(x, y, label, {
          fg = is_sel and sel_fg or (item.group and group_fg or action_fg),
          bg = row_bg,
          bold = is_sel,
        })
      end
    end
  end

  -- Bottom centered key hint bar inside the box.
  local footer_y = box_y + box_h - 2
  local esc_badge = "ESC"
  local esc_lbl = " close"
  local bs_badge = "⌫"
  local bs_lbl = " back"
  local gap_str = "   "
  local total_w = ui.width(esc_badge) + ui.width(esc_lbl)
    + ui.width(gap_str) + ui.width(bs_badge) + ui.width(bs_lbl)
  if total_w < inner_w - 2 then
    local fx = box_x + 1 + math.floor((inner_w - total_w) / 2)
    local badge_style = { fg = bg, bg = comment, bold = true }
    local hint_style = { fg = comment, bg = bg }
    screen.write(fx, footer_y, esc_badge, badge_style)
    fx = fx + ui.width(esc_badge)
    screen.write(fx, footer_y, esc_lbl, hint_style)
    fx = fx + ui.width(esc_lbl)
    screen.write(fx, footer_y, gap_str, hint_style)
    fx = fx + ui.width(gap_str)
    screen.write(fx, footer_y, bs_badge, badge_style)
    fx = fx + ui.width(bs_badge)
    screen.write(fx, footer_y, bs_lbl, hint_style)
  end

  return true
end

return {
  which_key = which_key,
}
