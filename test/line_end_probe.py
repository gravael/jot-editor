#!/usr/bin/env python3
"""PTY probe for Comment-aware End-of-Line Toggle (Space s ; / Space s ,)."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("line_end: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("line_end: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-line-end-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        f = ws / "app.ts"
        f.write_text("const x = 1 // keep\n", encoding="utf-8")

        # 1. Space s ; inserts ';' before trailing comment.
        s1 = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" s;")],
            cfg=str(cfg), cwd=str(ws), cols=90, rows=20, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if "const x = 1; // keep" not in s1:
            print(f"line_end: fail: Space s ; did not insert ';' before comment\n{s1}", file=sys.stderr)
            return 1

        # 2. Second Space s ; removes ';' back to original.
        s2 = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" s;"), (0.15, b" s;")],
            cfg=str(cfg), cwd=str(ws), cols=90, rows=20, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if "const x = 1 // keep" not in s2 or "const x = 1;" in s2:
            print(f"line_end: fail: second Space s ; did not remove ';'\n{s2}", file=sys.stderr)
            return 1

        # 3. Space s , inserts ',' before trailing comment.
        s3 = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" s,")],
            cfg=str(cfg), cwd=str(ws), cols=90, rows=20, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if "const x = 1, // keep" not in s3:
            print(f"line_end: fail: Space s , did not insert ',' before comment\n{s3}", file=sys.stderr)
            return 1

    print("line_end: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
