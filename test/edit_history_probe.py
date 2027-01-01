#!/usr/bin/env python3
"""PTY probe for Edit-Location Changelist ([ c / ] c / Space f e)."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("edit_history: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("edit_history: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-edithist-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        f = ws / "notes.txt"
        f.write_text("\n".join(f"line {i}" for i in range(1, 15)) + "\n", encoding="utf-8")

        # Edit line 2, edit line 10, jump to line 14, press [ c -> lands back on line 10, [ c again -> line 2.
        s = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[
                (0.0, b"2GiA\x1b"),
                (0.2, b"10GiB\x1b"),
                (0.2, b"14G"),
                (0.15, b"[c"),
                (0.15, b"[c"),
            ],
            cfg=str(cfg), cwd=str(ws), cols=90, rows=22, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if "2:" not in s:
            print(f"edit_history: fail: [ c twice did not return to line 2\n{s}", file=sys.stderr)
            return 1

    print("edit_history: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
