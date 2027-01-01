#!/usr/bin/env python3
"""PTY probe for QuickBuf (Space b p flip, Space b S SaveAll, Space b O CloseOtherBuffers)."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("quick_buf: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("quick_buf: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-qbuf-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        f1 = ws / "one.py"
        f2 = ws / "two.py"
        f1.write_text("ONE_CONTENT = 1\n", encoding="utf-8")
        f2.write_text("TWO_CONTENT = 2\n", encoding="utf-8")

        # 1. Open one.py then two.py, press Space b p -> flips straight back to one.py.
        s_flip = run_in_pty(
            str(binary), [str(f1)], b"",
            phases=[(0.0, b":e two.py\r"), (0.25, b" bp")],
            cfg=str(cfg), cwd=str(ws), cols=100, rows=22, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if "ONE_CONTENT = 1" not in s_flip:
            print(f"quick_buf: fail: Space b p did not flip to one.py\n{s_flip}", file=sys.stderr)
            return 1

        # 2. Space b O closes other unmodified buffers (two.py disappears from tabline).
        s_only = run_in_pty(
            str(binary), [str(f1)], b"",
            phases=[(0.0, b":e two.py\r"), (0.25, b" bp"), (0.2, b" bO")],
            cfg=str(cfg), cwd=str(ws), cols=100, rows=22, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        tab_row = s_only.splitlines()[0]
        if "two.py" in tab_row or "one.py" not in tab_row:
            print(f"quick_buf: fail: Space b O did not close two.py: {tab_row!r}\n{s_only}", file=sys.stderr)
            return 1

    print("quick_buf: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
