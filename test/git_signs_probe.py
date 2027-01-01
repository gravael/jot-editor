#!/usr/bin/env python3
"""PTY probe for Git gutter signs and hunk actions (features/git_signs.lua)."""
import subprocess
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("git_signs: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def git(cwd, *args):
    subprocess.run(
        ["git", *args],
        cwd=str(cwd),
        check=True,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("git_signs: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-gitsigns-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "repo"
        ws.mkdir()

        git(ws, "init", "-q")
        git(ws, "config", "user.email", "test@example.com")
        git(ws, "config", "user.name", "Test")
        target = ws / "demo.py"
        target.write_text("line1 = 1\nline2 = 'orig'\nline3 = 3\nline4 = 4\nline5 = 5\n", encoding="utf-8")
        git(ws, "add", "demo.py")
        git(ws, "commit", "-q", "-m", "init")

        # Modify line 2 and add line 6.
        target.write_text("line1 = 1\nline2 = 'changed'\nline3 = 3\nline4 = 4\nline5 = 5\nline6 = 'added'\n", encoding="utf-8")

        # 1. Signs appear in gutter when opened (non-safe mode or explicit :GitSignsRefresh).
        s_signs = run_in_pty(
            str(binary), [str(target)], b"",
            phases=[(0.0, b":GitSignsRefresh\r")],
            cfg=str(cfg), cwd=str(ws), cols=100, rows=26, settle=0.8, after=0.6,
            env={"JOT_SAFE_MODE": "0"},
        ).text()
        if "▎" not in s_signs:
            print(f"git_signs: fail: gutter sign ▎ not rendered\n{s_signs}", file=sys.stderr)
            return 1

        # 2. ]h jumps from line 1 to line 2, then Space g p opens Hunk Preview float.
        s_preview = run_in_pty(
            str(binary), [str(target)], b"",
            phases=[(0.3, b"]h"), (0.2, b" gp")],
            cfg=str(cfg), cwd=str(ws), cols=100, rows=26, settle=0.8, after=0.4,
            env={"JOT_SAFE_MODE": "0"},
        ).text()
        if "Hunk Preview" not in s_preview or "-line2 = 'orig'" not in s_preview or "+line2 = 'changed'" not in s_preview:
            print(f"git_signs: fail: Hunk Preview missing diff lines\n{s_preview}", file=sys.stderr)
            return 1

        # 3. Pressing 'r' inside preview resets the hunk in-place back to 'orig'.
        s_reset = run_in_pty(
            str(binary), [str(target)], b"",
            phases=[(0.3, b"]h"), (0.2, b" gp"), (0.2, b"r")],
            cfg=str(cfg), cwd=str(ws), cols=100, rows=26, settle=0.8, after=0.5,
            env={"JOT_SAFE_MODE": "0"},
        ).text()
        if "line2 = 'orig'" not in s_reset or "Hunk Preview" in s_reset:
            print(f"git_signs: fail: hunk reset did not restore line2 = 'orig'\n{s_reset}", file=sys.stderr)
            return 1

    print("git_signs: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
