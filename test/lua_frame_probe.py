#!/usr/bin/env python3
import subprocess
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("lua frame: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def check(binary, root):
    config = root / "config"
    config.mkdir()
    workspace = root / "workspace"
    workspace.mkdir()
    source = workspace / "frame_probe.txt"
    source.write_text("Frame probe body\nSecond line\n")
    env = {"JOT_SAFE_MODE": "1", "SHELL": "/bin/sh"}
    (config / "config.lua").write_text("jot.config.set('winbar', 'on')\n")
    (config / "init.lua").write_text("""
        jot.screen.on_paint(function()
            jot.screen.write(90, 0, 'Last painted row')
        end)
        jot.command('ProbePopup', function()
            jot.ui.popup('int pinned = 3;', 'Probe popup')
        end)
    """)

    def scene(args, keys, expected, absent=(), phases=None):
        screen = run_in_pty(str(binary), args, keys, cfg=str(config), cwd=str(workspace),
                            cols=110, rows=32, settle=0.8, after=0.8, env=env, phases=phases)
        output = screen.text()
        if ("Last painted row" not in output.splitlines()[0]
                or any(text not in output for text in expected)
                or any(text in output for text in absent)):
            raise AssertionError(f"Expected {expected!r}, should omit {absent!r}\n{output}")
        return screen

    scene([], b"", ("Start", "Recent Folders"), ("Frame probe body",))
    normal = scene([str(source)], b"", ("Frame probe body", "Second line"))
    if "frame_probe.txt" not in normal.text().splitlines()[0]:
        raise AssertionError("The workspace tab is missing from the top row")
    if "frame_probe.txt" not in normal.text().splitlines()[1]:
        raise AssertionError("The breadcrumb is missing below the workspace tab")
    split = scene([str(source)], b"\x1bp:splitv\r", ("Frame probe body", "Second line"))
    if split.text().count("Frame probe body") != 2:
        raise AssertionError("The split did not draw both buffers")
    zoom = scene([str(source)], b"\x1bp:splitv\r", ("Frame probe body",),
                 phases=[(0, b"\x1bp:panezoom\r")])
    if zoom.text().count("Frame probe body") != 1:
        raise AssertionError("Pane zoom left the other pane visible")
    scene([str(source)], b"\x1bpzzxxqq", ('No matches for "zzxxqq"', ":zzxxqq"))
    scene([str(source)], b"\x1bp:settings\r", ("Settings", "Search", "Frame probe body"))
    scene([str(source)], b"\x1bpProbePopup\r", ("Probe popup", "int pinned = 3;"))
    scene([str(source)], b"\x06Second", ("Find", "Second", "1/1"))
    scene([str(source)], b"\x1bp:isearch\rSecond", ("I-search: Second", "plain"))
    folded = workspace / "fold_probe.py"
    folded.write_text("def example():\n    secret = 1\n    return secret\n\nafter_fold = 2\n")
    scene([str(folded)], b"\x1bp:fold\r", ("… 3 lines", "after_fold"), ("secret = 1",))
    scene([str(source)], b"\x1b[<2;12;3M", ("Copy", "Paste"))
    scene([str(source)], b"\x1bp:minimap\r", ("Frame probe body", "████"))
    unsupported = workspace / "frame_probe.pdf"
    unsupported.write_bytes(b"%PDF-1.4\n\x00\xff")
    scene([str(unsupported)], b"", ("Unsupported Type",))
    image = workspace / "frame_probe.ppm"
    image.write_text("P3\n1 1\n255\n255 0 0\n")
    scene([str(image)], b"", ("frame_probe.ppm", "1x1"))
    scene([str(source)], b"\x1bp:terminalnew\r", ("terminal probe output",),
          phases=[(0, b"printf 'terminal probe %s\\n' output\r")])
    scene([str(source)], b"\x1bp:terminalfloat\r", ("Floating terminal", "floating probe output"),
          phases=[(0, b"printf 'floating probe %s\\n' output\r")])
    scene([str(source)], b"\x1b[109;6u", ("Problems", "No problems"))
    scene([str(source)], b"\x1bp:debugpanel\r", ("Debug", "No debug session"))
    scene([str(workspace)], b"", ("fold_probe.py", "frame_probe.txt"))
    scene([str(source)], b"\x1bp:tsplayground\r", ("Tree-sitter", "frame_probe.txt"))
    subprocess.run(["git", "init", "-q", str(workspace)], check=True)
    subprocess.run(["git", "-C", str(workspace), "add", source.name], check=True)
    source.write_text("Frame probe body\nChanged line\n")
    scene([str(source)], b"\x1bp:gitpanel\r", ("Git Panel", "1 staged", "frame_probe.txt"))
    scene([str(source)], b"\x1bp:gitdiff\r", ("Git Diff", "+Changed line"))
    telescope = scene([str(source)], b"\x05", ("frame_probe.txt", "Frame probe body"))
    if normal.cells == telescope.cells:
        raise AssertionError("The file finder did not change the screen")
    scene([str(source)], b"\x05", ("Frame probe body", "Changed line"),
          phases=[(0, b"\x1b")])


def main():
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("lua frame: skip (missing Jot binary)")
        return 2
    try:
        with tempfile.TemporaryDirectory(prefix="jot-frame-") as path:
            check(binary, Path(path))
    except (AssertionError, OSError, subprocess.CalledProcessError) as exc:
        print(exc)
        return 1
    print("lua frame: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
