#!/usr/bin/env python3
"""PTY probe verifying word, cursor-line, and sidebar selection highlights hide when unfocused."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("focus_highlight: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def find_cell(screen, needle, min_col=0, min_row=0, max_col=None):
    for r in range(min_row, len(screen.cells)):
        line = "".join(screen.cells[r])
        end = max_col if max_col is not None else len(line)
        idx = line.find(needle, min_col, end)
        if idx >= 0:
            return r, idx
    return None, None


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("focus_highlight: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-focus-hl-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()
        f1 = ws / "alpha.py"
        f2 = ws / "beta.py"
        f1.write_text("target_word = 1\nother_line = target_word + 2\nthird_line = 3\n", encoding="utf-8")
        f2.write_text("second = 1\n", encoding="utf-8")
        env = {"JOT_SAFE_MODE": "1"}

        # 1. Editor focused: word occurrence on line 2 highlighted, line 1 gutter highlighted.
        s_ed = run_in_pty(
            str(binary), [str(f1)], b"", cfg=str(cfg), cwd=str(ws),
            cols=100, rows=26, settle=0.8, after=0.3, env=env,
        )
        r2, c_word = find_cell(s_ed, "target_word", min_col=12)
        r3, c_plain = find_cell(s_ed, "third_line")
        if r2 is None or r3 is None:
            print(f"focus_highlight: fail: expected buffer text missing\n{s_ed.text()}", file=sys.stderr)
            return 1
        word_bg_focused = s_ed.bg[r2][c_word]
        plain_bg = s_ed.bg[r3][c_plain]
        if word_bg_focused == plain_bg:
            print(f"focus_highlight: fail: word highlight not active in focused editor (bg={word_bg_focused})", file=sys.stderr)
            return 1

        # Cursor line 1 number bg/fg vs line 3 number bg/fg.
        r1, _ = find_cell(s_ed, "target_word = 1")
        num1_col = "".join(s_ed.cells[r1]).find("1")
        num3_col = "".join(s_ed.cells[r3]).find("3")
        if s_ed.bg[r1][num1_col] == s_ed.bg[r3][num3_col] and s_ed.fg[r1][num1_col] == s_ed.fg[r3][num3_col]:
            print("focus_highlight: fail: cursor line highlight not active in focused editor", file=sys.stderr)
            return 1

        # 2. Sidebar focused (Ctrl+B, then j to select alpha.py):
        #    editor word & cursor-line highlights vanish; sidebar selection row IS highlighted.
        s_sb = run_in_pty(
            str(binary), [str(f1)], b"", phases=[(0.0, b"\x02"), (0.2, b"j")],
            cfg=str(cfg), cwd=str(ws), cols=100, rows=26, settle=0.8, after=0.3, env=env,
        )
        r2_sb, c_word_sb = find_cell(s_sb, "target_word", min_col=30)
        r3_sb, c_plain_sb = find_cell(s_sb, "third_line", min_col=25)
        r1_sb, c_line1_sb = find_cell(s_sb, "target_word = 1", min_col=25)
        if r2_sb is None or r3_sb is None or r1_sb is None:
            print(f"focus_highlight: fail: buffer missing alongside sidebar\n{s_sb.text()}", file=sys.stderr)
            return 1
        if s_sb.bg[r2_sb][c_word_sb] != s_sb.bg[r3_sb][c_plain_sb]:
            print(f"focus_highlight: fail: word highlight stayed visible when sidebar focused (bg={s_sb.bg[r2_sb][c_word_sb]} vs {s_sb.bg[r3_sb][c_plain_sb]})", file=sys.stderr)
            return 1
        ed_left = c_line1_sb - 4
        n1_sb = "".join(s_sb.cells[r1_sb]).find("1", max(0, ed_left))
        n3_sb = "".join(s_sb.cells[r3_sb]).find("3", max(0, ed_left))
        if s_sb.bg[r1_sb][n1_sb] != s_sb.bg[r3_sb][n3_sb] or s_sb.fg[r1_sb][n1_sb] != s_sb.fg[r3_sb][n3_sb]:
            print("focus_highlight: fail: editor cursor line highlight stayed visible when sidebar focused", file=sys.stderr)
            return 1

        ra_sb, ca_sb = find_cell(s_sb, "alpha.py", min_row=0, max_col=26)
        rb_sb, cb_sb = find_cell(s_sb, "beta.py", min_row=0, max_col=26)
        if ra_sb is None or rb_sb is None:
            print(f"focus_highlight: fail: sidebar rows missing\n{s_sb.text()}", file=sys.stderr)
            return 1
        # Top-level entries start directly on row 0 (no pinned root folder row).
        if ra_sb != 0:
            print(f"focus_highlight: fail: expected alpha.py on sidebar row 0, got row {ra_sb}\n{s_sb.text()}", file=sys.stderr)
            return 1
        # One of alpha.py / beta.py is selected and highlighted when sidebar is focused.
        if s_sb.bg[ra_sb][ca_sb] == s_sb.bg[rb_sb][cb_sb]:
            print("focus_highlight: fail: sidebar selection highlight missing while sidebar focused", file=sys.stderr)
            return 1

        # Sidebar right-edge border '│' uses editor default_bg, not sidebar_bg.
        border_col = "".join(s_sb.cells[rb_sb]).find("│")
        if border_col < 0:
            print("focus_highlight: fail: sidebar border '│' missing", file=sys.stderr)
            return 1
        if s_sb.bg[rb_sb][border_col] != s_sb.bg[r3_sb][c_plain_sb]:
            print(
                f"focus_highlight: fail: sidebar border bg ({s_sb.bg[rb_sb][border_col]}) "
                f"!= editor bg ({s_sb.bg[r3_sb][c_plain_sb]})",
                file=sys.stderr,
            )
            return 1

        # 3. Return to editor (Esc keeps sidebar open):
        #    sidebar selection highlight vanishes; editor highlights return.
        s_ret = run_in_pty(
            str(binary), [str(f1)], b"", phases=[(0.0, b"\x02"), (0.2, b"j"), (0.2, b"\x1b")],
            cfg=str(cfg), cwd=str(ws), cols=100, rows=26, settle=0.8, after=0.3, env=env,
        )
        ra_ret, ca_ret = find_cell(s_ret, "alpha.py", min_row=0, max_col=26)
        rb_ret, cb_ret = find_cell(s_ret, "beta.py", min_row=0, max_col=26)
        if s_ret.bg[ra_ret][ca_ret] != s_ret.bg[rb_ret][cb_ret]:
            print(f"focus_highlight: fail: sidebar selection stayed highlighted when editor focused (bg={s_ret.bg[ra_ret][ca_ret]} vs {s_ret.bg[rb_ret][cb_ret]})", file=sys.stderr)
            return 1
        r2_ret, c_word_ret = find_cell(s_ret, "target_word", min_col=30)
        r3_ret, c_plain_ret = find_cell(s_ret, "third_line", min_col=25)
        if s_ret.bg[r2_ret][c_word_ret] == s_ret.bg[r3_ret][c_plain_ret]:
            print("focus_highlight: fail: editor word highlight did not return after refocus", file=sys.stderr)
            return 1

    print("focus_highlight: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
