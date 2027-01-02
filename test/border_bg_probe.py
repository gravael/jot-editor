#!/usr/bin/env python3
"""PTY probe verifying flush 1/8-block borders across docked panels, floats, telescope, and which-key."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("border_bg: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def find_char(screen, ch, min_y=0):
    for y in range(min_y, screen.rows):
        for x in range(screen.cols):
            if screen.cells[y][x] == ch:
                return y, x
    return -1, -1


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("border_bg: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-border-bg-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()
        f = ws / "main.ts"
        f.write_text("const ok = true;\n", encoding="utf-8")

        # Use rose-pine where Normal.bg (#191724) differs from float/terminal surface (#1F1D2E).
        (cfg / "configs").mkdir()
        (cfg / "configs" / "settings.conf").write_text("color_scheme = rose-pine\n", encoding="utf-8")

        # 1. Docked terminal panel: flush '▁' top hairline on editor bg.
        sc_dock = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" tt")],
            cfg=str(cfg), cwd=str(ws), cols=100, rows=26, settle=0.6, after=0.4,
            env={"JOT_SAFE_MODE": "1", "SHELL": "/bin/sh"},
        )
        editor_bg = sc_dock.bg[4][20]
        rule_y, rule_x = find_char(sc_dock, "▁", min_y=5)
        if rule_y < 0 or sc_dock.bg[rule_y][rule_x] != editor_bg:
            print(f"border_bg: fail: docked terminal flush top rule mismatch\n{sc_dock.text()}", file=sys.stderr)
            return 1

        # 2. Sidebar: flush '▏' right divider on editor bg.
        sc_sb = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b"\x02")],
            cfg=str(cfg), cwd=str(ws), cols=100, rows=26, settle=0.6, after=0.35,
            env={"JOT_SAFE_MODE": "1"},
        )
        sby, sbx = find_char(sc_sb, "▏", min_y=2)
        if sby < 0 or sc_sb.bg[sby][sbx] != editor_bg:
            print(f"border_bg: fail: sidebar flush divider mismatch\n{sc_sb.text()}", file=sys.stderr)
            return 1

        # 3. Floating terminal: flush ▁/▔/▕/▏ borders on editor_bg, interior on terminal bg.
        sc_float = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" tf")],
            cfg=str(cfg), cwd=str(ws), cols=100, rows=26, settle=0.6, after=0.4,
            env={"JOT_SAFE_MODE": "1", "SHELL": "/bin/sh"},
        )
        ty, tx = find_char(sc_float, "▁", min_y=1)
        by, bx = find_char(sc_float, "▔", min_y=1)
        ly, lx = find_char(sc_float, "▕", min_y=1)
        ry, rx = find_char(sc_float, "▏", min_y=1)
        if min(ty, by, ly, ry) < 0:
            print(f"border_bg: fail: floating terminal missing flush border glyphs\n{sc_float.text()}", file=sys.stderr)
            return 1
        if (
            sc_float.bg[ty][tx] != editor_bg
            or sc_float.bg[by][bx] != editor_bg
            or sc_float.bg[ly][lx] != editor_bg
            or sc_float.bg[ry][rx] != editor_bg
        ):
            print("border_bg: fail: floating terminal border bg leaked panel bg", file=sys.stderr)
            return 1

        # 4. Bordered Lua float (:theme quick-pick): flush ▁/▔/▕/▏ borders on editor_bg.
        sc_qp = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b":theme\r")],
            cfg=str(cfg), cwd=str(ws), cols=100, rows=26, settle=0.6, after=0.35,
            env={"JOT_SAFE_MODE": "1"},
        )
        qty, qtx = find_char(sc_qp, "▁", min_y=1)
        qly, qlx = find_char(sc_qp, "▕", min_y=1)
        if qty < 0 or qly < 0 or sc_qp.bg[qty][qtx] != editor_bg or sc_qp.bg[qly][qlx] != editor_bg:
            print(f"border_bg: fail: quick-pick flush border mismatch\n{sc_qp.text()}", file=sys.stderr)
            return 1

        # 5. Telescope (Ctrl+E): flush ▁/▔/▕/▏ borders on editor_bg.
        sc_tel = run_in_pty(
            str(binary), [str(f)], b"\x05",
            cfg=str(cfg), cwd=str(ws), cols=100, rows=26, settle=0.6, after=0.45,
            env={"JOT_SAFE_MODE": "1"},
        )
        tty, ttx = find_char(sc_tel, "▁", min_y=1)
        tly, tlx = find_char(sc_tel, "▕", min_y=1)
        if tty < 0 or tly < 0 or sc_tel.bg[tty][ttx] != editor_bg or sc_tel.bg[tly][tlx] != editor_bg:
            print(f"border_bg: fail: telescope flush border mismatch\n{sc_tel.text()}", file=sys.stderr)
            return 1

        # 6. Which-key (Space): flush ▁/▔/▕/▏ borders on editor_bg.
        sc_wk = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" ")],
            cfg=str(cfg), cwd=str(ws), cols=100, rows=26, settle=0.6, after=0.35,
            env={"JOT_SAFE_MODE": "1"},
        )
        wty, wtx = find_char(sc_wk, "▁", min_y=1)
        wly, wlx = find_char(sc_wk, "▕", min_y=1)
        if wty < 0 or wly < 0 or sc_wk.bg[wty][wtx] != editor_bg or sc_wk.bg[wly][wlx] != editor_bg:
            print(f"border_bg: fail: which-key flush border mismatch\n{sc_wk.text()}", file=sys.stderr)
            return 1

    print("border_bg: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
