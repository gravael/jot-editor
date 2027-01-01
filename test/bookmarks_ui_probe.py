#!/usr/bin/env python3
"""PTY probe for Bookmarks manager float (Space b Shift+B / :Bookmarks)."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("bookmarks_ui: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("bookmarks_ui: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-bm-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        f = ws / "demo.py"
        f.write_text("line1 = 1\nline2 = 2\nline3 = 'BOOKMARK_TARGET'\nline4 = 4\n", encoding="utf-8")

        # Bookmark line 3 (3G, Space b m), go back to line 1 (1G), open Space b B -> sees demo.py:3, Enter jumps to 3:1.
        s_open = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b"3G"), (0.15, b" bm"), (0.15, b"1G"), (0.15, b" bB")],
            cfg=str(cfg), cwd=str(ws), cols=100, rows=24, settle=0.6, after=0.35,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if "Bookmarks (1)" not in s_open or "demo.py:3" not in s_open or "BOOKMARK_TARGET" not in s_open:
            print(f"bookmarks_ui: fail: bookmark picker missing entry\n{s_open}", file=sys.stderr)
            return 1

        s_jump = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b"3G"), (0.15, b" bm"), (0.15, b"1G"), (0.15, b" bB"), (0.2, b"\r")],
            cfg=str(cfg), cwd=str(ws), cols=100, rows=24, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if "3:1" not in s_jump or "Bookmarks (" in s_jump:
            print(f"bookmarks_ui: fail: Enter did not jump to line 3\n{s_jump}", file=sys.stderr)
            return 1

    print("bookmarks_ui: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
