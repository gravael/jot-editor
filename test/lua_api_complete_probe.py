#!/usr/bin/env python3
"""PTY probe verifying the completed Lua API surface:
- Autocmds: BufEnter, BufLeave, WinEnter, WinLeave, FocusGained, FocusLost, ColorScheme
- Background buffer APIs: line_count, set_line, set_lines
- Split-pane tree control: current, focus, set_buffer, close, snapshot, restore
- Decorations: gutter sign + mid-line virt_inline rendered on screen
- File watcher: jot.file.watch / unwatch
- Generic LSP request: jot.lsp.request
- Ergonomics: float ev.char, jot.editor.toggle_*
"""
import json
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("lua_api_complete: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("lua_api_complete: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-lua-api-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        plugins = cfg / "plugins"
        plugins.mkdir(parents=True)
        ws = root / "ws"
        ws.mkdir()

        f1 = ws / "one.txt"
        f2 = ws / "two.txt"
        watched = ws / "watched.txt"
        report_path = root / "report.json"

        f1.write_text("alpha one\nbeta two\ngamma three\n", encoding="utf-8")
        f2.write_text("second file line 1\nsecond file line 2\n", encoding="utf-8")
        watched.write_text("initial\n", encoding="utf-8")

        plugin_code = f"""
local json = require("jot.lib.json")
local results = {{
  events = {{}},
  watch_fired = false,
  float_char = "",
}}

local function note(name)
  results.events[name] = (results.events[name] or 0) + 1
end

jot.autocmd("BufEnter", function() note("BufEnter") end)
jot.autocmd("BufLeave", function() note("BufLeave") end)
jot.autocmd("WinEnter", function() note("WinEnter") end)
jot.autocmd("WinLeave", function() note("WinLeave") end)
jot.autocmd("FocusGained", function() note("FocusGained") end)
jot.autocmd("FocusLost", function() note("FocusLost") end)
jot.autocmd("ColorScheme", function(ev)
  note("ColorScheme")
  results.colorscheme = ev and ev.filepath or ""
end)

local watch_id = jot.file.watch({json.dumps(str(watched))}, function(changed)
  results.watch_fired = true
  results.watch_path = changed
end)
results.watch_id = watch_id

jot.command("ApiTestRun", function()
  -- 1. Find one.txt (background) while two.txt is active, and edit one.txt in memory.
  local b1, b2 = nil, jot.buffer.current()
  for _, e in ipairs(jot.buffer.list() or {{}}) do
    if e.path and e.path:sub(-7) == "one.txt" then
      b1 = e.index
    end
  end
  results.b1_count_before = jot.buffer.line_count(b1)
  results.set_line_ok = jot.buffer.set_line(2, "EDITED_BG_LINE", b1)
  results.set_lines_ok = jot.buffer.set_lines(3, 3, {{"BG_NEW_3", "BG_NEW_4"}}, b1)
  results.b1_count_after = jot.buffer.line_count(b1)
  results.b1_line2 = jot.buffer.get_line(2, b1)
  results.b1_line4 = jot.buffer.get_line(4, b1)

  -- 2. Split pane, set buffer, snapshot, close, restore.
  jot.pane.split_vertical()
  local p_after_split = #jot.pane.list()
  local p_cur = jot.pane.current()
  results.pane_count_split = p_after_split
  results.pane_set_buf = jot.pane.set_buffer(p_cur, b1)
  results.pane_focus_1 = jot.pane.focus(1)
  local snap = jot.pane.snapshot()
  results.snap_type = snap and snap.type or "nil"
  results.pane_close_ok = jot.pane.close(2)
  results.pane_count_after_close = #jot.pane.list()
  results.pane_restore_ok = jot.pane.restore(snap)
  results.pane_count_after_restore = #jot.pane.list()
  -- Collapse back to single pane showing b1 so screen assertions see decorations clearly.
  while #jot.pane.list() > 1 do jot.pane.close() end
  jot.buffer.switch(b1)

  -- 3. Gutter sign + mid-line inline virtual text decoration.
  local d1 = jot.decoration.set(b1, {{
    row = 1,
    col = 6,
    width = 0,
    sign = "▎",
    sign_fg = "#66bb6a",
    virt_text = "/*TAG*/",
    virt_inline = true,
    virt_fg = "#e5b567",
    priority = 60,
  }})
  results.deco_id = d1
  local dlist = jot.decoration.list(b1) or {{}}
  for _, d in ipairs(dlist) do
    if d.id == d1 then
      results.deco_roundtrip_sign = d.sign
      results.deco_roundtrip_inline = d.virt_inline
    end
  end

  -- 4. ColorScheme autocmd via theme apply.
  local themes = jot.theme.list() or {{}}
  if #themes > 0 then
    jot.theme.apply(themes[1])
  end

  -- 5. Generic LSP request graceful failure when no client is running.
  local lsp_ok, lsp_err = jot.lsp.request("textDocument/hover", {{}}, function() end)
  results.lsp_req_ok = lsp_ok
  results.lsp_req_err = lsp_err

  -- 6. Ergonomics: editor.toggle_* aliases exist.
  results.has_toggle_sidebar = type(jot.editor.toggle_sidebar) == "function"
  results.has_toggle_zen = type(jot.editor.toggle_zen) == "function"
  results.has_toggle_terminal = type(jot.editor.toggle_terminal) == "function"

  -- 7. Trigger file watcher by modifying watched file.
  jot.file.write({json.dumps(str(watched))}, "updated-by-test\\n")

  -- 8. Open tiny float to test ev.char on key press.
  local fbuf = jot.ui.buffer.create(false, true)
  jot.ui.buffer.set_lines(fbuf, 0, -1, false, {{"float-char-test"}})
  local fwin
  fwin = jot.ui.float.open(fbuf, {{
    relative = "editor", col = 5, row = 5, width = 24, height = 3,
    border = "single", focusable = true, zindex = 70,
    on_key = function(ev)
      results.float_char = ev.char
      jot.ui.float.close(fwin, true)
      jot.ui.buffer.delete(fbuf)
      return true
    end,
  }})
end, "Run Lua API completion test")

jot.command("ApiTestDump", function()
  if watch_id then
    results.unwatch_ok = jot.file.unwatch(watch_id)
    watch_id = nil
  end
  jot.file.write({json.dumps(str(report_path))}, json.encode(results))
end, "Dump API test results")
"""
        (plugins / "api_test.lua").write_text(plugin_code, encoding="utf-8")

        screen = run_in_pty(
            str(binary),
            [str(f1)],
            b"",
            phases=[
                (0.0, b":e two.txt\r"),
                (0.25, b":ApiTestRun\r"),
                (0.3, b"Z"),          # consumed by float on_key -> records ev.char == "Z"
                (0.2, b"\x1b[O"),     # FocusLost
                (0.1, b"\x1b[I"),     # FocusGained
                (0.3, b":ApiTestDump\r"),
            ],
            cfg=str(cfg),
            cwd=str(ws),
            cols=100,
            rows=28,
            settle=0.7,
            after=0.4,
            env={"JOT_SAFE_MODE": "1"},
        ).text()

        if not report_path.is_file():
            print(f"lua_api_complete: fail: report not written\n{screen}", file=sys.stderr)
            return 1

        rep = json.loads(report_path.read_text(encoding="utf-8"))
        events = rep.get("events", {})

        checks = [
            ("BufEnter fired", events.get("BufEnter", 0) >= 1),
            ("BufLeave fired", events.get("BufLeave", 0) >= 1),
            ("WinEnter fired", events.get("WinEnter", 0) >= 1),
            ("WinLeave fired", events.get("WinLeave", 0) >= 1),
            ("FocusGained fired", events.get("FocusGained", 0) >= 1),
            ("FocusLost fired", events.get("FocusLost", 0) >= 1),
            ("ColorScheme fired", events.get("ColorScheme", 0) >= 1),
            ("bg line_count before", rep.get("b1_count_before") == 3),
            ("bg set_line ok", rep.get("set_line_ok") is True),
            ("bg set_lines ok", rep.get("set_lines_ok") is True),
            ("bg line_count after", rep.get("b1_count_after") == 4),
            ("bg line 2 edited", rep.get("b1_line2") == "EDITED_BG_LINE"),
            ("bg line 4 inserted", rep.get("b1_line4") == "BG_NEW_4"),
            ("pane split count", rep.get("pane_count_split") == 2),
            ("pane set_buffer ok", rep.get("pane_set_buf") is True),
            ("pane focus ok", rep.get("pane_focus_1") is True),
            ("pane snapshot type", rep.get("snap_type") == "split"),
            ("pane close ok", rep.get("pane_close_ok") is True and rep.get("pane_count_after_close") == 1),
            ("pane restore ok", rep.get("pane_restore_ok") is True and rep.get("pane_count_after_restore") == 2),
            ("decoration roundtrip sign", rep.get("deco_roundtrip_sign") == "▎"),
            ("decoration roundtrip inline", rep.get("deco_roundtrip_inline") is True),
            ("gutter sign rendered on screen", "▎" in screen),
            ("inline virt_text rendered mid-line", "alpha/*TAG*/ one" in screen),
            ("file.watch fired", rep.get("watch_fired") is True and rep.get("watch_path") == str(watched)),
            ("file.unwatch ok", rep.get("unwatch_ok") is True),
            ("lsp.request graceful no-client", rep.get("lsp_req_ok") is False and "no running" in str(rep.get("lsp_req_err", ""))),
            ("float ev.char == Z", rep.get("float_char") == "Z"),
            ("editor.toggle_* aliases", rep.get("has_toggle_sidebar") and rep.get("has_toggle_zen") and rep.get("has_toggle_terminal")),
        ]

        failed = [name for name, ok in checks if not ok]
        if failed:
            print(f"lua_api_complete: fail: {failed}\nreport={json.dumps(rep, indent=2)}\nscreen:\n{screen}", file=sys.stderr)
            return 1

    print("lua_api_complete: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
