#!/usr/bin/env python3
"""PTY probe for Whitespace tools (:TrimWhitespace, :Retab, Space u w)."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("whitespace: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("whitespace: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-ws-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        f = ws / "messy.py"
        f.write_text("a = 1   \n\tb = 2  \nc = 3\n", encoding="utf-8")

        # :TrimWhitespace strips trailing spaces and :Retab converts tab -> spaces, then save.
        s = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b":TrimWhitespace\r"), (0.2, b":Retab spaces\r"), (0.2, b":w\r")],
            cfg=str(cfg), cwd=str(ws), cols=90, rows=20, settle=0.6, after=0.35,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        saved = f.read_text(encoding="utf-8")
        if "\t" in saved or "a = 1 " in saved or "b = 2 " in saved:
            print(f"whitespace: fail: file still has tabs or trailing spaces: {saved!r}\n{s}", file=sys.stderr)
            return 1

    print("whitespace: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
