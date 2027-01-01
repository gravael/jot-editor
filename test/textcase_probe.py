#!/usr/bin/env python3
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("textcase: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("textcase: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-textcase-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        src = root / "sample.txt"
        src.write_text("user_profile_id = 1\n", encoding="utf-8")
        env = {"JOT_SAFE_MODE": "1"}

        # Cycle: snake -> camel -> pascal -> kebab -> UPPER_SNAKE
        screen = run_in_pty(
            str(binary),
            [str(src)],
            b" cv",
            phases=[
                (0.15, b" cv"),
                (0.15, b" cv"),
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
        if "user-profile-id = 1" not in text:
            print(f"textcase: fail: expected 'user-profile-id = 1'\n{text}", file=sys.stderr)
            return 1

    print("textcase: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
