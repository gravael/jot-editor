#!/usr/bin/env python3
"""PTY probe verifying no UI border paints an outer panel/float background."""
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

        # Use flexoki-dark where Normal.bg (#100F0F) differs from Terminal/Float bg (#1C1B1A).
        (cfg / "configs").mkdir()
        (cfg / "configs" / "settings.conf").write_text("color_scheme = flexoki-dark\n", encoding="utf-8")

        # 1. Docked terminal panel: top rule '─' must carry editor ground bg, not terminal bg.
        sc_dock = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" tt")],
            cfg=str(cfg), cwd=str(ws), cols=100, rows=26, settle=0.6, after=0.4,
            env={"JOT_SAFE_MODE": "1", "SHELL": "/bin/sh"},
        )
        editor_bg = sc_dock.bg[4][20]
        rule_y, rule_x = find_char(sc_dock, "─", min_y=5)
        if rule_y < 0:
            print(f"border_bg: fail: could not find docked terminal top rule\n{sc_dock.text()}", file=sys.stderr)
            return 1
        term_bg = sc_dock.bg[rule_y + 2][20]
        rule_bg = sc_dock.bg[rule_y][rule_x]
        if rule_bg != editor_bg:
            print(
                f"border_bg: fail: docked terminal top rule bg={rule_bg} != editor_bg={editor_bg} "
                f"(term_bg={term_bg})",
                file=sys.stderr,
            )
            return 1

        # 2. Floating terminal: rounded corners and edges must carry editor ground bg.
        sc_float = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" tf")],
            cfg=str(cfg), cwd=str(ws), cols=100, rows=26, settle=0.6, after=0.4,
            env={"JOT_SAFE_MODE": "1", "SHELL": "/bin/sh"},
        )
        fy, fx = find_char(sc_float, "╭", min_y=1)
        by, bx = find_char(sc_float, "╰", min_y=1)
        if fy < 0 or by < 0:
            print(f"border_bg: fail: could not find floating terminal frame\n{sc_float.text()}", file=sys.stderr)
            return 1
        if sc_float.bg[fy][fx] != editor_bg or sc_float.bg[by][bx] != editor_bg or sc_float.bg[fy + 1][fx] != editor_bg:
            print(
                f"border_bg: fail: floating terminal border bg mismatch "
                f"(tl={sc_float.bg[fy][fx]}, bl={sc_float.bg[by][bx]}, left={sc_float.bg[fy + 1][fx]}, "
                f"expected editor_bg={editor_bg})",
                file=sys.stderr,
            )
            return 1

        # 3. Bordered Lua float (:theme quick-pick): frame corners/sides must carry editor ground bg.
        sc_qp = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b":theme\r")],
            cfg=str(cfg), cwd=str(ws), cols=100, rows=26, settle=0.6, after=0.35,
            env={"JOT_SAFE_MODE": "1"},
        )
        qy, qx = find_char(sc_qp, "┌", min_y=1)
        if qy < 0:
            print(f"border_bg: fail: could not find quick-pick border\n{sc_qp.text()}", file=sys.stderr)
            return 1
        if sc_qp.bg[qy][qx] != editor_bg or sc_qp.bg[qy + 1][qx] != editor_bg:
            print(
                f"border_bg: fail: quick-pick float border bg mismatch "
                f"(tl={sc_qp.bg[qy][qx]}, left={sc_qp.bg[qy + 1][qx]}, expected editor_bg={editor_bg})",
                file=sys.stderr,
            )
            return 1

        # 4. Split pane divider (:splitright): vertical divider '│' must carry editor ground bg.
        sc_split = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b":splitright\r")],
            cfg=str(cfg), cwd=str(ws), cols=100, rows=26, settle=0.6, after=0.35,
            env={"JOT_SAFE_MODE": "1"},
        )
        sy, sx = find_char(sc_split, "│", min_y=3)
        if sy < 0:
            print(f"border_bg: fail: could not find split pane divider\n{sc_split.text()}", file=sys.stderr)
            return 1
        if sc_split.bg[sy][sx] != editor_bg:
            print(
                f"border_bg: fail: split pane divider bg={sc_split.bg[sy][sx]} != editor_bg={editor_bg}",
                file=sys.stderr,
            )
            return 1

    print("border_bg: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
