#!/usr/bin/env python3
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("trouble: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("trouble: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-trouble-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        src = root / "sample.py"
        src.write_text(
            "def first_helper():\n"
            "    # TODO: wire parser cache\n"
            "    return 1\n\n"
            "def second_helper():\n"
            "    # FIXME: handle empty input\n"
            "    return 2\n",
            encoding="utf-8",
        )
        env = {"JOT_SAFE_MODE": "1"}

        # Open Trouble via Space x t, switch to Symbols ('s'), verify symbols render,
        # then switch to TODOs ('t') and verify TODO/FIXME markers render.
        screen = run_in_pty(
            str(binary),
            [str(src)],
            b" xt",
            phases=[(0.2, b"s")],
            cfg=str(cfg),
            cwd=str(root),
            cols=110,
            rows=30,
            settle=0.7,
            after=0.5,
            env=env,
        )
        text = screen.text()
        if "Trouble" not in text or "first_helper" not in text:
            print(f"trouble: fail: symbols view missing\n{text}", file=sys.stderr)
            return 1

        screen2 = run_in_pty(
            str(binary),
            [str(src)],
            b" xt",
            phases=[(0.2, b"t")],
            cfg=str(cfg),
            cwd=str(root),
            cols=110,
            rows=30,
            settle=0.7,
            after=0.5,
            env=env,
        )
        text2 = screen2.text()
        if "wire parser cache" not in text2 or "handle empty input" not in text2:
            print(f"trouble: fail: todos view missing\n{text2}", file=sys.stderr)
            return 1

    print("trouble: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
