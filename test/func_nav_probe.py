#!/usr/bin/env python3
"""PTY probe for Function/Class Jump (] f / [ f) and Duplicate & Comment (Space s Shift+C)."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("func_nav: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("func_nav: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-funcnav-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        f = ws / "mod.py"
        f.write_text("x = 1\n\ndef first():\n    return 1\n\ndef second():\n    return 2\n", encoding="utf-8")

        # 1. ] f jumps to line 3 (def first), second ] f jumps to line 6 (def second).
        s_jump = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b"]f"), (0.15, b"]f")],
            cfg=str(cfg), cwd=str(ws), cols=90, rows=20, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if "6:1" not in s_jump:
            print(f"func_nav: fail: ] f twice did not land on line 6\n{s_jump}", file=sys.stderr)
            return 1

        # 2. Space s C on line 1 comments out original (# x = 1) and duplicates x = 1 on line 2.
        s_dup = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" sC")],
            cfg=str(cfg), cwd=str(ws), cols=90, rows=20, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if " 1 # x = 1" not in s_dup or " 2 x = 1" not in s_dup:
            print(f"func_nav: fail: Space s C did not comment & duplicate\n{s_dup}", file=sys.stderr)
            return 1

    print("func_nav: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
