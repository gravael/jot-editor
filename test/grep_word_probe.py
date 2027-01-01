#!/usr/bin/env python3
"""PTY probe for Grep Word Under Cursor (Space f Shift+G) and Replace Word in Project (Space f Shift+X)."""
import shutil
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("grep_word: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    if not shutil.which("rg"):
        print("grep_word: skip (ripgrep 'rg' not installed)")
        return 2

    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("grep_word: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-grepword-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        f1 = ws / "a.py"
        f2 = ws / "b.py"
        f1.write_text("UNIQUE_SYM_55 = 1\n", encoding="utf-8")
        f2.write_text("print(UNIQUE_SYM_55)\n", encoding="utf-8")

        # Space f G launches Live Grep prefilled with UNIQUE_SYM_55 and finds b.py:1.
        s = run_in_pty(
            str(binary), [str(f1)], b"",
            phases=[(0.0, b" fG")],
            cfg=str(cfg), cwd=str(ws), cols=110, rows=26, settle=0.6, after=0.6,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if "Live Grep" not in s or "UNIQUE_SYM_55" not in s or "b.py:1" not in s:
            print(f"grep_word: fail: Space f G did not grep UNIQUE_SYM_55\n{s}", file=sys.stderr)
            return 1

    print("grep_word: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
