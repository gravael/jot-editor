#!/usr/bin/env python3
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("scratch: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("scratch: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-scratch-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        src = root / "hello.py"
        src.write_text("print('RUN_CODE_OK_42')\n", encoding="utf-8")
        env = {"JOT_SAFE_MODE": "1"}

        # 1) Run current python file via Space r r -> output float shows stdout + exit 0
        screen = run_in_pty(
            str(binary),
            [str(src)],
            b" rr",
            cfg=str(cfg),
            cwd=str(root),
            cols=100,
            rows=30,
            settle=0.7,
            after=0.9,
            env=env,
        )
        text = screen.text()
        if "RUN_CODE_OK_42" not in text or "exit 0" not in text:
            print(f"scratch: fail: RunCode output missing\n{text}", file=sys.stderr)
            return 1

        # 2) Open floating scratchpad via Space r s and type into it
        screen2 = run_in_pty(
            str(binary),
            [str(src)],
            b" rs",
            phases=[(0.15, b"echo SCRATCH_NOTE")],
            cfg=str(cfg),
            cwd=str(root),
            cols=100,
            rows=30,
            settle=0.7,
            after=0.5,
            env=env,
        )
        text2 = screen2.text()
        if "Scratchpad" not in text2 or "echo SCRATCH_NOTE" not in text2:
            print(f"scratch: fail: Scratchpad text missing\n{text2}", file=sys.stderr)
            return 1

    print("scratch: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
