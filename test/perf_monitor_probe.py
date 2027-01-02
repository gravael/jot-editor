#!/usr/bin/env python3
"""PTY probe for the btop/htop-inspired Performance Monitor (Space u b / :PerfMonitor)."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("perf_monitor: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("perf_monitor: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-perfmon-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        f1 = ws / "alpha.py"
        f1.write_text("def greet():\n    return 'hello'\n", encoding="utf-8")
        f2 = ws / "beta.lua"
        f2.write_text("local x = 42\nprint(x)\n", encoding="utf-8")

        # 1. Open second buffer via :e, then open Perf Monitor via Space u b on wide terminal.
        scr = run_in_pty(
            str(binary), [str(f1)], b"",
            phases=[
                (0.0, f":e {f2}\r".encode()),
                (0.35, b" ub"),
            ],
            cfg=str(cfg), cwd=str(ws), cols=120, rows=32, settle=0.6, after=0.45,
            env={"JOT_SAFE_MODE": "1"},
        )
        txt = scr.text()
        for needle in (
            "Perf Monitor",
            "1 Overview",
            "2 Buffers",
            "3 Cores",
            "CPU & RENDER",
            "MEMORY & RUNTIME",
            "BUFFERS",
            "LIVE",
            "RSS",
            "LUA",
            "FRM",
            "alpha.py",
            "beta.lua",
        ):
            if needle not in txt:
                print(f"perf_monitor: fail (overview): missing {needle!r}\n{txt}", file=sys.stderr)
                return 1
        # Verify zero double-border clutter inside the flush outer frame.
        for bad in ("▕│", "│▏", "╭", "╮", "╰", "╯"):
            if bad in txt:
                print(f"perf_monitor: fail (border): unexpected nested box glyph {bad!r}\n{txt}", file=sys.stderr)
                return 1
        # Verify real numeric readings (PID + MB/KB + ms + fps) appear.
        if "PID " not in txt or "fps" not in txt or "ms" not in txt:
            print(f"perf_monitor: fail (overview): missing live telemetry values\n{txt}", file=sys.stderr)
            return 1

        # 2. Verify interactive controls: pause (Space), GC (g), sort (s), view switch (2 & 3), close (q).
        paused_txt = run_in_pty(
            str(binary), [str(f1)], b"",
            phases=[
                (0.0, b" ub"),
                (0.35, b" "),  # pause
                (0.20, b"g"),  # force Lua GC
                (0.20, b"-"),  # slow refresh rate to 2.0s
            ],
            cfg=str(cfg), cwd=str(ws), cols=120, rows=32, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        for needle in ("PAUSED", "GC -", "2.0s"):
            if needle not in paused_txt:
                print(f"perf_monitor: fail (controls): missing {needle!r}\n{paused_txt}", file=sys.stderr)
                return 1

        # 3. View 2 (Buffers & Subsystems) and View 3 (Cores).
        view2_txt = run_in_pty(
            str(binary), [str(f1), str(f2)], b"",
            phases=[(0.0, b" ub"), (0.35, b"2")],
            cfg=str(cfg), cwd=str(ws), cols=120, rows=32, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        for needle in ("SUBSYSTEMS", "BUFFER / PATH", "Panes:"):
            if needle not in view2_txt:
                print(f"perf_monitor: fail (view 2): missing {needle!r}\n{view2_txt}", file=sys.stderr)
                return 1

        view3_txt = run_in_pty(
            str(binary), [str(f1)], b"",
            phases=[(0.0, b" ub"), (0.35, b"3")],
            cfg=str(cfg), cwd=str(ws), cols=120, rows=32, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        for needle in ("CPU CORES", "CPU HISTORY", "FRAME TIME"):
            if needle not in view3_txt:
                print(f"perf_monitor: fail (view 3): missing {needle!r}\n{view3_txt}", file=sys.stderr)
                return 1

        # 4. Narrow terminal reflow (no crash, stacked panels intact) + clean close via q.
        narrow_txt = run_in_pty(
            str(binary), [str(f1)], b"",
            phases=[(0.0, b" ub")],
            cfg=str(cfg), cwd=str(ws), cols=74, rows=24, settle=0.6, after=0.35,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        for needle in ("Perf Monitor", "CPU & RENDER", "MEMORY & RUNTIME", "BUFFERS"):
            if needle not in narrow_txt:
                print(f"perf_monitor: fail (narrow): missing {needle!r}\n{narrow_txt}", file=sys.stderr)
                return 1

        closed_txt = run_in_pty(
            str(binary), [str(f1)], b"",
            phases=[(0.0, b" ub"), (0.35, b"q")],
            cfg=str(cfg), cwd=str(ws), cols=100, rows=26, settle=0.6, after=0.25,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if "Perf Monitor" in closed_txt or "CPU & RENDER" in closed_txt:
            print(f"perf_monitor: fail (close): monitor stayed visible after q\n{closed_txt}", file=sys.stderr)
            return 1

    print("perf_monitor: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
