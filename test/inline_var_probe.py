#!/usr/bin/env python3
"""PTY probe for Inline Variable Refactoring (Space c Shift+N / :InlineVar)."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("inline_var: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("inline_var: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-inline-var-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        f = ws / "calc.ts"
        f.write_text("const total = a + b;\nreturn total * 2;\n", encoding="utf-8")

        s = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" cN")],
            cfg=str(cfg), cwd=str(ws), cols=90, rows=20, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()

        if "return (a + b) * 2;" not in s:
            print(f"inline_var: fail: expected inlined expression\n{s}", file=sys.stderr)
            return 1
        if "const total = a + b;" in s:
            print(f"inline_var: fail: declaration line was not removed\n{s}", file=sys.stderr)
            return 1

    print("inline_var: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
