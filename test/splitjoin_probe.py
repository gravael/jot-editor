#!/usr/bin/env python3
"""PTY probe for Smart Split/Join brackets (Space c j / :SplitJoin)."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("splitjoin: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("splitjoin: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-splitjoin-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        f = ws / "demo.lua"
        f.write_text('local cfg = { a = 1, b = "x, y", c = fn(2, 3) }\n', encoding="utf-8")

        # 1. Space c j splits top-level items without breaking "x, y" or fn(2, 3).
        s_split = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" cj")],
            cfg=str(cfg), cwd=str(ws), cols=90, rows=20, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        for needle in ("local cfg = {", "a = 1,", 'b = "x, y",', "c = fn(2, 3)"):
            if needle not in s_split:
                print(f"splitjoin: fail: split output missing {needle!r}\n{s_split}", file=sys.stderr)
                return 1
        # Verify it is now multi-line (line 5 has closing brace).
        if " 5 }" not in s_split:
            print(f"splitjoin: fail: expected 5-line split block\n{s_split}", file=sys.stderr)
            return 1

        # 2. Pressing Space c j a second time joins cleanly back to one line.
        s_join = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" cj"), (0.2, b" cj")],
            cfg=str(cfg), cwd=str(ws), cols=90, rows=20, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if 'local cfg = { a = 1, b = "x, y", c = fn(2, 3) }' not in s_join:
            print(f"splitjoin: fail: second Space c j did not rejoin cleanly\n{s_join}", file=sys.stderr)
            return 1

    print("splitjoin: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
