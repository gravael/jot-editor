#!/usr/bin/env python3
"""PTY probe for Smart Quote Cycler (Space s ' / :CycleQuotes)."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("quote_cycle: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("quote_cycle: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-quote-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        f = ws / "app.ts"
        f.write_text('const msg = "hello";\n', encoding="utf-8")

        # 1. Space s ' cycles "hello" -> 'hello'.
        s1 = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" s'")],
            cfg=str(cfg), cwd=str(ws), cols=90, rows=20, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if "const msg = 'hello';" not in s1:
            print(f"quote_cycle: fail: did not cycle double -> single\n{s1}", file=sys.stderr)
            return 1

        # 2. Second Space s ' cycles 'hello' -> `hello`.
        s2 = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" s'"), (0.15, b" s'")],
            cfg=str(cfg), cwd=str(ws), cols=90, rows=20, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if "const msg = `hello`;" not in s2:
            print(f"quote_cycle: fail: did not cycle single -> backtick\n{s2}", file=sys.stderr)
            return 1

    print("quote_cycle: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
