#!/usr/bin/env python3
"""PTY probe verifying Telescope uniform left/right border color and boxed input without '>'."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("telescope_ui: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("telescope_ui: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-telescope-ui-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()
        f1 = ws / "alpha_file.py"
        f2 = ws / "beta_file.py"
        f1.write_text("def hello():\n    return 1\n", encoding="utf-8")
        f2.write_text("def world():\n    return 2\n", encoding="utf-8")
        env = {"JOT_SAFE_MODE": "1"}

        screen = run_in_pty(
            str(binary),
            [str(f1)],
            b"\x05alpha",
            cfg=str(cfg),
            cwd=str(ws),
            cols=110,
            rows=30,
            settle=0.7,
            after=0.5,
            env=env,
        )
        lines = screen.text().splitlines()

        # Find the input row containing 'alpha' inside a bordered box without '> '.
        input_row = None
        for r, line in enumerate(lines):
            if "│ alpha" in line and "1 / " in line:
                input_row = r
                break
        if input_row is None:
            print(f"telescope_ui: fail: boxed input without '>' missing\n{screen.text()}", file=sys.stderr)
            return 1

        # Verify boxed input borders: top border above input, bottom border below,
        # and Results box closes right above Input top border.
        if input_row < 3 or input_row + 1 >= len(lines):
            print(f"telescope_ui: fail: unexpected input_row={input_row}", file=sys.stderr)
            return 1
        top_border = lines[input_row - 1]
        bot_border = lines[input_row + 1]
        list_bot = lines[input_row - 2]
        if "┌" not in top_border or "Find Files" not in top_border:
            print(f"telescope_ui: fail: input top border missing: {top_border!r}", file=sys.stderr)
            return 1
        if "└" not in bot_border or "┘" not in bot_border:
            print(f"telescope_ui: fail: input bottom border missing: {bot_border!r}", file=sys.stderr)
            return 1
        if "└" not in list_bot or "┘" not in list_bot:
            print(f"telescope_ui: fail: results bottom border missing: {list_bot!r}", file=sys.stderr)
            return 1

        # Verify left border '│' fg matches right border '│' fg on result & input rows.
        for check_r in (input_row - 3, input_row):
            row_str = "".join(screen.cells[check_r])
            bars = [i for i, ch in enumerate(row_str) if ch == "│"]
            if len(bars) < 2:
                print(f"telescope_ui: fail: expected >=2 border bars on row {check_r}: {row_str!r}", file=sys.stderr)
                return 1
            left_fg = screen.fg[check_r][bars[0]]
            right_fg = screen.fg[check_r][bars[1]]
            if left_fg != right_fg:
                print(
                    f"telescope_ui: fail: left border fg ({left_fg}) != right border fg ({right_fg}) on row {check_r}",
                    file=sys.stderr,
                )
                return 1

    print("telescope_ui: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
