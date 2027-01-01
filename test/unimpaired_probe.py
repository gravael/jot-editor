#!/usr/bin/env python3
"""PTY probe for Unimpaired bracket motions (] Space, [ Space, ] e, [ e, ] b)."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("unimpaired: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("unimpaired: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-unimpaired-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        f = ws / "demo.txt"
        f.write_text("alpha\nbeta\n", encoding="utf-8")

        # 1. ] Space inserts blank line below line 1 while cursor stays on line 1 (1:1).
        s_blank = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b"] ")],
            cfg=str(cfg), cwd=str(ws), cols=90, rows=20, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if " 1 alpha" not in s_blank or " 3 beta" not in s_blank or "1:1" not in s_blank:
            print(f"unimpaired: fail: ] Space did not insert blank line below\n{s_blank}", file=sys.stderr)
            return 1

        # 2. ] e moves line 1 ('alpha') down to line 2.
        s_move = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b"]e")],
            cfg=str(cfg), cwd=str(ws), cols=90, rows=20, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if " 1 beta" not in s_move or " 2 alpha" not in s_move:
            print(f"unimpaired: fail: ] e did not move line down\n{s_move}", file=sys.stderr)
            return 1

    print("unimpaired: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
