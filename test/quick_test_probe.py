#!/usr/bin/env python3
"""PTY probe for Quick Test Runner Float (Space r t / :RunTest)."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("quick_test: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("quick_test: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-qtest-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        f = ws / "ok_probe.py"
        f.write_text("print('PROBE_PASSED_999')\n", encoding="utf-8")

        s = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" rt")],
            cfg=str(cfg), cwd=str(ws), cols=100, rows=24, settle=0.6, after=0.6,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        for needle in ("Test Runner (PASS)", "[PASS]", "PROBE_PASSED_999"):
            if needle not in s:
                print(f"quick_test: fail: missing {needle!r}\n{s}", file=sys.stderr)
                return 1

    print("quick_test: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
