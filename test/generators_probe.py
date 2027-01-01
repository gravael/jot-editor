#!/usr/bin/env python3
"""PTY probe for inline UUID and Date generators (Space r u / Space r n)."""
import re
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("generators: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("generators: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-gen-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        f = ws / "id.txt"
        f.write_text("id:\ndate:\n", encoding="utf-8")

        # Line 1: Space r u inserts UUID v4; Line 2: Space r n inserts YYYY-MM-DD.
        s = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b"$"), (0.1, b" ru"), (0.15, b"j$"), (0.1, b" rn")],
            cfg=str(cfg), cwd=str(ws), cols=90, rows=20, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if not re.search(r"[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}", s):
            print(f"generators: fail: UUID v4 not inserted\n{s}", file=sys.stderr)
            return 1
        if not re.search(r"\d{4}-\d{2}-\d{2}", s):
            print(f"generators: fail: YYYY-MM-DD date not inserted\n{s}", file=sys.stderr)
            return 1

    print("generators: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
