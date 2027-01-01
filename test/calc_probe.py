#!/usr/bin/env python3
"""PTY probe for inline expression evaluator and calculator float (Space r e / Space r c)."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("calc: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("calc: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-calc-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        f = ws / "notes.txt"
        f.write_text("128 * 1024\n", encoding="utf-8")

        # 1. Space r e evaluates cursor line inline -> appends '= 131072'.
        s_inline = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" re")],
            cfg=str(cfg), cwd=str(ws), cols=90, rows=22, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if "128 * 1024 = 131072" not in s_inline:
            print(f"calc: fail: Space r e did not evaluate line\n{s_inline}", file=sys.stderr)
            return 1

        # 2. Space r c opens Calculator float, typing sqrt(144) shows live '= 12'.
        s_float = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" rc"), (0.2, b"sqrt(144)")],
            cfg=str(cfg), cwd=str(ws), cols=90, rows=22, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if "Calculator" not in s_float or "= 12" not in s_float:
            print(f"calc: fail: Calculator float did not compute sqrt(144)\n{s_float}", file=sys.stderr)
            return 1

    print("calc: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
