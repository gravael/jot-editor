#!/usr/bin/env python3
"""PTY probe for MRU fuzzy buffer switcher (Space b b / :Buffers)."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("buffer_switcher: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("buffer_switcher: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-bufswitch-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()
        f1 = ws / "alpha.py"
        f2 = ws / "beta.py"
        f3 = ws / "gamma.py"
        f1.write_text("ALPHA_MARKER = 1\n", encoding="utf-8")
        f2.write_text("BETA_MARKER = 2\n", encoding="utf-8")
        f3.write_text("GAMMA_MARKER = 3\n", encoding="utf-8")
        env = {"JOT_SAFE_MODE": "1"}

        # 1. Open beta.py and gamma.py, press Space b b -> float renders Buffers (3) + preview.
        s_open = run_in_pty(
            str(binary), [str(f1)], b"",
            phases=[(0.0, b":e beta.py\r"), (0.2, b":e gamma.py\r"), (0.2, b" bb")],
            cfg=str(cfg), cwd=str(ws), cols=110, rows=30, settle=0.6, after=0.3, env=env,
        ).text()
        if "Buffers (3)" not in s_open or "beta.py" not in s_open or "BETA_MARKER" not in s_open:
            print(f"buffer_switcher: fail: picker or preview missing\n{s_open}", file=sys.stderr)
            return 1

        # 2. Space b b + Enter immediately switches to previous MRU buffer (beta.py).
        s_switch = run_in_pty(
            str(binary), [str(f1)], b"",
            phases=[(0.0, b":e beta.py\r"), (0.2, b":e gamma.py\r"), (0.2, b" bb"), (0.2, b"\r")],
            cfg=str(cfg), cwd=str(ws), cols=110, rows=30, settle=0.6, after=0.3, env=env,
        ).text()
        if "BETA_MARKER = 2" not in s_switch or "Buffers (" in s_switch:
            print(f"buffer_switcher: fail: Enter did not switch to beta.py\n{s_switch}", file=sys.stderr)
            return 1

        # 3. Fuzzy filter 'alp' + Enter switches to alpha.py.
        s_filter = run_in_pty(
            str(binary), [str(f1)], b"",
            phases=[(0.0, b":e beta.py\r"), (0.2, b":e gamma.py\r"), (0.2, b" bb"), (0.2, b"alp\r")],
            cfg=str(cfg), cwd=str(ws), cols=110, rows=30, settle=0.6, after=0.3, env=env,
        ).text()
        if "ALPHA_MARKER = 1" not in s_filter:
            print(f"buffer_switcher: fail: fuzzy filter did not switch to alpha.py\n{s_filter}", file=sys.stderr)
            return 1

        # 4. Ctrl+D closes selected buffer (beta.py) right from the list; count drops to (2).
        s_del = run_in_pty(
            str(binary), [str(f1)], b"",
            phases=[(0.0, b":e beta.py\r"), (0.2, b":e gamma.py\r"), (0.2, b" bb"), (0.2, b"\x04")],
            cfg=str(cfg), cwd=str(ws), cols=110, rows=30, settle=0.6, after=0.3, env=env,
        ).text()
        if "Buffers (2)" not in s_del or "beta.py" in s_del:
            print(f"buffer_switcher: fail: Ctrl+D did not close beta.py\n{s_del}", file=sys.stderr)
            return 1

        # 5. Ctrl+C dismisses the switcher cleanly.
        s_esc = run_in_pty(
            str(binary), [str(f1)], b"",
            phases=[(0.0, b":e beta.py\r"), (0.2, b" bb"), (0.2, b"\x03")],
            cfg=str(cfg), cwd=str(ws), cols=110, rows=30, settle=0.6, after=0.3, env=env,
        ).text()
        if "Buffers (" in s_esc:
            print(f"buffer_switcher: fail: Ctrl+C did not close switcher\n{s_esc}", file=sys.stderr)
            return 1

    print("buffer_switcher: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
