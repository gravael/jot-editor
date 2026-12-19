#!/usr/bin/env python3
"""PTY probe for modal editing (Normal, Insert, Visual, Visual-Line) and reworked keybinds."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("modal: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def run_scene(binary, config, workspace, args, keys, phases=None):
    env = {"JOT_SAFE_MODE": "1", "SHELL": "/bin/sh"}
    return run_in_pty(
        str(binary),
        args,
        keys,
        cfg=str(config),
        cwd=str(workspace),
        cols=110,
        rows=30,
        settle=0.7,
        after=0.6,
        env=env,
        phases=phases,
    )


def assert_contains(screen, *expected):
    text = screen.text()
    for needle in expected:
        if needle not in text:
            raise AssertionError(f"Expected {needle!r} on screen:\n{text}")


def assert_absent(screen, *forbidden):
    text = screen.text()
    for needle in forbidden:
        if needle in text:
            raise AssertionError(f"Unexpected {needle!r} on screen:\n{text}")


def check(binary, root):
    config = root / "config"
    config.mkdir()
    workspace = root / "workspace"
    workspace.mkdir()

    (config / "init.lua").write_text(
        """
        jot.keymap.set("n", "Space z", function()
            jot.notify("leader-mode:" .. jot.mode.get())
        end, "Probe mode via Space leader")
        jot.keymap.set("i", "Alt+K", function()
            jot.mode.set("normal")
            jot.notify("lua-switched:" .. jot.mode.get())
        end, "Switch to normal from Lua")
        """
    )

    source = workspace / "modal_probe.txt"
    source.write_text('alpha "hello" world\nsecond line\nthird line\n')

    # 1. Starts in NORMAL mode with block cursor; bare keys do not insert text.
    s = run_scene(binary, config, workspace, [str(source)], b"jjkk")
    assert_contains(s, "NORMAL", 'alpha "hello" world', "second line", "third line")
    assert_absent(s, "jjkk")
    if b"\x1b[2 q" not in s.raw:
        raise AssertionError("Expected block cursor sequence (DECSCUSR 2) in Normal mode")

    # 2. Insert with 'i', type text with spaces, exit to NORMAL with Ctrl+C (default).
    s = run_scene(
        binary,
        config,
        workspace,
        [str(source)],
        b"ihey ",
        phases=[(0, b"\x03")],
    )
    assert_contains(s, "NORMAL", 'hey alpha "hello" world')
    if b"\x1b[6 q" not in s.raw:
        raise AssertionError("Expected bar cursor sequence (DECSCUSR 6) while in Insert mode")

    # 3. Verify INSERT badge appears while staying in Insert mode.
    s = run_scene(binary, config, workspace, [str(source)], b"iabc")
    assert_contains(s, "INSERT", 'abcalpha "hello" world')

    # 4. Esc also exits Insert to Normal.
    s = run_scene(
        binary,
        config,
        workspace,
        [str(source)],
        b"ixyz",
        phases=[(0, b"\x1b")],
    )
    assert_contains(s, "NORMAL", 'xyzalpha "hello" world')

    # 5. Normal operators: dd, u (undo), Ctrl+R (redo), dw, ci", o + Ctrl+C.
    s = run_scene(binary, config, workspace, [str(source)], b"dd")
    assert_contains(s, "NORMAL", "second line", "third line")
    assert_absent(s, 'alpha "hello" world')

    s = run_scene(binary, config, workspace, [str(source)], b"ddu")
    assert_contains(s, "NORMAL", 'alpha "hello" world', "second line")

    s = run_scene(binary, config, workspace, [str(source)], b"ddu\x12")
    assert_contains(s, "NORMAL", "second line", "third line")
    assert_absent(s, 'alpha "hello" world')

    s = run_scene(binary, config, workspace, [str(source)], b"dw")
    assert_contains(s, "NORMAL", '"hello" world')
    assert_absent(s, 'alpha "hello"')

    # Move onto "hello", change inside quotes with ci" -> type "new" -> Ctrl+C.
    s = run_scene(
        binary,
        config,
        workspace,
        [str(source)],
        b'f"lci"new',
        phases=[(0, b"\x03")],
    )
    assert_contains(s, "NORMAL", 'alpha "new" world')

    # 6. Visual mode (v): badge + underline cursor + Ctrl+C exits + d deletes selection.
    s = run_scene(binary, config, workspace, [str(source)], b"vll")
    assert_contains(s, "VISUAL")
    if b"\x1b[4 q" not in s.raw:
        raise AssertionError("Expected underline cursor sequence (DECSCUSR 4) in Visual mode")

    s = run_scene(binary, config, workspace, [str(source)], b"vll", phases=[(0, b"\x03")])
    assert_contains(s, "NORMAL", 'alpha "hello" world')

    s = run_scene(binary, config, workspace, [str(source)], b"vlld")
    assert_contains(s, "NORMAL", 'ha "hello" world')

    # 7. Visual-Line mode (V): badge + yank + paste line below.
    s = run_scene(binary, config, workspace, [str(source)], b"V")
    assert_contains(s, "V-LINE")

    s = run_scene(binary, config, workspace, [str(source)], b"Vyp")
    if s.text().count('alpha "hello" world') < 2:
        raise AssertionError(f"Expected Vyp to duplicate first line:\n{s.text()}")

    # 8. Mode-aware Lua keymap + Space leader + jot.mode API.
    s = run_scene(binary, config, workspace, [str(source)], b" z")
    assert_contains(s, "leader-mode:normal")

    # Space u m toggles minimap via Space leader.
    s = run_scene(binary, config, workspace, [str(source)], b" um")
    assert_contains(s, "████")

    # Insert mode Space inserts a space and never fires Normal leader.
    s = run_scene(
        binary,
        config,
        workspace,
        [str(source)],
        b"ix z",
        phases=[(0, b"\x03")],
    )
    assert_contains(s, 'x zalpha "hello" world')
    assert_absent(s, "leader-mode:")

    # Lua jot.mode.set("normal") from Insert mode keymap.
    s = run_scene(binary, config, workspace, [str(source)], b"i\x1bk")
    assert_contains(s, "NORMAL", "lua-switched:normal")

    # 9. ':' opens Ex command palette, '/' opens search, Ctrl+C closes overlays.
    s = run_scene(binary, config, workspace, [str(source)], b":set")
    assert_contains(s, ":set")

    s = run_scene(binary, config, workspace, [str(source)], b":set", phases=[(0, b"\x03")])
    assert_contains(s, "NORMAL", 'alpha "hello" world')

    s = run_scene(binary, config, workspace, [str(source)], b"/second")
    assert_contains(s, "Find", "second", "1/1")

    # 10. Vertical cursor column consistency across empty/short lines, tabs, and '$'.
    vert = workspace / "vertical_probe.txt"
    vert.write_text("0123456789\n\nab\nabcdefghij\n\tfoo\n  bar\n")

    # Start at col 8 (0-based, statusline 1:9), j across empty + short line -> lands at 4:9.
    s = run_scene(binary, config, workspace, [str(vert)], b"8ljjj")
    assert_contains(s, "NORMAL", "4:9")

    # Moving back up 3 lines returns to 1:9 (exact same column).
    s = run_scene(binary, config, workspace, [str(vert)], b"8ljjjkkk")
    assert_contains(s, "NORMAL", "1:9")

    # '$' sticks to end of every line when stepping down across shorter and longer lines.
    s = run_scene(binary, config, workspace, [str(vert)], b"2j$j")
    assert_contains(s, "NORMAL", "4:10")

    # Tabs to spaces (default tab_size=2): line 5 "\tfoo" at 'f' (visual col 2, byte 1) -> j to line 6 "  bar" lands on 'b' (col 3).
    s = run_scene(binary, config, workspace, [str(vert)], b"4jlj")
    assert_contains(s, "NORMAL", "6:3")
    # And k back up lands on 'f' (line 5 col 2).
    s = run_scene(binary, config, workspace, [str(vert)], b"4jljk")
    assert_contains(s, "NORMAL", "5:2")

    # Visual mode j across empty + short line restores column too.
    s = run_scene(binary, config, workspace, [str(vert)], b"8lvjjj")
    assert_contains(s, "VISUAL", "4:9")


def main():
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("modal: skip (missing Jot binary)")
        return 2
    try:
        with tempfile.TemporaryDirectory(prefix="jot-modal-") as path:
            check(binary, Path(path))
    except (AssertionError, OSError) as exc:
        print(exc)
        return 1
    print("modal: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
