#!/usr/bin/env python3
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("ts_context: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("ts_context: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-ts-context-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        src = root / "sample.py"
        lines = ["def sticky_outer_func(alpha, beta):"]
        for i in range(1, 55):
            lines.append(f"    step_{i} = alpha + {i}")
        lines.append("    return step_54")
        src.write_text("\n".join(lines) + "\n", encoding="utf-8")
        env = {"JOT_SAFE_MODE": "1"}

        # Jump down 45 lines so line 1 scrolls off screen; sticky context header
        # should stay pinned at the top of the viewport.
        screen = run_in_pty(
            str(binary),
            [str(src)],
            b"45j",
            cfg=str(cfg),
            cwd=str(root),
            cols=100,
            rows=24,
            settle=0.7,
            after=0.5,
            env=env,
        )
        text = screen.text()
        if "sticky_outer_func" not in text:
            print(f"ts_context: fail: sticky header missing after scroll\n{text}", file=sys.stderr)
            return 1

    print("ts_context: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
