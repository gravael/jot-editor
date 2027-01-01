-- Built-in modal editor keybinds (features/keymaps.lua).
--
-- Modal editing defaults:
-- - Ctrl+C (and Esc) returns to Normal mode from Insert or Visual mode.
-- - Space (<leader>) opens Normal/Visual command groups.
-- - Ctrl+W opens the pane management group.

-- Insert mode line helpers and multi-cursor carets.
jot.keymap.set("i", "Ctrl+Enter", ":newlinebelow", "Insert line below")
jot.keymap.set("i", "Ctrl+Shift+Enter", ":newlineabove", "Insert line above")
jot.keymap.set({ "n", "i", "v" }, "Ctrl+Alt+Up", ":addcaretabove", "Add a cursor on the line above")
jot.keymap.set({ "n", "i", "v" }, "Ctrl+Alt+Down", ":addcaretbelow", "Add a cursor on the line below")

-- Debugger (DAP) control keys.
jot.keymap.set("F5", ":debugcontinue", "Debug: continue")
jot.keymap.set("Shift+F5", ":debugstop", "Debug: stop")
jot.keymap.set("F9", function()
  local path = jot.buffer.current_file()
  local line = select(1, jot.buffer.cursor())
  if path and path ~= "" and line then
    jot.debugger.toggle_breakpoint(path, line)
  end
end, "Debug: toggle breakpoint")
jot.keymap.set("F10", ":debugnext", "Debug: step over")
jot.keymap.set("F11", ":debugstep", "Debug: step into")
jot.keymap.set("Shift+F11", ":debugout", "Debug: step out")
jot.keymap.set("F6", function() jot.debugger.cycle_thread(1) end, "Debug: next thread")
jot.keymap.set("Shift+F6", function() jot.debugger.cycle_thread(-1) end, "Debug: previous thread")
jot.keymap.set("F7", function() jot.debugger.cycle_frame(-1) end, "Debug: previous frame")
jot.keymap.set("F8", function() jot.debugger.cycle_frame(1) end, "Debug: next frame")
jot.keymap.set("Ctrl+PageUp", function() jot.debugger.scroll_output(6) end, "Debug: scroll output up")
jot.keymap.set("Ctrl+PageDown", function() jot.debugger.scroll_output(-6) end, "Debug: scroll output down")

-- Leader (<Space>) family in Normal and Visual modes.
jot.keymap.set({ "n", "v" }, "Space", "", "Leader")

-- Find / search.
jot.keymap.set("n", "Space f", "", "Find")
jot.keymap.set("n", "Space f f", ":find", "Find files")
jot.keymap.set("n", "Space f g", ":grep", "Search in project")
jot.keymap.set("n", "Space f r", ":recent", "Recent files")
jot.keymap.set("n", "Space f p", ":findfile", "Find file by path")
jot.keymap.set("n", "Space f i", ":isearch", "Incremental search")
jot.keymap.set("n", "Space f s", ":symbols", "Document symbols")
jot.keymap.set("n", "Space f w", ":wsymbols", "Workspace symbols")
jot.keymap.set("n", "Space f t", ":Todo", "TODO comments")

-- Code / LSP.
jot.keymap.set("n", "Space c", "", "Code")
jot.keymap.set("n", "Space c d", ":gd", "Go to definition")
jot.keymap.set("n", "Space c c", ":lspdecl", "Go to declaration")
jot.keymap.set("n", "Space c t", ":lsptypedef", "Go to type definition")
jot.keymap.set("n", "Space c i", ":lspimpl", "Go to implementation")
jot.keymap.set("n", "Space c h", ":switchheader", "Switch header/source")
jot.keymap.set("n", "Space c r", ":lsprefs", "Find references")
jot.keymap.set("n", "Space c n", ":lsprename", "Rename symbol")
jot.keymap.set("n", "Space c a", ":lspactions", "Code actions")
jot.keymap.set("n", "Space c k", ":hover", "Show documentation")
jot.keymap.set("n", "Space c f", ":format", "Format document")
jot.keymap.set("n", "Space c o", ":outline", "Outline panel")
jot.keymap.set("n", "Space c s", ":symbols", "Document symbols")
jot.keymap.set("n", "Space c w", ":wsymbols", "Workspace symbols")
jot.keymap.set("n", "Space c p", ":matchbracket", "Jump to matching bracket")

