#!/usr/bin/env python3
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("surround: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("surround: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-surround-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        src = root / "sample.txt"
        src.write_text("hello world\n", encoding="utf-8")
        env = {"JOT_SAFE_MODE": "1"}

        # 1) Add surround '"' to word 'hello' -> "hello" world
        # 2) Move inside quotes and change '"' -> '(' -> (hello) world
        # 3) Delete '(' -> hello world
        # 4) Add tag 'b' -> <b>hello</b> world
        screen = run_in_pty(
            str(binary),
            [str(src)],
            b" sy\"",
            phases=[
                (0.15, b"l sh\"("),
                (0.15, b" sx("),
                (0.15, b" sytb\r"),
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
        if "<b>hello</b> world" not in text:
            print(f"surround: fail: expected '<b>hello</b> world'\n{text}", file=sys.stderr)
            return 1

    print("surround: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
