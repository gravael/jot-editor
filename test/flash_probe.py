#!/usr/bin/env python3
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("flash: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("flash: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-flash-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        src = root / "sample.txt"
        src.write_text(
            "alpha one\n"
            "beta two\n"
            "gamma zeta_target three\n"
            "delta four\n",
            encoding="utf-8",
        )
        env = {"JOT_SAFE_MODE": "1"}

        # Trigger Flash with 's', type 'ze' (unique match -> auto-jump to line 3),
        # then insert 'X' in insert mode to confirm cursor landed on 'zeta_target'.
        screen = run_in_pty(
            str(binary),
            [str(src)],
            b"sze",
            phases=[(0.15, b"iX\x03")],
            cfg=str(cfg),
            cwd=str(root),
            cols=100,
            rows=30,
            settle=0.7,
            after=0.5,
            env=env,
        )
        text = screen.text()
        if "gamma Xzeta_target three" not in text:
            print(f"flash: fail: cursor did not jump to zeta_target\n{text}", file=sys.stderr)
            return 1

        # Trigger Flash on multi-match 'a', confirm Flash badge renders, Esc cancels.
        screen2 = run_in_pty(
            str(binary),
            [str(src)],
            b"sa",
            cfg=str(cfg),
            cwd=str(root),
            cols=100,
            rows=30,
            settle=0.7,
            after=0.4,
            env=env,
        )
        text2 = screen2.text()
        if "Flash: a" not in text2:
            print(f"flash: fail: Flash overlay badge missing\n{text2}", file=sys.stderr)
            return 1

    print("flash: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
