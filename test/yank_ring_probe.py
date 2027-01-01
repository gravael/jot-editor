#!/usr/bin/env python3
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("yank_ring: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("yank_ring: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-yank-ring-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        src = root / "sample.txt"
        src.write_text("FIRST_YANK_ITEM\nSECOND_YANK_ITEM\nTARGET_LINE\n", encoding="utf-8")
        env = {"JOT_SAFE_MODE": "1"}

        # Yank line 1 (yy), move down, yank line 2 (yy), open Yank Ring (Space y).
        screen = run_in_pty(
            str(binary),
            [str(src)],
            b"yy",
            phases=[
                (0.15, b"jyy"),
                (0.15, b" y"),
            ],
            cfg=str(cfg),
            cwd=str(root),
            cols=100,
            rows=30,
            settle=0.7,
            after=0.5,
            env=env,
        )
        text = screen.text()
        if "Yank Ring" not in text or "FIRST_YANK_ITEM" not in text or "SECOND_YANK_ITEM" not in text:
            print(f"yank_ring: fail: picker missing yanked entries\n{text}", file=sys.stderr)
            return 1

    print("yank_ring: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
