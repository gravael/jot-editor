#!/usr/bin/env python3
"""PTY probe for Smart Word & Checkbox Toggle (Space c x / :ToggleWord)."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("dial: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("dial: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-dial-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        f = ws / "demo.md"
        f.write_text("flag = true\n- [ ] finish task\n", encoding="utf-8")

        # Line 1: true -> false; Line 2: - [ ] -> - [x].
        s = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" cx"), (0.2, b"j"), (0.15, b" cx")],
            cfg=str(cfg), cwd=str(ws), cols=90, rows=20, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if "flag = false" not in s or "- [x] finish task" not in s:
            print(f"dial: fail: toggle did not flip boolean and checkbox\n{s}", file=sys.stderr)
            return 1

    print("dial: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
