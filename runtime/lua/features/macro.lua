-- Vim-style modal macros (features/macro.lua): q<reg> starts recording, q stops,
-- @<reg> plays a register, and @@ replays the last register. Backed by the
-- native key-stream macro engine (:macrorecord / :macroplay / :macrolist).

local state = {
  recording = nil,
  last = "q",
}

local function capture_register(prompt, allow_repeat, cb)
  jot.notify(prompt)
  local handle
  handle = jot.input.push_mode({
    name = "macro_register",
    on_key = function(ev)
      local key = ev.key or 0
      if key == 27 or (ev.ctrl and (ev.char == "c" or ev.char == "C" or key == 3)) then
        jot.input.pop_mode(handle)
        jot.notify("")
        return true
      end
      local ch = ev.char
      if type(ch) == "string" and #ch == 1 and not ev.ctrl and not ev.alt then
        local low = ch:lower()
        if low >= "a" and low <= "z" then
          jot.input.pop_mode(handle)
          cb(low)
          return true
        end
        if allow_repeat and ch == "@" then
          jot.input.pop_mode(handle)
          cb("@")
          return true
        end
      end
      jot.input.pop_mode(handle)
      jot.notify("Macro: choose register a-z")
      return true
    end,
  })
end

local function toggle_record()
  if state.recording then
    local reg = state.recording
    state.recording = nil
    jot.execute(":macrorecord")
    jot.notify("Stopped recording @" .. reg)
    pcall(jot.screen.redraw)
    return
  end
  capture_register("Record macro (a-z): ", false, function(reg)
    state.recording = reg
    state.last = reg
    jot.execute(":macrorecord " .. reg)
    jot.notify("Recording @" .. reg .. " (press q in Normal to stop)")
    pcall(jot.screen.redraw)
  end)
end

local function play_register(reg)
  if state.recording then
    state.recording = nil
    jot.execute(":macrorecord")
  end
  local target = reg
  if not target or target == "" or target == "@" then
    target = state.last or "q"
  end
  state.last = target
  jot.execute(":macroplay " .. target)
end

local function prompt_play()
  capture_register("Play macro (a-z or @): ", true, function(reg)
    play_register(reg)
  end)
end

pcall(function()
  jot.status.register("macro_rec", {
    side = "left",
    priority = 15,
    text = function()
      if not state.recording then
        return ""
      end
      return " REC @" .. state.recording .. " "
    end,
  })
end)

jot.keymap.set("n", "Q", toggle_record, "Macro: record/stop")
jot.keymap.set("n", "@", prompt_play, "Macro: play register")
jot.keymap.set("n", "Shift+@", prompt_play, "Macro: play register")
jot.keymap.set("n", "Space m", "", "Macro")
jot.keymap.set("n", "Space m r", toggle_record, "Macro: record/stop")
jot.keymap.set("n", "Space m p", prompt_play, "Macro: play register")
jot.keymap.set("n", "Space m l", ":macrolist", "Macro: list registers")

jot.command("MacroToggle", toggle_record, "Start or stop modal macro recording")

jot.macro = {
  toggle = toggle_record,
  play = play_register,
  recording = function() return state.recording end,
  last = function() return state.last end,
}

return jot.macro
