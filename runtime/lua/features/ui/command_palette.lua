-- Command Palette - minimal centered floating modal.
-- Clean input row, compact category tabs, one single divider, and a scannable
-- command list with zero extra boxes or badge clutter.
local h = require("jot_ui.helpers")
local close = h.close
local cell_len = h.cell_len
local trunc_cells = h.trunc_cells
local pad_cells = h.pad_cells
local present_panel = h.present_panel

local POINTER = " ▸ "
local GUTTER = "   "

local function command_palette(p)
  close("command_palette_help")
  if not p then
    close("command_palette")
    return true
  end

  local colors = p.colors or {}
  local fg = colors.fg or 7
  local bg = colors.bg or colors.panel_bg or colors.default_bg or 0
  local border = colors.border or 8
  local comment = colors.comment or 8
  local selection_fg = colors.selection_fg or 0
  local selection_bg = colors.selection_bg or 6
  local accent = colors.accent or 6

  local width = math.max(20, p.w or 60)
  local inner_w = math.max(1, width - 2)
  local results = p.results or {}
  local selected = math.max(0, p.selected or 0)
  local first = math.max(0, p.grid_first_row or 0)
  local list_rows = math.max(1, p.grid_rows or 1)
  local show_tabs = (p.tab_y ~= nil and p.tab_y >= 0)
  local arg_mode = p.arg_mode == true
  local arg_cmd = p.arg_cmd or ""
  local active_tab = math.max(0, p.active_tab or 0)
  local tab_names = p.tab_names or { "All", "File", "Edit", "Git", "LSP", "View", "Plugin" }
  local tab_counts = p.tab_counts or {}

  local rows = {}

  -- 1. Input row: " : <query>" + compact "N/M" counter on the right.
  local raw_query = p.query or ""
  local display_query = raw_query
  if display_query:sub(1, 1) == ":" then
    display_query = display_query:sub(2)
  end

  local count_text = (#results == 0)
      and " 0 "
      or (" " .. tostring(selected + 1) .. "/" .. tostring(#results) .. " ")
  local right_w = cell_len(count_text)
  local prefix = " :"
  local avail_q = math.max(1, inner_w - 2 - right_w)

  local q_text = display_query == ""
      and trunc_cells(" Type a command...", avail_q)
      or trunc_cells(display_query, avail_q)
  local q_fg = display_query == "" and comment or fg

  local left_part = prefix .. q_text
  local gap = math.max(0, inner_w - cell_len(left_part) - right_w)
  local input_line = left_part .. string.rep(" ", gap) .. count_text

  rows[#rows + 1] = {
    text = pad_cells(input_line, inner_w),
    fg = fg,
    bg = bg,
    spans = {
      { start = 1, len = 1, fg = accent, bg = bg, bold = true },
      { start = #prefix, len = #q_text, fg = q_fg, bg = bg },
      { start = #left_part + gap, len = #count_text, fg = p.tab_cycling and accent or comment, bg = bg },
    },
  }

  -- 2. Compact category tabs directly under input (or arg context).
  if show_tabs then
    if arg_mode then
      local label = " :" .. arg_cmd .. " arguments"
      rows[#rows + 1] = {
        text = pad_cells(trunc_cells(label, inner_w), inner_w),
        fg = accent,
        bg = bg,
      }
    else
      local line = " "
      local spans = {}
      local used = 1
      for i = 1, #tab_names do
        local pill = " " .. tab_names[i] .. " "
        local pw = cell_len(pill)
        if used + pw > inner_w then
          break
        end
        local is_active = ((i - 1) == active_tab)
        local cnt = tab_counts[i] or 0
        spans[#spans + 1] = {
          start = #line,
          len = #pill,
          fg = is_active and selection_fg or (cnt > 0 and fg or comment),
          bg = is_active and selection_bg or bg,
          bold = is_active,
        }
        line = line .. pill
        used = used + pw
        if i < #tab_names and used + 1 <= inner_w then
          line = line .. " "
          used = used + 1
        end
      end
      rows[#rows + 1] = {
        text = pad_cells(line, inner_w),
        fg = fg,
        bg = bg,
        spans = spans,
      }
    end
  end

  -- 3. One subtle divider line separating header from results.
  rows[#rows + 1] = {
    text = string.rep("─", inner_w),
    fg = border,
    bg = bg,
  }

  -- 4. Clean single-column command list: pointer + command + description.
  if #results == 0 then
    local msg = display_query == ""
        and "   No commands in this tab"
        or ('   No matches for "' .. display_query .. '"')
    rows[#rows + 1] = {
      text = pad_cells(trunc_cells(msg, inner_w), inner_w),
      fg = comment,
      bg = bg,
    }
    for _ = 2, list_rows do
      rows[#rows + 1] = { text = string.rep(" ", inner_w), fg = fg, bg = bg }
    end
  else
    local label_col_w = math.min(20, math.max(12, math.floor(inner_w * 0.28)))
    for r = 0, list_rows - 1 do
      local idx = first + r + 1
      if idx <= #results then
        local item = results[idx]
        local is_sel = ((idx - 1) == selected)
        local row_fg = is_sel and selection_fg or fg
        local row_bg = is_sel and selection_bg or bg
        local muted_fg = is_sel and selection_fg or comment
        local match_fg = is_sel and selection_fg or accent

        local ptr = is_sel and POINTER or GUTTER
        local raw_label = item.label or ""
        local label_drawn = trunc_cells(raw_label, math.max(4, label_col_w - 1))
        local label_padded = pad_cells(label_drawn, label_col_w)

        local desc_budget = math.max(0, inner_w - 3 - label_col_w - 1)
        local desc_src = (type(item.detail) == "string" and item.detail ~= "") and item.detail
            or (item.help or "")
        local desc_drawn = desc_budget > 3 and trunc_cells(desc_src, desc_budget) or ""

        local line = ptr .. label_padded .. desc_drawn
        local spans = {
          { start = 0, len = #ptr, fg = is_sel and selection_fg or accent, bg = row_bg, bold = is_sel },
          { start = #ptr, len = #label_padded, fg = row_fg, bg = row_bg, bold = is_sel },
        }
        local label_start_byte = #ptr
        for _, m in ipairs(item.match or {}) do
          if m >= 0 and m + 1 <= #label_drawn then
            spans[#spans + 1] = {
              start = label_start_byte + m,
              len = 1,
              fg = match_fg,
              bg = row_bg,
              bold = true,
            }
          end
        end
        if #desc_drawn > 0 then
          spans[#spans + 1] = {
            start = #ptr + #label_padded,
            len = #desc_drawn,
            fg = muted_fg,
            bg = row_bg,
          }
        end

        rows[#rows + 1] = {
          text = pad_cells(line, inner_w),
          fg = row_fg,
          bg = row_bg,
          spans = spans,
        }
      else
        rows[#rows + 1] = { text = string.rep(" ", inner_w), fg = fg, bg = bg }
      end
    end
  end

  local main = {
    x = p.x,
    y = p.y,
    w = width,
    h = p.h,
    colors = {
      fg = fg,
      bg = bg,
      panel_bg = bg,
      border = border,
      comment = comment,
      accent = accent,
      selection_fg = selection_fg,
      selection_bg = selection_bg,
    },
  }
  return present_panel("command_palette", main, rows, {
    border = "single",
    title = arg_mode and (" :" .. arg_cmd .. " ") or " Commands ",
    border_fg = border,
    title_fg = accent,
  })
end

return {
  command_palette = command_palette,
}
