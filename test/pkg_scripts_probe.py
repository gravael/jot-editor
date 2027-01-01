#!/usr/bin/env python3
"""PTY probe for Project Script Runner Picker (Space r p / :RunScript)."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("pkg_scripts: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("pkg_scripts: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-pkg-scripts-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        (ws / "package.json").write_text('{"scripts":{"build":"echo ok"}}\n', encoding="utf-8")
        (ws / "Makefile").write_text("hello:\n\t@echo MAKE_SCRIPT_OK\n", encoding="utf-8")
        f = ws / "index.js"
        f.write_text("console.log(1);\n", encoding="utf-8")

        s = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" rp")],
            cfg=str(cfg), cwd=str(ws), cols=100, rows=24, settle=0.6, after=0.4,
            env={"JOT_SAFE_MODE": "1"},
        ).text()

        for expected in ("Project Scripts", "npm: build", "make: hello"):
            if expected not in s:
                print(f"pkg_scripts: fail: missing '{expected}' in picker\n{s}", file=sys.stderr)
                return 1

    print("pkg_scripts: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
