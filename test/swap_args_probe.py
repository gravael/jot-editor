#!/usr/bin/env python3
"""PTY probe for Smart Argument Swapper (] a / [ a)."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("swap_args: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("swap_args: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-swapargs-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        f = ws / "call.py"
        f.write_text("result = compute(first, nested(1, 2), third)\n", encoding="utf-8")

        # Move inside 'first' (f ( l -> col 18) and press ] a -> swaps 'first' with 'nested(1, 2)'.
        s = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b"0f(l"), (0.15, b"]a")],
            cfg=str(cfg), cwd=str(ws), cols=90, rows=20, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if "compute(nested(1, 2), first, third)" not in s:
            print(f"swap_args: fail: ] a did not swap nested argument cleanly\n{s}", file=sys.stderr)
            return 1

    print("swap_args: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
