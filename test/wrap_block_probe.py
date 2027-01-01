#!/usr/bin/env python3
"""PTY probe for Language-aware Block Wrapper (Space s t / Space s i)."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("wrap_block: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("wrap_block: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-wrap-block-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        # 1. TypeScript try/catch wrapper via Space s t.
        ts = ws / "work.ts"
        ts.write_text("  doWork();\n", encoding="utf-8")
        s1 = run_in_pty(
            str(binary), [str(ts)], b"",
            phases=[(0.0, b" st"), (0.2, b":w\r")],
            cfg=str(cfg), cwd=str(ws), cols=90, rows=20, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        ts_disk = ts.read_text(encoding="utf-8")
        for expected in ("try {", "doWork();", "} catch (err) {"):
            if expected not in s1:
                print(f"wrap_block: fail: missing '{expected}' on screen\n{s1}", file=sys.stderr)
                return 1
        if "  try {\n    doWork();\n  } catch (err) {\n  }" not in ts_disk:
            print(f"wrap_block: fail: unexpected TS indentation on disk:\n{ts_disk!r}", file=sys.stderr)
            return 1

        # 2. Python if wrapper via Space s i.
        py = ws / "work.py"
        py.write_text("  run_task()\n", encoding="utf-8")
        s2 = run_in_pty(
            str(binary), [str(py)], b"",
            phases=[(0.0, b" si"), (0.2, b":w\r")],
            cfg=str(cfg), cwd=str(ws), cols=90, rows=20, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        py_disk = py.read_text(encoding="utf-8")
        for expected in ("if condition:", "run_task()"):
            if expected not in s2:
                print(f"wrap_block: fail: missing '{expected}' on screen\n{s2}", file=sys.stderr)
                return 1
        if "  if condition:\n    run_task()" not in py_disk:
            print(f"wrap_block: fail: unexpected Python indentation on disk:\n{py_disk!r}", file=sys.stderr)
            return 1

    print("wrap_block: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
