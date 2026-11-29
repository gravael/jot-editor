-- A jot plugin, created by :plugin new {{name}}.
--
-- It registers a command, a keymap, a save hook and a dock panel, then waits.
-- Each piece is a few lines: edit them in place and run :reloadplugins, or call
-- jot.lua.reload() for a module you split out.
local ui = require("jot.lib.ui")

local NAME = "{{name}}"

local card = nil

local function show_card()
  if card then
    card.close()
  end
  local source = debug.getinfo(1, "S").source or ""
  card = ui.open({
    title = " " .. NAME .. " ",
    lines = {
      "Plugin: " .. NAME,
      "File: " .. source:gsub("^@", ""),
      "",
      "Press q or Esc to close.",
    },
  })
end

command(NAME, show_card, "Open the " .. NAME .. " card")
register_keymap("Alt+Shift+L", show_card, "Open the " .. NAME .. " card")

-- Pattern is matched against the saved path, so this only fires on Lua files.
autocmd("BufSave", function(event)
  jot.ui.show_message("saved " .. event.path)
end, { pattern = "*.lua" })

-- The dock's plugin tab. A row with an action is a button: clicking it calls
-- this function again with event.action set.
register_panel(NAME, function(_, event)
  if type(event) == "table" and event.action == "open" then
    show_card()
  end
  return {
    { text = NAME .. " plugin", detail = "loaded" },
    { text = "Open the card", action = "open" },
  }
end)
