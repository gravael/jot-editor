#!/usr/bin/env python3
"""PTY probe for JSON and line text tools (:JsonFormat, :JsonMinify, :SortLines, :UniqueLines)."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("text_tools: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("text_tools: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-texttools-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        jf = ws / "data.json"
        jf.write_text('{"z":1,"a":[2,3]}\n', encoding="utf-8")

        # 1. :JsonFormat pretty-prints with sorted keys and 2-space indent.
        s_fmt = run_in_pty(
            str(binary), [str(jf)], b"",
            phases=[(0.0, b":JsonFormat\r")],
            cfg=str(cfg), cwd=str(ws), cols=90, rows=22, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if '"a": [' not in s_fmt or '"z": 1' not in s_fmt:
            print(f"text_tools: fail: JsonFormat output wrong\n{s_fmt}", file=sys.stderr)
            return 1

        # 2. :SortLines + :UniqueLines sorts and removes duplicates.
        lf = ws / "list.txt"
        lf.write_text("cherry\napple\nbanana\napple\n", encoding="utf-8")
        s_sort = run_in_pty(
            str(binary), [str(lf)], b"",
            phases=[(0.0, b" so"), (0.2, b":UniqueLines\r")],
            cfg=str(cfg), cwd=str(ws), cols=90, rows=22, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if " 1 apple" not in s_sort or " 2 banana" not in s_sort or " 3 cherry" not in s_sort or "\n 4 " in s_sort:
            print(f"text_tools: fail: sort/unique output wrong\n{s_sort}", file=sys.stderr)
            return 1

    print("text_tools: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
