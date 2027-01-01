#!/usr/bin/env python3
"""PTY probe for Unsaved Diff vs Disk (Space g Shift+D / :UnsavedDiff) and quick toggles."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("unsaved_diff: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("unsaved_diff: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-unsaved-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        f = ws / "demo.py"
        f.write_text("OLD_DISK_VAL = 1\n", encoding="utf-8")

        # Edit line 1 without saving, then press Space g D -> shows -OLD_DISK_VAL and +NEW_OLD_DISK_VAL.
        s = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b"iNEW_\x1b"), (0.15, b" gD")],
            cfg=str(cfg), cwd=str(ws), cols=100, rows=24, settle=0.6, after=0.5,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if "Unsaved Diff: demo.py" not in s or "-OLD_DISK_VAL = 1" not in s or "+NEW_OLD_DISK_VAL = 1" not in s:
            print(f"unsaved_diff: fail: Space g D missing diff lines\n{s}", file=sys.stderr)
            return 1

    print("unsaved_diff: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
