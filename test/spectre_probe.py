#!/usr/bin/env python3
"""PTY probe for Project Search & Replace (Space f x / :Spectre)."""
import shutil
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("spectre: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    if not shutil.which("rg"):
        print("spectre: skip (ripgrep 'rg' not installed)")
        return 2

    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("spectre: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-spectre-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        f1 = ws / "a.py"
        f2 = ws / "b.py"
        f1.write_text("value = OLD_TOKEN_99\n", encoding="utf-8")
        f2.write_text("other = OLD_TOKEN_99 + 1\n", encoding="utf-8")

        # 1. Open Space f x, type OLD_TOKEN_99, Tab, type NEW_TOKEN_42 -> shows live -/+ preview.
        s_prev = run_in_pty(
            str(binary), [str(f1)], b"",
            phases=[(0.0, b" fx"), (0.2, b"OLD_TOKEN_99"), (0.4, b"\tNEW_TOKEN_42")],
            cfg=str(cfg), cwd=str(ws), cols=110, rows=28, settle=0.6, after=0.4,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if "Search & Replace" not in s_prev or "- value = OLD_TOKEN_99" not in s_prev or "+ value = NEW_TOKEN_42" not in s_prev:
            print(f"spectre: fail: diff preview missing\n{s_prev}", file=sys.stderr)
            return 1

        # 2. Ctrl+A replaces all matches across both files on disk and in open buffer.
        s_apply = run_in_pty(
            str(binary), [str(f1)], b"",
            phases=[
                (0.0, b" fx"),
                (0.2, b"OLD_TOKEN_99"),
                (0.4, b"\tNEW_TOKEN_42"),
                (0.2, b"\x01"),   # Ctrl+A replace all
                (0.3, b"\x1b"),   # Esc close
            ],
            cfg=str(cfg), cwd=str(ws), cols=110, rows=28, settle=0.6, after=0.4,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if "NEW_TOKEN_42" not in f1.read_text(encoding="utf-8") or "NEW_TOKEN_42" not in f2.read_text(encoding="utf-8"):
            print(f"spectre: fail: files not updated on disk\nf1={f1.read_text()}\nf2={f2.read_text()}", file=sys.stderr)
            return 1
        if "NEW_TOKEN_42" not in s_apply:
            print(f"spectre: fail: open buffer not updated live\n{s_apply}", file=sys.stderr)
            return 1

    print("spectre: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
