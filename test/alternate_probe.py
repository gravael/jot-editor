#!/usr/bin/env python3
"""PTY probe for Alternate / Test File Switcher (Space b a / :Alternate)."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("alternate: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("alternate: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-alt-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        impl = ws / "parser.ts"
        spec = ws / "parser.test.ts"
        impl.write_text("export const IMPL_CODE = 1;\n", encoding="utf-8")
        spec.write_text("test('parser', () => { expect(TEST_SPEC_99).toBe(1); });\n", encoding="utf-8")

        # 1. Space b a jumps from parser.ts to parser.test.ts.
        s1 = run_in_pty(
            str(binary), [str(impl)], b"",
            phases=[(0.0, b" ba")],
            cfg=str(cfg), cwd=str(ws), cols=100, rows=22, settle=0.6, after=0.35,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if "TEST_SPEC_99" not in s1:
            print(f"alternate: fail: Space b a did not open parser.test.ts\n{s1}", file=sys.stderr)
            return 1

        # 2. Pressing Space b a again jumps back to parser.ts.
        s2 = run_in_pty(
            str(binary), [str(impl)], b"",
            phases=[(0.0, b" ba"), (0.3, b" ba")],
            cfg=str(cfg), cwd=str(ws), cols=100, rows=22, settle=0.6, after=0.35,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if "IMPL_CODE = 1" not in s2:
            print(f"alternate: fail: second Space b a did not return to parser.ts\n{s2}", file=sys.stderr)
            return 1

    print("alternate: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
