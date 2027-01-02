#!/usr/bin/env python3
"""PTY probe for Integrated & Floating Terminal UI and Functions."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("terminal_ui: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("terminal_ui: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-term-ui-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()
        f = ws / "main.ts"
        f.write_text("const x = 1;\n", encoding="utf-8")

        # 1. Open docked terminal (Space t t), run a command, rename it, verify header chrome & cwd leaf.
        s1 = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[
                (0.0, b" tt"),
                (0.45, b"echo TERM_UI_OK\r"),
                (0.35, b"\x1b"),  # Esc unfocuses normal shell
                (0.15, b":termrename build\r"),
            ],
            cfg=str(cfg), cwd=str(ws), cols=110, rows=28, settle=0.6, after=0.35,
            env={"JOT_SAFE_MODE": "1", "SHELL": "/bin/sh"},
        ).text()
        for expected in ("Problems", "Terminal", "build", "ws", "TERM_UI_OK", "+"):
            if expected not in s1:
                print(f"terminal_ui: fail: missing '{expected}' in docked terminal\n{s1}", file=sys.stderr)
                return 1

        # 2. Create second terminal (Space t n), cycle (Space t [), then kill one (Space t x).
        s2 = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[
                (0.0, b" tt"),
                (0.35, b"\x1b"),
                (0.15, b" tn"),
                (0.45, b"\x1b"),
                (0.15, b" t["),
            ],
            cfg=str(cfg), cwd=str(ws), cols=110, rows=28, settle=0.6, after=0.35,
            env={"JOT_SAFE_MODE": "1", "SHELL": "/bin/sh"},
        ).text()
        for expected in ("term 1", "term 2", "×"):
            if expected not in s2:
                print(f"terminal_ui: fail: missing '{expected}' in multi-session terminal\n{s2}", file=sys.stderr)
                return 1

        # 3. Kill active terminal via Space t x closes single-session panel cleanly.
        s_kill = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[
                (0.0, b" tt"),
                (0.35, b"\x1b"),
                (0.15, b" tx"),
            ],
            cfg=str(cfg), cwd=str(ws), cols=110, rows=28, settle=0.6, after=0.35,
            env={"JOT_SAFE_MODE": "1", "SHELL": "/bin/sh"},
        ).text()
        if "Problems" in s_kill or "term 1" in s_kill:
            print(f"terminal_ui: fail: Space t x did not kill terminal\n{s_kill}", file=sys.stderr)
            return 1

        # 4. Open floating terminal (Space t f), verify flush border, title, hint.
        s3 = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" tf")],
            cfg=str(cfg), cwd=str(ws), cols=110, rows=28, settle=0.6, after=0.45,
            env={"JOT_SAFE_MODE": "1", "SHELL": "/bin/sh"},
        ).text()
        for expected in ("▁", "▔", "▕", "▏", "Floating terminal", "Esc hide"):
            if expected not in s3:
                print(f"terminal_ui: fail: missing '{expected}' in floating terminal\n{s3}", file=sys.stderr)
                return 1

        # 5. Ctrl+\ hides the floating terminal cleanly without opening docked panel.
        s4 = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" tf"), (0.45, b"\x1c")],
            cfg=str(cfg), cwd=str(ws), cols=110, rows=28, settle=0.6, after=0.35,
            env={"JOT_SAFE_MODE": "1", "SHELL": "/bin/sh"},
        ).text()
        if "Floating terminal" in s4 or "Problems" in s4:
            print(f"terminal_ui: fail: Ctrl+\\ did not hide floating terminal cleanly\n{s4}", file=sys.stderr)
            return 1

        # 6. Space t which-key submenu lists new terminal actions.
        s5 = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" t")],
            cfg=str(cfg), cwd=str(ws), cols=110, rows=28, settle=0.6, after=0.35,
            env={"JOT_SAFE_MODE": "1", "SHELL": "/bin/sh"},
        ).text()
        for expected in ("Kill terminal", "Toggle zoom", "Clear terminal", "Next terminal"):
            if expected not in s5:
                print(f"terminal_ui: fail: missing '{expected}' in Space t which-key\n{s5}", file=sys.stderr)
                return 1

    print("terminal_ui: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
