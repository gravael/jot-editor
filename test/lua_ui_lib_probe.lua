-- Exercises runtime/lua/lib/ui.lua without an editor.
--
-- The module's text half has no host dependency, and its float half only needs
-- the four jot.ui calls plus the viewport size, so a fake host is enough to
-- pin sizing, centering and key handling. Run with Lua 5.3+ (utf8 is part of
-- the language there):
--
--   lua test/lua_ui_lib_probe.lua
--
-- Exit 0 pass, 1 fail.

local failures = 0

local function check(label, got, want)
  if got ~= want then
    failures = failures + 1
    print(string.format("FAIL %-42s got %s, want %s", label, tostring(got), tostring(want)))
  end
end

local buffers = {}
local floats = {}
local key_callback = nil
local closed = false
local deleted = 0

jot = {
  viewport = {
    info = function()
      return { window = { width = 40, height = 20, status_height = 1 } }
    end,
  },
  ui = {
    buffer = {
      create = function()
        buffers[#buffers + 1] = { "" }
        return #buffers
      end,
      set_lines = function(buf, start, stop, strict, lines)
        buffers[buf] = {}
        for i, line in ipairs(lines) do
          buffers[buf][i] = line
        end
        return true
      end,
      get_lines = function(buf)
        local copy = {}
        for i, line in ipairs(buffers[buf] or {}) do
          copy[i] = line
        end
        if #copy == 0 then
          copy[1] = ""
        end
        return copy
      end,
      delete = function()
        deleted = deleted + 1
        return true
      end,
    },
    float = {
      open = function(buf, config)
        floats[#floats + 1] = config
        return #floats
      end,
      is_valid = function()
        return not closed
      end,
      close = function()
        closed = true
        return true
      end,
      on_key = function(_, callback)
        key_callback = callback
        return true
      end,
    },
  },
}

local path = arg and arg[1] or "runtime/lua/lib/ui.lua"
local ui = dofile(path)

-- Text and cells ------------------------------------------------------------

check("width ascii", ui.width("build ok"), 8)
check("width cjk", ui.width("日本"), 4)
check("width mixed", ui.width("a日b"), 4)
check("width combining", ui.width("e\204\129"), 1)
check("width empty", ui.width(""), 0)
check("width nil", ui.width(nil), 0)

check("take exact", ui.take("abcdef", 3), "abc")
check("take zero", ui.take("abcdef", 0), "")
check("take wide boundary", ui.take("a日本", 3), "a日")
check("take wide overshoot", ui.take("日本", 3), "日")
check("take beyond end", ui.take("abc", 9), "abc")

check("slice middle", ui.slice("abcdef", 1, 3), "bcd")
check("slice start", ui.slice("abcdef", 0, 2), "ab")
check("slice wide", ui.slice("a日本b", 1, 3), "日本")

check("truncate short", ui.truncate("abc", 5), "abc")
check("truncate exact", ui.truncate("abc", 3), "abc")
check("truncate suffix", ui.truncate("abcdef", 4), "abc…")
check("truncate plain", ui.truncate("abcdef", 4, ""), "abcd")
check("truncate wide", ui.width(ui.truncate("日本語です", 5)), 5)
check("truncate tiny", ui.truncate("abcdef", 0), "")

check("pad left", ui.pad("ab", 5), "ab   ")
check("pad right", ui.pad("ab", 5, "right"), "   ab")
check("pad center", ui.pad("ab", 6, "center"), "  ab  ")
check("pad cut", ui.pad("abcdef", 3), "abc")
check("pad wide", ui.width(ui.pad("日", 5)), 5)

check("bar ends", ui.bar("title", "12", 12), "title     12")
check("bar width", ui.width(ui.bar("a", "b", 10)), 10)
check("bar long left", ui.bar("a very long title", "7", 10), "a very lo7")
check("bar right wins", ui.bar("left", "12345678901", 10), "1234567890")

local wrapped = ui.wrap("one two three four", 8)
check("wrap count", #wrapped, 3)
check("wrap first", wrapped[1], "one two")
check("wrap second", wrapped[2], "three")

local forced = ui.wrap("abcdefghij", 4)
check("wrap long word", #forced, 3)
check("wrap long word first", forced[1], "abcd")

local blank = ui.wrap("a\n\nb", 5)
check("wrap newline", #blank, 3)
check("wrap newline blank", blank[2], "")

local rows = ui.table({ { "a", "1" }, { "longer", "22" } }, { headers = { "name", "n" } })
check("table rows", #rows, 3)
check("table header", rows[1], "name    n ")
check("table body", rows[3], "longer  22")

local fitted = ui.table({ { "alpha", "beta", "gamma" } }, { width = 12 })
check("table fits width", ui.width(fitted[1]) <= 12, true)

-- Float ---------------------------------------------------------------------

local help = ui.open({
  title = " Help ",
  lines = { "one", "two" },
})

check("open width", floats[1].width, 8)
check("open height", floats[1].height, 4)
check("open centered col", floats[1].col, 16)
check("open centered row", floats[1].row, 7)
check("open relative", floats[1].relative, "editor")
check("open lines", #buffers[help.buf], 2)
check("open line text", buffers[help.buf][1], "one")

check("open esc consumed", key_callback({ key = 27 }), true)
check("open closed on esc", closed, true)
check("open buffer deleted", deleted, 1)

closed = false
local quit = ui.open({ lines = { "x" }, quit_key = "q" })
check("open q consumed", key_callback({ key = string.byte("q") }), true)
check("open closed on q", closed, true)
quit.close()

-- A 41-line block in an 18-row editor area is clamped, not spilled.
local tall = ui.open({ lines = (function()
  local lines = {}
  for i = 1, 41 do
    lines[i] = tostring(i)
  end
  return lines
end)() })
check("open clamps height", floats[#floats].height, 19)
tall.close()

-- List ----------------------------------------------------------------------

local picked = nil
local list = ui.list({
  title = "Pick",
  items = { "one", { label = "two", detail = "2" }, "three" },
  on_select = function(item, index)
    picked = index
  end,
})

check("list selected first", list.index(), 1)
check("list down consumed", key_callback({ key = 1009 }), true)
check("list selected second", list.index(), 2)
check("list rows draw marker", buffers[list.buf][2]:sub(1, 1), ">")
check("list back up", key_callback({ key = string.byte("k") }), true)
check("list selected first again", list.index(), 1)
check("list enter consumed", key_callback({ key = 13 }), true)
check("list on_select", picked, 1)
check("list closes", closed, true)

if failures > 0 then
  print(string.format("%d failure(s)", failures))
  os.exit(1)
end
print("ui lib probe: ok")
