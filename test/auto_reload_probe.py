#!/usr/bin/env python3
"""PTY probe for External File Auto-Reload (Space u r / :AutoReload)."""
import sys
import tempfile
import threading
import time
from pathlib import Path

if sys.platform == "win32":
    print("auto_reload: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("auto_reload: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-autoreload-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        f = ws / "live.txt"
        f.write_text("ORIGINAL_CONTENT_1\n", encoding="utf-8")

        # 1. External disk write reloads unmodified buffer automatically (no dirty dot).
        def mutate_disk():
            time.sleep(0.9)
            f.write_text("EXTERNAL_UPDATED_2\n", encoding="utf-8")

        t = threading.Thread(target=mutate_disk, daemon=True)
        t.start()
        s_reloaded = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b":AutoReloadCheck\r"), (1.3, b"\x1b[I")],
            cfg=str(cfg), cwd=str(ws), cols=100, rows=24, settle=0.6, after=0.5,
            env={"JOT_SAFE_MODE": "0"},
        ).text()
        t.join(timeout=2)
        if "EXTERNAL_UPDATED_2" not in s_reloaded or "live.txt ●" in s_reloaded:
            print(f"auto_reload: fail: buffer did not reload cleanly\n{s_reloaded}", file=sys.stderr)
            return 1

        # 2. Dirty/modified buffer is NOT clobbered by external disk writes.
        f.write_text("BASE_LINE\n", encoding="utf-8")

        def mutate_disk_dirty():
            time.sleep(1.0)
            f.write_text("EXTERNAL_SHOULD_NOT_OVERWRITE\n", encoding="utf-8")

        t2 = threading.Thread(target=mutate_disk_dirty, daemon=True)
        t2.start()
        s_dirty = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b"iLOCAL_EDIT_\x1b"), (1.3, b"\x1b[I")],
            cfg=str(cfg), cwd=str(ws), cols=100, rows=24, settle=0.6, after=0.4,
            env={"JOT_SAFE_MODE": "0"},
        ).text()
        t2.join(timeout=2)
        if "LOCAL_EDIT_BASE_LINE" not in s_dirty or "EXTERNAL_SHOULD_NOT_OVERWRITE" in s_dirty:
            print(f"auto_reload: fail: dirty buffer was clobbered\n{s_dirty}", file=sys.stderr)
            return 1

    print("auto_reload: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
