#!/usr/bin/env python3
import json
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("lua UI fallback: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


PARTIAL = "PARTIAL_UI_OVERRIDE"
CUSTOM = "CUSTOM_UI_OVERRIDE"
BUNDLED = "BUNDLED_LUA_PALETTE"


def check(binary, root, name, config, expected, broken_entry=False, break_on_reload=False):
    directory = root / name
    directory.mkdir()
    reload_marker = directory / "loaded"
    if break_on_reload:
        config += (f"\nlocal f = assert(io.open({json.dumps(str(reload_marker))}, 'a'))\n"
                   "f:write('loaded\\n')\nf:close()\n")
    (directory / "init.lua").write_text(config)
    entry = directory / "lua" / "features" / "ui.lua"
    entry.parent.mkdir(parents=True)
    if broken_entry:
        entry.write_text("error('broken UI runtime override')\n")
    else:
        ui = Path(__file__).resolve().parents[1] / "runtime" / "lua" / "features" / "ui.lua"
        entry.write_text(f"""
            local kit = dofile({json.dumps(str(ui))})
            jot.ui.handler('command_palette', function(state)
                if state then jot.screen.write(0, 0, '{BUNDLED}') end
                return kit.command_palette(state)
            end)
        """)

    source = root / "example.txt"
    source.write_text("Lua UI probe\n")
    phases = None
    if break_on_reload:
        def break_override(screen):
            if BUNDLED not in screen.text():
                return False
            entry.write_text("error('broken UI runtime override on reload')\n")
            return True

        phases = [(0, break_override), (0, b"\x1b"), (0, b"@"),
                  (0, b"\x1bpzzyyxxqq")]
    screen = run_in_pty(str(binary), [str(source)], b"\x1bpzzyyxxqq", cols=100, rows=30,
                        phases=phases,
                        cfg=str(directory), cwd=str(root), settle=1.0, after=1.0)
    output = screen.text()
    if expected not in output or PARTIAL in output:
        raise AssertionError(f"{name}: expected {expected!r} and no partial drawing\n{output}")
    if break_on_reload and reload_marker.read_text().splitlines() != ["loaded", "loaded"]:
        raise AssertionError("reload: the plugin setup did not run twice")


def check_picker(binary, root):
    directory = root / "picker"
    directory.mkdir()
    (directory / "init.lua").write_text("""
        jot.input.on_key(function(event)
            if event.char ~= '@' then return false end
            local items = {}
            for i = 1, 30 do
                local entry = string.format('entry %02d', i)
                items[i] = { label = entry, value = entry }
            end
            jot.show_picker('Probe picker', function() return items end, function(value)
                jot.buffer.insert_text('Selected ' .. value)
            end)
            return true
        end)
    """)
    source = root / "picker.txt"
    source.write_text("")
    screen = run_in_pty(str(binary), [str(source)], b"@", cols=100, rows=30,
                        phases=[(0, b"\x1b[B" * 23), (0, b"\x1b[<0;10;6M\x1b[<0;10;6m")],
                        cfg=str(directory), cwd=str(root), settle=1.0, after=1.0)
    if "Selected entry 08" not in screen.text():
        raise AssertionError(f"mouse selection after scrolling\n{screen.text()}")


def main():
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("lua UI fallback: skip (missing Jot binary)")
        return 2

    script = """
        jot.ui.handler('command_palette', function(state)
            if not state then return false end
            jot.screen.write(0, 0, '%s')
            %s
        end)
    """

    try:
        with tempfile.TemporaryDirectory(prefix="jot-lua-ui-") as path:
            root = Path(path)
            for name, painter in (
                ("declined", script % (PARTIAL, "return false")),
                ("failed", script % (PARTIAL, "error('failed after drawing')")),
                ("cleared", script % (CUSTOM, "return true")
                 + "\njot.ui.handler('command_palette', nil)\n"),
                ("accepted", script % (CUSTOM, "return true")),
                ("broken", ""),
                ("reload", "jot.input.on_key(function(event) if event.char == '@' then "
                 "jot.lua.reload(); return true end end)"),
            ):
                expected = {"accepted": CUSTOM, "broken": 'No matches for "zzyyxxqq"'}
                check(binary, root, name, painter, expected.get(name, BUNDLED),
                      name == "broken", name == "reload")
            check_picker(binary, root)
    except (AssertionError, OSError) as exc:
        print(exc)
        return 1
    print("lua UI fallback: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
