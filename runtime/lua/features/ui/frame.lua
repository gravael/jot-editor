local function place_cursor(p)
  local draw = p.draw
  if p.home then draw.hide_cursor()
  elseif p.minibuffer then draw.minibuffer_cursor()
  elseif p.settings and not p.redraw then draw.settings_cursor()
  elseif (p.redraw and p.popup and p.popup_modal) or p.menu_dropdown or p.context_menu
      or p.quick_pick or p.tree_sitter_status or p.lsp_status or p.which_key then draw.hide_cursor()
  elseif p.settings then draw.settings_cursor()
  elseif p.palette then draw.palette_cursor()
  elseif p.search then draw.search_cursor()
  elseif p.save then draw.save_cursor()
  elseif p.rename then draw.rename_cursor()
  elseif p.quit then draw.hide_cursor()
  elseif p.floating_terminal then draw.floating_terminal_cursor()
  elseif p.terminal_focused then draw.terminal_cursor()
  elseif p.right_panel and not p.redraw then draw.hide_cursor()
  elseif p.sidebar and p.sidebar_focused then
    if p.sidebar_renaming then draw.sidebar_rename_cursor() else draw.hide_cursor() end
  elseif not p.telescope and p.has_pane then draw.buffer_cursor()
  else return false end
  return true
end

local function compose(p)
  local draw = p.draw
  if not p.redraw then return place_cursor(p) end

  if p.home then
    draw.home()
    if p.top_bar then
      draw.menu_bar()
      draw.menu_dropdown()
    end
    draw.status_line()
    if p.save or p.rename or p.quit then
      draw.dim()
      draw.prompt()
    end
    draw.floats()
    return true
  end

  if p.top_bar then draw.menu_bar() end
  draw.tabline()
  draw.layout_panes()
  if p.sidebar and not p.terminal_zoom then draw.sidebar() end
  draw.panes()
  if not p.terminal_zoom then draw.sidebar_handle() end
  draw.completion()
  draw.signature()
  draw.terminal()
  if not p.terminal_zoom then
    draw.debugger()
    draw.git_panel()
    draw.git_diff()
    draw.outline()
    draw.plugin_panel()
    draw.tree_sitter_playground()
  end

  if not p.telescope then draw.graphics() end
  draw.status_line()

  if p.telescope then
    draw.dim()
    draw.floats_below_modal()
    draw.telescope()
    draw.floats_at_or_above_modal()
    if not p.telescope_query_focused then draw.hide_cursor() end
    return true
  end

  draw.command_palette()
  if p.quick_pick then draw.dim(); draw.quick_pick() end
  if p.settings then draw.dim(); draw.settings() end
  draw.search()
  if p.tree_sitter_status then draw.dim(); draw.tree_sitter_status() end
  if p.lsp_status then draw.dim(); draw.lsp_status() end
  draw.context_menu()
  draw.winbar_menu()
  if p.top_bar then draw.menu_dropdown() end
  if p.popup then
    if p.popup_modal then draw.dim() end
    draw.popup()
  end
  if p.save or p.rename or p.quit then
    draw.dim()
    draw.prompt()
  end
  draw.floats()
  draw.floating_terminal()
  draw.minibuffer()
  if p.which_key then draw.which_key() end
  place_cursor(p)
  return true
end

local function split_panes(p)
  local rectangles = {}
  local function place(index, x, y, width, height)
    local node = p.nodes[index]
    if not node then return end
    if node.pane then
      rectangles[node.pane] = { x, y, math.max(1, width), math.max(1, height) }
      return
    end

    if node.vertical then
      local first = math.max(1, math.min(width - 1, p.scaled_extent(width, node.ratio)))
      place(node.first, x, y, first, height)
      place(node.second, x + first, y, math.max(1, width - first), height)
    else
      local first = math.max(1, math.min(height - 1, p.scaled_extent(height, node.ratio)))
      place(node.first, x, y, width, first)
      place(node.second, x, y + first, width, math.max(1, height - first))
    end
  end
  for i = 1, p.count do rectangles[i] = false end
  if p.zoomed then
    for i = 1, p.count do
      rectangles[i] = { p.x + p.width, p.y, 1, 1 }
    end
    rectangles[p.current] = { p.x, p.y, p.width, p.height }
  else
    place(p.root, p.x, p.y, p.width, p.height)
  end
  return rectangles
end

local function modal_key(p)
  if p.popup then return p.send("popup") end
  if p.settings then return p.send("settings") end
  if p.home and p.send("home") then return true end
  if p.menu then return p.send("menu") end
  if p.context then return p.send("context") end
  if p.winbar and p.send("winbar") then return true end
  if p.tree_sitter and p.send("tree_sitter") then return true end
  if p.lsp then return p.send("lsp") end
  if p.palette then return p.send("palette") end
  if p.search then return p.send("search") end
  if p.telescope then return p.send("telescope") end
  if p.picker then return p.send("picker") end
  return false
end

return { compose = compose, split_panes = split_panes, modal_key = modal_key }
