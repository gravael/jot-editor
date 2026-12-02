local function place_cursor(p)
  local draw = p.draw
  if p.home then draw.hide_cursor()
  elseif p.minibuffer then draw.minibuffer_cursor()
  elseif p.settings and not p.redraw then draw.settings_cursor()
  elseif (p.redraw and p.popup and p.popup_modal) or p.menu_dropdown or p.context_menu
      or p.quick_pick or p.tree_sitter_status or p.lsp_status then draw.hide_cursor()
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

return function(p)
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
  place_cursor(p)
  return true
end
