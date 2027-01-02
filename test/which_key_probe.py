#!/usr/bin/env python3
"""PTY probe for bottom rounded multi-column which-key helper popup."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("which_key: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("which_key: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-whichkey-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()
        f = ws / "demo.py"
        f.write_text("print('hello')\n", encoding="utf-8")
        env = {"JOT_SAFE_MODE": "1"}

        # 1. Pressing Space opens the rounded bottom helper with groups + footer hints.
        s_top = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" ")],
            cfg=str(cfg), cwd=str(ws), cols=120, rows=28, settle=0.6, after=0.3, env=env,
        ).text()
        for needle in ("▁", "▔", "▕", "▏", "␣", "→", "+Find", "+Git", "+Buffer", "+Pane", "ESC", "close", "back"):
            if needle not in s_top:
                print(f"which_key: fail: missing {needle!r} in Space popup\n{s_top}", file=sys.stderr)
                return 1

        # 2. Pressing 'g' steps into Git subgroup (breadcrumb shows ␣ › g +Git + git items).
        s_git = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" g")],
            cfg=str(cfg), cwd=str(ws), cols=120, rows=28, settle=0.6, after=0.3, env=env,
        ).text()
        for needle in ("␣ › g", "+Git", "Git panel", "Git diff", "Preview git hunk"):
            if needle not in s_git:
                print(f"which_key: fail: missing {needle!r} in Space g submenu\n{s_git}", file=sys.stderr)
                return 1

        # 3. Backspace from Space g steps back to top-level Space menu.
        s_back = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" g"), (0.15, b"\x7f")],
            cfg=str(cfg), cwd=str(ws), cols=120, rows=28, settle=0.6, after=0.3, env=env,
        ).text()
        if "+Find" not in s_back or "+Git" not in s_back or "␣ › g" in s_back:
            print(f"which_key: fail: Backspace did not step back to Space\n{s_back}", file=sys.stderr)
            return 1

        # 4. Esc closes the popup cleanly.
        s_esc = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" "), (0.15, b"\x1b")],
            cfg=str(cfg), cwd=str(ws), cols=120, rows=28, settle=0.6, after=0.3, env=env,
        ).text()
        if "▁▁▁" in s_esc or "+Find" in s_esc:
            print(f"which_key: fail: Esc did not close popup\n{s_esc}", file=sys.stderr)
            return 1

        # 5. Ctrl+W also opens the pane which-key popup.
        s_pane = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b"\x17")],
            cfg=str(cfg), cwd=str(ws), cols=120, rows=28, settle=0.6, after=0.3, env=env,
        ).text()
        if "Ctrl+W" not in s_pane or "Split right" not in s_pane:
            print(f"which_key: fail: Ctrl+W popup missing pane entries\n{s_pane}", file=sys.stderr)
            return 1

    print("which_key: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
