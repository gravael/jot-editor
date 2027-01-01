#!/usr/bin/env python3
"""PTY probe for Docstring / Comment Stub Generator (Space c Shift+D / :DocStub)."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("docgen: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("docgen: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-docgen-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        f = ws / "math.ts"
        f.write_text("export function computeSum(alpha: number, beta: number = 0): number {\n  return alpha + beta;\n}\n", encoding="utf-8")

        s = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" cD")],
            cfg=str(cfg), cwd=str(ws), cols=100, rows=22, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        for needle in ("/**", "* computeSum", "* @param alpha", "* @param beta", "* @returns", "*/"):
            if needle not in s:
                print(f"docgen: fail: missing {needle!r}\n{s}", file=sys.stderr)
                return 1

    print("docgen: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
