#!/usr/bin/env python3
"""PTY probe for Buffer & Workspace Stats dashboard (Space u i / :Stats)."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("stats: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("stats: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-stats-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        f = ws / "sample.py"
        f.write_text("one two three\nfour five\n\nsix\n", encoding="utf-8")

        s = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" ui")],
            cfg=str(cfg), cwd=str(ws), cols=100, rows=24, settle=0.6, after=0.45,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        for needle in ("Buffer & Workspace Stats", "sample.py", "4 total", "6 words", "Workspace: 1 files"):
            if needle not in s:
                print(f"stats: fail: missing {needle!r}\n{s}", file=sys.stderr)
                return 1

    print("stats: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
