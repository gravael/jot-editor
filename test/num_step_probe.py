#!/usr/bin/env python3
"""PTY probe for Smart Number/Hex/Binary/Date Stepper (] n / [ n)."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("num_step: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("num_step: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-num-step-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        f = ws / "vals.txt"
        f.write_text("mask = 0x0f\ndate = 2027-01-31\ncount = 10\n", encoding="utf-8")

        # Line 1: ] n increments 0x0f -> 0x10;
        # Line 2: j then ] n increments 2027-01-31 -> 2027-02-01;
        # Line 3: j then [ n decrements 10 -> 9.
        s = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[
                (0.0, b"]n"),
                (0.15, b"j"),
                (0.15, b"]n"),
                (0.15, b"j"),
                (0.15, b"[n"),
            ],
            cfg=str(cfg), cwd=str(ws), cols=90, rows=20, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()

        for expected in ("mask = 0x10", "date = 2027-02-01", "count = 9"):
            if expected not in s:
                print(f"num_step: fail: missing '{expected}'\n{s}", file=sys.stderr)
                return 1

    print("num_step: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