-- Buffers.
local function step_buffer(delta)
  local list = jot.buffer.list()
  if not list or #list <= 1 then
    return
  end
  -- Skip the untouched startup placeholder buffer ([No Name]) when named or
  -- modified buffers exist so one keypress lands on the next real tab.
  local real = {}
  for _, entry in ipairs(list) do
    if entry.active or (entry.path and entry.path ~= "") or entry.modified then
      real[#real + 1] = entry
    end
  end
  local pool = #real > 1 and real or list
  local active = 1
  for i, entry in ipairs(pool) do
    if entry.active then
      active = i
      break
    end
  end
  local next_idx = ((active - 1 + delta) % #pool) + 1
  jot.buffer.switch(pool[next_idx].index)
end

jot.keymap.set("n", "Space b", "", "Buffer")
jot.keymap.set("n", "Space b d", ":bd", "Close buffer")
jot.keymap.set("n", "Space b n", ":new", "New buffer")
jot.keymap.set("n", "Space b r", ":reopen", "Reopen closed buffer")
jot.keymap.set("n", "Space b m", ":bookmark", "Toggle bookmark")
jot.keymap.set("n", "Space b l", function() step_buffer(1) end, "Next buffer")
jot.keymap.set("n", "Space b h", function() step_buffer(-1) end, "Previous buffer")

-- Git.
jot.keymap.set("n", "Space g", "", "Git")
jot.keymap.set("n", "Space g g", ":gitpanel", "Git panel")
jot.keymap.set("n", "Space g d", ":gitdiff", "Git diff")
jot.keymap.set("n", "Space g s", ":gitstatus", "Git status")
jot.keymap.set("n", "Space g l", ":gitlog", "Git log")
jot.keymap.set("n", "Space g b", ":gitblame", "Git blame")

-- Diagnostics and build.
jot.keymap.set("n", "Space x", "", "Diagnostics / Build")
jot.keymap.set("n", "Space x x", ":diagnostics", "Document diagnostics")
jot.keymap.set("n", "Space x w", ":wproblems", "Workspace diagnostics")
jot.keymap.set("n", "Space x c", ":compile", "Compile command")
jot.keymap.set("n", "Space x k", ":ckill", "Stop running build")
jot.keymap.set("n", "Space x n", ":cnext", "Next compile error")
jot.keymap.set("n", "Space x p", ":cprev", "Previous compile error")

-- UI toggles.
jot.keymap.set("n", "Space u", "", "UI")
jot.keymap.set("n", "Space u e", function() jot.ui.toggle_sidebar() end, "Toggle explorer")
jot.keymap.set("n", "Space u t", ":theme", "Theme chooser")
jot.keymap.set("n", "Space u m", ":minimap", "Toggle minimap")
jot.keymap.set("n", "Space u z", ":zen", "Toggle zen mode")
jot.keymap.set("n", "Space u s", ":settings", "Settings")

-- Terminal.
jot.keymap.set("n", "Space t", "", "Terminal")
jot.keymap.set("n", "Space t t", ":terminal", "Toggle panel")
jot.keymap.set("n", "Space t f", ":termfloat", "Floating terminal")
jot.keymap.set("n", "Space t n", ":terminalnew", "New terminal")
jot.keymap.set("n", "Space t x", ":termclose", "Kill terminal")
jot.keymap.set("n", "Space t z", ":termzoom", "Toggle zoom")
jot.keymap.set("n", "Space t c", ":termclear", "Clear terminal")
jot.keymap.set("n", "Space t ]", ":termnext", "Next terminal")
jot.keymap.set("n", "Space t [", ":termprev", "Previous terminal")

-- Selection, surround, and multi-cursor.
jot.keymap.set({ "n", "v" }, "Space s", "", "Selection / Surround")
jot.keymap.set({ "n", "v" }, "Space s e", ":expand", "Expand to enclosing syntax node")
jot.keymap.set({ "n", "v" }, "Space s c", ":shrink", "Shrink one level in")
jot.keymap.set({ "n", "v" }, "Space s k", ":keepprimary", "Keep only primary selection")
jot.keymap.set({ "n", "v" }, "Space s r", ":rotatecaret", "Rotate primary selection")
jot.keymap.set({ "n", "v" }, "Space s a", ":addcaretabove", "Add cursor above")
jot.keymap.set({ "n", "v" }, "Space s b", ":addcaretbelow", "Add cursor below")
jot.keymap.set({ "n", "v" }, "Space s l", ":splitlines", "One cursor per line")
jot.keymap.set({ "n", "v" }, "Space s m", ":selectoccurrences", "Select all occurrences")
jot.keymap.set({ "n", "v" }, "Space s d", ":droplastcaret", "Drop last cursor")
jot.keymap.set({ "n", "v" }, "Space s u", ":unsurround", "Remove surrounding pair")
jot.keymap.set({ "n", "v" }, "Space s w", "", "Wrap in")
jot.keymap.set({ "n", "v" }, "Space s w (", ":surround (", "Wrap in parentheses")
jot.keymap.set({ "n", "v" }, "Space s w [", ":surround [", "Wrap in brackets")
jot.keymap.set({ "n", "v" }, "Space s w {", ":surround {", "Wrap in braces")
jot.keymap.set({ "n", "v" }, 'Space s w "', ':surround \\"', "Wrap in double quotes")
jot.keymap.set({ "n", "v" }, "Space s w '", ":surround \\'", "Wrap in single quotes")

-- Panes: both Ctrl+W and Space w.
local pane_prefixes = { "Ctrl+W", "Space w" }
for _, prefix in ipairs(pane_prefixes) do
  local modes = prefix == "Ctrl+W" and { "n", "v" } or "n"
  jot.keymap.set(modes, prefix, "", "Pane")
  jot.keymap.set(modes, prefix .. " s", ":splitdown", "Split down")
  jot.keymap.set(modes, prefix .. " v", ":splitright", "Split right")
  jot.keymap.set(modes, prefix .. " Shift+S", ":splitup", "Split up")
  jot.keymap.set(modes, prefix .. " Shift+V", ":splitleft", "Split left")
  jot.keymap.set(modes, prefix .. " h", ":wincmd h", "Focus pane left")
  jot.keymap.set(modes, prefix .. " j", ":wincmd j", "Focus pane below")
  jot.keymap.set(modes, prefix .. " k", ":wincmd k", "Focus pane above")
  jot.keymap.set(modes, prefix .. " l", ":wincmd l", "Focus pane right")
  jot.keymap.set(modes, prefix .. " w", ":nextpane", "Next pane")
  jot.keymap.set(modes, prefix .. " p", ":prevpane", "Previous pane")
  jot.keymap.set(modes, prefix .. " c", ":wincmd q", "Close pane")
  jot.keymap.set(modes, prefix .. " e", ":equalizepanes", "Equalize panes")
  jot.keymap.set(modes, prefix .. " o", ":panezoom", "Zoom pane")
  jot.keymap.set(modes, prefix .. " r", ":wincmd r", "Rotate layout")
  jot.keymap.set(modes, prefix .. " x", ":swappanes", "Swap panes")
end

-- Direct split chords.
jot.keymap.set("Alt+Shift+Left", ":splitleft", "Split left")
jot.keymap.set("Alt+Shift+Down", ":splitdown", "Split down")
jot.keymap.set("Alt+Shift+Up", ":splitup", "Split up")
jot.keymap.set("Alt+Shift+Right", ":splitright", "Split right")
