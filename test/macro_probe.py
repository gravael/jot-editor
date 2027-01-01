#!/usr/bin/env python3
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("macro: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("macro: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-macro-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        src = root / "sample.txt"
        src.write_text("one\ntwo\nthree\n", encoding="utf-8")
        env = {"JOT_SAFE_MODE": "1"}

        # Record macro @a: insert 'OK_' at line start, return to Normal, move down.
        # Stop recording with 'q', replay on line 2 with '@a', replay on line 3 with '@@'.
        screen = run_in_pty(
            str(binary),
            [str(src)],
            b"qa",
            phases=[
                (0.15, b"iOK_\x03j0"),
                (0.15, b"q"),
                (0.15, b"@a"),
                (0.15, b"@@"),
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
        if "OK_one" not in text or "OK_two" not in text or "OK_three" not in text:
            print(f"macro: fail: expected OK_one/OK_two/OK_three\n{text}", file=sys.stderr)
            return 1

    print("macro: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
