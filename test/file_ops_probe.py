#!/usr/bin/env python3
"""PTY probe for File & Path Operations (Space b y / Space b c / :DuplicateFile)."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("file_ops: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("file_ops: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-fileops-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        f = ws / "hello.py"
        f.write_text("GREETING = 'hi'\n", encoding="utf-8")

        # 1. Space b y copies relative path and notifies.
        s_copy = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" by")],
            cfg=str(cfg), cwd=str(ws), cols=100, rows=22, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if "Copied: hello.py" not in s_copy:
            print(f"file_ops: fail: Space b y did not notify copied path\n{s_copy}", file=sys.stderr)
            return 1

        # 2. Space b c duplicates hello.py -> hello_copy.py and opens it.
        s_dup = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" bc")],
            cfg=str(cfg), cwd=str(ws), cols=100, rows=22, settle=0.6, after=0.35,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        copy_file = ws / "hello_copy.py"
        if not copy_file.is_file() or "hello_copy.py" not in s_dup or "GREETING = 'hi'" not in copy_file.read_text(encoding="utf-8"):
            print(f"file_ops: fail: Space b c did not duplicate file\n{s_dup}", file=sys.stderr)
            return 1

    print("file_ops: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
