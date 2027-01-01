#!/usr/bin/env python3
"""PTY probe for OpenUnderCursor (Space f d) and SortImports (Space c Shift+I)."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("imports: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("imports: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-imports-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        target = ws / "helper.ts"
        target.write_text("export const HELPER_LOADED = 777;\n", encoding="utf-8")

        main_f = ws / "main.ts"
        main_f.write_text(
            'import { z } from "./zeta";\n'
            'import { a } from "./alpha";\n'
            'import { h } from "./helper";\n'
            "\nconst x = 1;\n",
            encoding="utf-8",
        )

        # 1. Space c I sorts the import block alphabetically.
        s_sort = run_in_pty(
            str(binary), [str(main_f)], b"",
            phases=[(0.0, b" cI")],
            cfg=str(cfg), cwd=str(ws), cols=90, rows=20, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if ' 1 import { a } from "./alpha";' not in s_sort or ' 3 import { z } from "./zeta";' not in s_sort:
            print(f"imports: fail: Space c I did not sort imports\n{s_sort}", file=sys.stderr)
            return 1

        # 2. Space f d on line 3 (`from "./helper"`) opens helper.ts.
        s_open = run_in_pty(
            str(binary), [str(main_f)], b"",
            phases=[(0.0, b"3G"), (0.15, b" fd")],
            cfg=str(cfg), cwd=str(ws), cols=90, rows=20, settle=0.6, after=0.35,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if "HELPER_LOADED = 777" not in s_open:
            print(f"imports: fail: Space f d did not open helper.ts\n{s_open}", file=sys.stderr)
            return 1

    print("imports: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
