-- Floating scratchpad & code runner (features/scratch.lua).
-- Space r s / :Scratch opens an editable floating scratchpad.
-- Space r r / :RunCode runs the current file or visual selection and displays
-- stdout/stderr + exit status in a scrollable output float.

local function shell_quote(s)
  return "'" .. tostring(s):gsub("'", "'\\''") .. "'"
end

local function dirname(path)
  local d = path:match("^(.*)[/\\][^/\\]*$")
  return d or "."
end

local function ext_of(path)
  return (tostring(path or ""):match("%.([%w]+)$") or ""):lower()
end

local function palette()
  local p = {}
  pcall(function() p = jot.theme.palette() or {} end)
  local function fg(slot, fallback)
    return type(p[slot]) == "table" and type(p[slot].fg) == "number" and p[slot].fg or fallback
  end
  local function bg(slot, fallback)
    return type(p[slot]) == "table" and type(p[slot].bg) == "number" and p[slot].bg or fallback
  end
  return {
    fg = fg("default", -1),
    bg = bg("panel", bg("default", -1)),
    border = fg("panel_border", 8),
    accent = fg("keyword", 6),
    comment = fg("comment", 8),
  }
end

local function centered_rect(max_w, max_h)
  local sw, sh = jot.screen.size()
  local w = math.max(36, math.min(max_w, math.floor((sw or 100) * 0.72)))
  local h = math.max(10, math.min(max_h, math.floor((sh or 30) * 0.65)))
  local col = math.max(0, math.floor(((sw or 100) - w) / 2))
  local row = math.max(0, math.floor(((sh or 30) - h) / 2))
  return col, row, w, h
end

------------------------------------------------------------------- output float

local out_win = { buf = 0, win = 0, lines = {}, scroll = 0, raw = "" }

local function out_open()
  return out_win.win ~= 0 and jot.ui.float.is_valid(out_win.win)
end

local function close_output()
  if out_open() then
    pcall(jot.ui.float.close, out_win.win, true)
  end
  if out_win.buf ~= 0 then
    pcall(jot.ui.buffer.delete, out_win.buf)
  end
  out_win.win = 0
  out_win.buf = 0
end

