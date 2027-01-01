#!/usr/bin/env python3
"""PTY probe for Live Grep float (Space f / / :LiveGrep)."""
import shutil
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("live_grep: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    if not shutil.which("rg"):
        print("live_grep: skip (ripgrep 'rg' not installed)")
        return 2

    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("live_grep: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-livegrep-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        f1 = ws / "first.py"
        f2 = ws / "second.py"
        f1.write_text("x = 1\ny = 2\nNEEDLE_ONE = 'hello'\n", encoding="utf-8")
        f2.write_text("a = 10\nb = 20\nNEEDLE_TWO_UNIQUE = 42\nc = 30\n", encoding="utf-8")

        # 1. Press Space f / and type NEEDLE_TWO_UNIQUE -> shows hit + preview.
        s_open = run_in_pty(
            str(binary), [str(f1)], b"",
            phases=[(0.0, b" f/"), (0.2, b"NEEDLE_TWO_UNIQUE")],
            cfg=str(cfg), cwd=str(ws), cols=110, rows=28, settle=0.6, after=0.6,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if "Live Grep" not in s_open or "second.py:3" not in s_open or "NEEDLE_TWO_UNIQUE = 42" not in s_open:
            print(f"live_grep: fail: match or preview missing\n{s_open}", file=sys.stderr)
            return 1

        # 2. Press Enter -> opens second.py and closes Live Grep float.
        s_jump = run_in_pty(
            str(binary), [str(f1)], b"",
            phases=[(0.0, b" f/"), (0.2, b"NEEDLE_TWO_UNIQUE"), (0.5, b"\r")],
            cfg=str(cfg), cwd=str(ws), cols=110, rows=28, settle=0.6, after=0.4,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if "Live Grep" in s_jump or "NEEDLE_TWO_UNIQUE = 42" not in s_jump or "a = 10" not in s_jump:
            print(f"live_grep: fail: Enter did not open second.py\n{s_jump}", file=sys.stderr)
            return 1

    print("live_grep: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
