#!/usr/bin/env python3
"""PTY probe for transparent_background option (SGR 49 terminal default bg)."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("transparent_bg: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def find_cell(screen, needle, min_col=0):
    for r, row in enumerate(screen.cells):
        line = "".join(row)
        idx = line.find(needle, min_col)
        if idx >= 0:
            return r, idx
    return None, None


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("transparent_bg: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-transbg-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()
        f = ws / "main.py"
        f.write_text("\n" * 5 + "value = 123\nprint(value)\n", encoding="utf-8")
        env = {"JOT_SAFE_MODE": "1"}

        # 1. Default (transparent_background = false): explicit opaque theme background.
        s_opaque = run_in_pty(
            str(binary), [str(f)], b"",
            cfg=str(cfg), cwd=str(ws), cols=90, rows=24, settle=0.6, after=0.3, env=env,
        )
        r, c = find_cell(s_opaque, "print")
        if r is None:
            print(f"transparent_bg: fail: code missing\n{s_opaque.text()}", file=sys.stderr)
            return 1
        if s_opaque.bg[r][c] == -1:
            print("transparent_bg: fail: expected opaque bg by default, got -1 (SGR 49)", file=sys.stderr)
            return 1

        # 2. Toggle ON live via :Transparent + open sidebar (Ctrl+B): canvas and sidebar use SGR 49 (-1).
        s_trans = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b":Transparent\r"), (0.35, b"\x02")],
            cfg=str(cfg), cwd=str(ws), cols=90, rows=24, settle=0.6, after=0.35, env=env,
        )
        r_ed, c_ed = find_cell(s_trans, "print", min_col=20)
        r_sb, c_sb = find_cell(s_trans, "main.py", min_col=0)
        if r_ed is None or r_sb is None:
            print(f"transparent_bg: fail: expected editor & sidebar cells\n{s_trans.text()}", file=sys.stderr)
            return 1
        if s_trans.bg[r_ed][c_ed] != -1:
            print(f"transparent_bg: fail: editor code bg stayed opaque ({s_trans.bg[r_ed][c_ed]})", file=sys.stderr)
            return 1
        # Empty editor tail cell on same row must also be transparent (-1).
        if s_trans.bg[r_ed][80] != -1:
            print(f"transparent_bg: fail: editor canvas bg stayed opaque ({s_trans.bg[r_ed][80]})", file=sys.stderr)
            return 1
        # Sidebar unselected row cell (blank row below file entry) must be transparent.
        if s_trans.bg[r_sb + 2][2] != -1:
            print(f"transparent_bg: fail: sidebar bg stayed opaque ({s_trans.bg[r_sb + 2][2]})", file=sys.stderr)
            return 1

        # 3. Persisted config reloads transparently on startup.
        s_reopen = run_in_pty(
            str(binary), [str(f)], b"",
            cfg=str(cfg), cwd=str(ws), cols=90, rows=24, settle=0.6, after=0.3, env=env,
        )
        r2, c2 = find_cell(s_reopen, "print")
        if r2 is None or s_reopen.bg[r2][c2] != -1:
            print(f"transparent_bg: fail: persisted transparent_background did not apply on boot (bg={s_reopen.bg[r2][c2] if r2 is not None else 'missing'})", file=sys.stderr)
            return 1

        # 4. Toggle OFF live via :Transparent restores opaque theme bg immediately.
        s_off = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b":Transparent\r")],
            cfg=str(cfg), cwd=str(ws), cols=90, rows=24, settle=0.6, after=0.35, env=env,
        )
        r3, c3 = find_cell(s_off, "print")
        if r3 is None or s_off.bg[r3][c3] == -1:
            print("transparent_bg: fail: toggling transparent_background off did not restore opaque bg", file=sys.stderr)
            return 1

    print("transparent_bg: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
