#!/usr/bin/env python3
"""PTY probe for Extract Expression to Variable (Space c e / :ExtractVar)."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("extract_var: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("extract_var: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-extractvar-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        f = ws / "calc.ts"
        f.write_text("  return a * 2 + b;\n", encoding="utf-8")

        # Space c e opens Extract Variable prompt, Ctrl+U clears default, type 'total' + Enter.
        s = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" ce"), (0.2, b"\x15total\r")],
            cfg=str(cfg), cwd=str(ws), cols=90, rows=20, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if "const total = a * 2 + b;" not in s or "return total;" not in s:
            print(f"extract_var: fail: did not extract variable cleanly\n{s}", file=sys.stderr)
            return 1

    print("extract_var: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
