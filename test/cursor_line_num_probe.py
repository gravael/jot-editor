#!/usr/bin/env python3
"""PTY probe: current line number is colored without a background highlight box."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("cursor_line_num: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def find_row(screen, needle):
    for r, row in enumerate(screen.cells):
        if needle in "".join(row):
            return r
    return None


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("cursor_line_num: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-linenr-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()
        f = ws / "sample.cpp"
        f.write_text("int a = 1;\nint b = 2;\nint c = 3;\n", encoding="utf-8")

        # Move cursor to line 2 ('j').
        s = run_in_pty(
            str(binary), [str(f)], b"", phases=[(0.0, b"j")],
            cfg=str(cfg), cwd=str(ws), cols=80, rows=20, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        )
        r1 = find_row(s, "int a = 1;")
        r2 = find_row(s, "int b = 2;")
        r3 = find_row(s, "int c = 3;")
        if r1 is None or r2 is None or r3 is None:
            print(f"cursor_line_num: fail: lines missing\n{s.text()}", file=sys.stderr)
            return 1

        c1 = "".join(s.cells[r1]).find("1")
        c2 = "".join(s.cells[r2]).find("2")
        c3 = "".join(s.cells[r3]).find("3")
        if c1 < 0 or c2 < 0 or c3 < 0:
            print(f"cursor_line_num: fail: line numbers missing\n{s.text()}", file=sys.stderr)
            return 1

        # Current line number fg must differ from non-current line numbers.
        if s.fg[r2][c2] == s.fg[r1][c1]:
            print(f"cursor_line_num: fail: current line number fg ({s.fg[r2][c2]}) not colored", file=sys.stderr)
            return 1

        code_col = "".join(s.cells[r2]).find("int b = 2;")
        # Current line gutter cells (before code) must have NO separate background box.
        for col in range(0, code_col):
            if s.bg[r2][col] != s.bg[r1][c1]:
                print(
                    f"cursor_line_num: fail: gutter col {col} on current line has bg {s.bg[r2][col]} "
                    f"!= normal line num bg {s.bg[r1][c1]}",
                    file=sys.stderr,
                )
                return 1

    print("cursor_line_num: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
