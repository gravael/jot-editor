#!/usr/bin/env python3
"""PTY probe for File Management commands (:RenameFile, :DeleteFile)."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("file_manage: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("file_manage: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-fmanage-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        old_f = ws / "before.txt"
        new_f = ws / "after.txt"
        old_f.write_text("KEEP_DATA = 1\n", encoding="utf-8")

        # 1. :RenameFile after.txt renames on disk and switches buffer.
        s_ren = run_in_pty(
            str(binary), [str(old_f)], b"",
            phases=[(0.0, b":RenameFile after.txt\r")],
            cfg=str(cfg), cwd=str(ws), cols=100, rows=22, settle=0.6, after=0.35,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if old_f.exists() or not new_f.is_file() or "after.txt" not in s_ren:
            print(f"file_manage: fail: RenameFile failed\n{s_ren}", file=sys.stderr)
            return 1

        # 2. :DeleteFile removes after.txt from disk.
        s_del = run_in_pty(
            str(binary), [str(new_f)], b"",
            phases=[(0.0, b":DeleteFile\r")],
            cfg=str(cfg), cwd=str(ws), cols=100, rows=22, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if new_f.exists() or "Deleted after.txt" not in s_del:
            print(f"file_manage: fail: DeleteFile failed\n{s_del}", file=sys.stderr)
            return 1

    print("file_manage: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
