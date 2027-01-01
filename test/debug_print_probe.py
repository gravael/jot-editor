#!/usr/bin/env python3
"""PTY probe for language-aware Debug Print inserter & cleaner (Space r l / Space r d)."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("debug_print: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("debug_print: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-dbgprint-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        f = ws / "app.ts"
        f.write_text("  const userId = 42;\n  return userId;\n", encoding="utf-8")

        # Move onto userId (w w), Space r l inserts console.log with DEBUGPRINT tag below.
        s_ins = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b"ww"), (0.15, b" rl")],
            cfg=str(cfg), cwd=str(ws), cols=100, rows=20, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if 'console.log("[app.ts:1 DEBUGPRINT] userId =", userId);' not in s_ins:
            print(f"debug_print: fail: Space r l did not insert TS console.log\n{s_ins}", file=sys.stderr)
            return 1

        # Space r d clears all DEBUGPRINT lines cleanly.
        s_clr = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b"ww"), (0.15, b" rl"), (0.2, b" rd")],
            cfg=str(cfg), cwd=str(ws), cols=100, rows=20, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if "DEBUGPRINT" in s_clr or "Removed 1 debug print" not in s_clr:
            print(f"debug_print: fail: Space r d did not clear debug print\n{s_clr}", file=sys.stderr)
            return 1

    print("debug_print: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
