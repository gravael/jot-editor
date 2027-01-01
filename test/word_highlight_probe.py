#!/usr/bin/env python3
"""PTY probe for low-distraction same-word-under-cursor highlight."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("word_highlight: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def find_text(screen, needle):
    for y, row in enumerate(screen.cells):
        line = "".join(row)
        x = line.find(needle)
        if x >= 0:
            return y, x
    return -1, -1


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("word_highlight: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-word-hl-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        f = ws / "sample.ts"
        f.write_text(
            "const alpha = 1;\n"
            "const beta = alpha + 1;\n"
            "const lonely = 2;\n"
            "const x = x + 1;\n",
            encoding="utf-8",
        )

        # 1. Cursor on repeated word `alpha`: second occurrence gets a distinct bg from normal bg.
        sc1 = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b"w")],  # move from `const` to `alpha` on line 1
            cfg=str(cfg), cwd=str(ws), cols=90, rows=20, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        )
        y2, x_alpha2 = find_text(sc1, "alpha + 1")
        y2_b, x_beta = find_text(sc1, "beta")
        if y2 < 0 or y2_b < 0:
            print(f"word_highlight: fail: could not find expected lines\n{sc1.text()}", file=sys.stderr)
            return 1
        bg_alpha2 = sc1.bg[y2][x_alpha2]
        bg_beta = sc1.bg[y2_b][x_beta]
        if bg_alpha2 == bg_beta:
            print(
                f"word_highlight: fail: repeated 'alpha' was not highlighted (bg={bg_alpha2})",
                file=sys.stderr,
            )
            return 1

        # 2. Cursor on unique word `lonely`: stays on cursor-line bg (no extra highlight box).
        sc2 = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b"jjw")],  # line 3 `lonely`
            cfg=str(cfg), cwd=str(ws), cols=90, rows=20, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        )
        y3, x_lonely = find_text(sc2, "lonely")
        _, x_const3 = find_text(sc2, "const lonely")
        if y3 < 0 or x_const3 < 0:
            print(f"word_highlight: fail: could not find lonely line\n{sc2.text()}", file=sys.stderr)
            return 1
        if sc2.bg[y3][x_lonely] != sc2.bg[y3][x_const3]:
            print(
                f"word_highlight: fail: unique word 'lonely' was highlighted "
                f"(lonely_bg={sc2.bg[y3][x_lonely]}, row_bg={sc2.bg[y3][x_const3]})",
                file=sys.stderr,
            )
            return 1

        # 3. Cursor on 1-char word `x`: second `x` stays unhighlighted.
        sc3 = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b"jjjw")],  # line 4 `x`
            cfg=str(cfg), cwd=str(ws), cols=90, rows=20, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        )
        y4, x_second = find_text(sc3, "x + 1")
        _, x_const4 = find_text(sc3, "const x")
        if y4 < 0 or x_const4 < 0:
            print(f"word_highlight: fail: could not find x line\n{sc3.text()}", file=sys.stderr)
            return 1
        if sc3.bg[y4][x_second] != sc3.bg[y4][x_const4]:
            print(
                f"word_highlight: fail: 1-char word 'x' was highlighted "
                f"(x_bg={sc3.bg[y4][x_second]}, row_bg={sc3.bg[y4][x_const4]})",
                file=sys.stderr,
            )
            return 1

    print("word_highlight: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