local function render_output(title, footer)
  local col, row, w, h = centered_rect(96, 26)
  local inner_h = math.max(1, h - 2)
  local max_scroll = math.max(0, #out_win.lines - inner_h)
  out_win.scroll = math.max(0, math.min(out_win.scroll, max_scroll))
  local view = {}
  for i = 1, inner_h do
    view[i] = out_win.lines[out_win.scroll + i] or ""
  end
  local c = palette()
  if not out_open() then
    out_win.buf = jot.ui.buffer.create(false, true)
    out_win.win = jot.ui.float.open(out_win.buf, {
      relative = "editor", col = col, row = row, width = w, height = h,
      border = "single", focusable = true, zindex = 70,
      title = title,
      footer = footer or "j/k scroll  y copy  q/Esc close",
      fg = c.fg, bg = c.bg, border_fg = c.border,
      title_fg = c.accent, footer_fg = c.comment,
      on_key = function(ev)
        local key = ev.key or 0
        local ch = (key >= 32 and key < 127) and string.char(key) or ""
        if key == 27 or ch == "q" or (ev.ctrl and (ch == "c" or key == 3)) then
          close_output()
          return true
        end
        if ch == "j" or key == 1009 then
          out_win.scroll = out_win.scroll + 1
          render_output(title, footer)
          return true
        end
        if ch == "k" or key == 1008 then
          out_win.scroll = math.max(0, out_win.scroll - 1)
          render_output(title, footer)
          return true
        end
        if ch == "y" then
          jot.clipboard.set(out_win.raw)
          jot.notify("Output copied to clipboard")
          return true
        end
        return true
      end,
    })
  else
    jot.ui.float.configure(out_win.win, {
      col = col, row = row, width = w, height = h,
      title = title, footer = footer or "j/k scroll  y copy  q/Esc close",
    })
  end
  if out_open() then
    jot.ui.buffer.set_lines(out_win.buf, 0, -1, false, view)
  end
end

local function show_output(title, text, exit_code)
  out_win.raw = text or ""
  out_win.lines = {}
  for line in (out_win.raw .. "\n"):gmatch("([^\n]*)\n") do
    out_win.lines[#out_win.lines + 1] = line:gsub("\r$", "")
  end
  if #out_win.lines > 1 and out_win.lines[#out_win.lines] == "" then
    table.remove(out_win.lines)
  end
  if #out_win.lines == 0 then
    out_win.lines[1] = "(no output)"
  end
  out_win.scroll = 0
  local status = exit_code ~= nil and ("exit " .. tostring(exit_code)) or "running..."
  render_output(" " .. title .. " [" .. status .. "] ")
end

------------------------------------------------------------------- code runner

local function command_for(ext, file)
  local q = shell_quote(file)
  if ext == "py" then return "python3 " .. q .. " 2>&1" end
  if ext == "js" or ext == "mjs" or ext == "cjs" then return "node " .. q .. " 2>&1" end
  if ext == "lua" then return "lua " .. q .. " 2>&1" end
  if ext == "sh" or ext == "bash" then return "bash " .. q .. " 2>&1" end
  if ext == "rb" then return "ruby " .. q .. " 2>&1" end
  if ext == "go" then return "go run " .. q .. " 2>&1" end
  if ext == "c" then return "cc " .. q .. " -o /tmp/jot_run_c 2>&1 && /tmp/jot_run_c 2>&1" end
  if ext == "cpp" or ext == "cc" or ext == "cxx" then
    return "c++ -std=c++20 " .. q .. " -o /tmp/jot_run_cpp 2>&1 && /tmp/jot_run_cpp 2>&1"
  end
  if ext == "rs" then return "rustc " .. q .. " -o /tmp/jot_run_rs 2>&1 && /tmp/jot_run_rs 2>&1" end
  return nil
end

local function run_code()
  local path = jot.buffer.current_file() or ""
  local ext = ext_of(path)
  local sel = jot.buffer.selection()
  local target_file = path
  local temp_file = nil
  local cwd = path ~= "" and dirname(path) or "."

  if sel and sel.active then
    local snippet = jot.buffer.get_selection() or ""
    if #snippet > 0 then
      if ext == "" then ext = "sh" end
      temp_file = string.format("/tmp/jot_run_%d.%s", os.time(), ext)
      local f = io.open(temp_file, "w")
      if f then
        f:write(snippet)
        f:close()
        target_file = temp_file
      end
    end
  elseif path == "" then
    local text = jot.buffer.get_text() or ""
    ext = "sh"
    temp_file = string.format("/tmp/jot_run_%d.sh", os.time())
    local f = io.open(temp_file, "w")
    if f then
      f:write(text)
      f:close()
      target_file = temp_file
    end
  end

  local cmd = command_for(ext, target_file)
  if not cmd then
    if temp_file then os.remove(temp_file) end
    jot.notify("RunCode: unsupported filetype ." .. (ext ~= "" and ext or "none"))
    return
  end

  show_output("Run: " .. (ext ~= "" and ext or "sh"), "Running...", nil)
  jot.job.capture(cmd, cwd, function(res)
    if temp_file then
      os.remove(temp_file)
    end
    local output = res and res.output or ""
    local code = res and res.exit_code or 1
    show_output("Run: " .. (ext ~= "" and ext or "sh"), output, code)
  end)
end

------------------------------------------------------------------- scratchpad

local scratch = {
  buf = 0,
  win = 0,
  lines = { "" },
  row = 1,
  col = 1,
}

local function scratch_open()
  return scratch.win ~= 0 and jot.ui.float.is_valid(scratch.win)
end

local function close_scratch()
  if scratch_open() then
    pcall(jot.ui.float.close, scratch.win, true)
  end
  if scratch.buf ~= 0 then
    pcall(jot.ui.buffer.delete, scratch.buf)
  end
  scratch.win = 0
  scratch.buf = 0
end

local function paint_scratch()
  local col, row, w, h = centered_rect(86, 22)
  local inner_h = math.max(1, h - 2)
  local view = {}
  local start = math.max(1, scratch.row - inner_h + 1)
  for i = 1, inner_h do
    local idx = start + i - 1
    local text = scratch.lines[idx]
    if text ~= nil then
      if idx == scratch.row then
        local c = math.max(1, math.min(scratch.col, #text + 1))
        view[i] = text:sub(1, c - 1) .. "▏" .. text:sub(c)
      else
        view[i] = text
      end
    else
      view[i] = ""
    end
  end
  local c = palette()
  if not scratch_open() then
    scratch.buf = jot.ui.buffer.create(false, true)
    scratch.win = jot.ui.float.open(scratch.buf, {
      relative = "editor", col = col, row = row, width = w, height = h,
      border = "single", focusable = true, zindex = 68,
      title = " Scratchpad ",
      footer = "type to edit  Ctrl+R run as sh  Ctrl+K clear  Esc close",
      fg = c.fg, bg = c.bg, border_fg = c.border,
      title_fg = c.accent, footer_fg = c.comment,
      on_key = function(ev)
        local key = ev.key or 0
        local ch = (key >= 32 and key < 127) and string.char(key) or ""
        if key == 27 or (ev.ctrl and (ch == "c" or ch == "C" or key == 3)) then
          close_scratch()
          return true
        end
        if ev.ctrl and (ch == "k" or ch == "K" or key == 11) then
          scratch.lines = { "" }
          scratch.row = 1
          scratch.col = 1
          paint_scratch()
          return true
        end
        if ev.ctrl and (ch == "r" or ch == "R" or key == 18) then
          local body = table.concat(scratch.lines, "\n")
          close_scratch()
          local tmp = string.format("/tmp/jot_scratch_%d.sh", os.time())
          local f = io.open(tmp, "w")
          if f then
            f:write(body)
            f:close()
            show_output("Scratch Run", "Running...", nil)
            jot.job.capture("bash " .. shell_quote(tmp) .. " 2>&1", ".", function(res)
              os.remove(tmp)
              show_output("Scratch Run", res and res.output or "", res and res.exit_code or 1)
            end)
          end
          return true
        end
        local line = scratch.lines[scratch.row] or ""
        if key == 13 or key == 10 then
          local before = line:sub(1, scratch.col - 1)
          local after = line:sub(scratch.col)
          scratch.lines[scratch.row] = before
          table.insert(scratch.lines, scratch.row + 1, after)
          scratch.row = scratch.row + 1
          scratch.col = 1
          paint_scratch()
          return true
        end
        if key == 8 or key == 127 then
          if scratch.col > 1 then
            scratch.lines[scratch.row] = line:sub(1, scratch.col - 2) .. line:sub(scratch.col)
            scratch.col = scratch.col - 1
          elseif scratch.row > 1 then
            local prev = scratch.lines[scratch.row - 1]
            scratch.col = #prev + 1
            scratch.lines[scratch.row - 1] = prev .. line
            table.remove(scratch.lines, scratch.row)
            scratch.row = scratch.row - 1
          end
          paint_scratch()
          return true
        end
        if key == 1008 then -- Up
          scratch.row = math.max(1, scratch.row - 1)
          scratch.col = math.min(scratch.col, #(scratch.lines[scratch.row] or "") + 1)
          paint_scratch()
          return true
        end
        if key == 1009 then -- Down
          scratch.row = math.min(#scratch.lines, scratch.row + 1)
          scratch.col = math.min(scratch.col, #(scratch.lines[scratch.row] or "") + 1)
          paint_scratch()
          return true
        end
        if key == 1011 then -- Left
          scratch.col = math.max(1, scratch.col - 1)
          paint_scratch()
          return true
        end
        if key == 1010 then -- Right
          scratch.col = math.min(#line + 1, scratch.col + 1)
          paint_scratch()
          return true
        end
        if #ch == 1 and not ev.ctrl and not ev.alt then
          scratch.lines[scratch.row] = line:sub(1, scratch.col - 1) .. ch .. line:sub(scratch.col)
          scratch.col = scratch.col + 1
          paint_scratch()
          return true
        end
        return true
      end,
    })
  end
  if scratch_open() then
    jot.ui.buffer.set_lines(scratch.buf, 0, -1, false, view)
  end
end

local function toggle_scratch()
  if scratch_open() then
    close_scratch()
  else
    paint_scratch()
  end
end

jot.command("Scratch", toggle_scratch, "Toggle floating scratchpad")
jot.command("RunCode", run_code, "Run current file or selection in an output float")

jot.keymap.set({ "n", "v" }, "Space r", "", "Run / Scratch")
jot.keymap.set("n", "Space r s", toggle_scratch, "Toggle scratchpad")
jot.keymap.set({ "n", "v" }, "Space r r", run_code, "Run file or selection")

jot.scratch = {
  toggle = toggle_scratch,
  run = run_code,
  lines = function() return scratch.lines end,
}

return jot.scratch
