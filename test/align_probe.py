#!/usr/bin/env python3
"""PTY probe for Smart Delimiter Alignment (Space s =, Space s :, :Align)."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("align: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("align: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-align-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        f = ws / "vars.lua"
        f.write_text("a = 1\nlonger_name = 2\nxy = 3\n", encoding="utf-8")

        s = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" s=")],
            cfg=str(cfg), cwd=str(ws), cols=90, rows=20, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        for expected in ("a           = 1", "longer_name = 2", "xy          = 3"):
            if expected not in s:
                print(f"align: fail: missing {expected!r}\n{s}", file=sys.stderr)
                return 1

    print("align: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
