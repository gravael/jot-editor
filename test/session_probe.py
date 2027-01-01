#!/usr/bin/env python3
"""PTY probe for workspace sessions (Space q s/r/d, :SessionSave/:SessionRestore, auto-restore)."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("session: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("session: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-session-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        cache = root / "cache"
        cache.mkdir()
        ws = root / "ws"
        ws.mkdir()
        f1 = ws / "one.py"
        f2 = ws / "two.py"
        f1.write_text("line1 = 1\nline2 = 2\nline3 = 3\nline4 = 4\nline5 = 5\n", encoding="utf-8")
        f2.write_text("two_a = 10\ntwo_b = 20\ntwo_c = 30\ntwo_d = 40\n", encoding="utf-8")
        env = {"JOT_CACHE_HOME": str(cache)}

        # 1. Open one.py, open two.py, move cursor to line 3 (3G), save session via Space q s.
        s_save = run_in_pty(
            str(binary), [str(f1)], b"",
            phases=[(0.0, b":e two.py\r"), (0.25, b"3G"), (0.15, b" qs")],
            cfg=str(cfg), cwd=str(ws), cols=110, rows=28, settle=0.6, after=0.35, env=env,
        ).text()
        if "Session saved (2 files)" not in s_save:
            print(f"session: fail: save confirmation missing\n{s_save}", file=sys.stderr)
            return 1

        # 2. Reopen workspace directory -> auto-restores two.py at line 3 and keeps one.py tab open.
        s_auto = run_in_pty(
            str(binary), [str(ws)], b"",
            cfg=str(cfg), cwd=str(ws), cols=110, rows=28, settle=0.7, after=0.45, env=env,
        ).text()
        if "two_c = 30" not in s_auto or "one.py" not in s_auto or "3:1" not in s_auto:
            print(f"session: fail: auto-restore missed tabs or cursor line 3\n{s_auto}", file=sys.stderr)
            return 1
        tab_row = s_auto.splitlines()[0].split("│", 1)[-1]
        if tab_row.count("one.py") != 1 or tab_row.count("two.py") != 1:
            print(f"session: fail: duplicate tab on workspace reopen: {tab_row!r}\n{s_auto}", file=sys.stderr)
            return 1

        # 3. Explicit :SessionRestore from a fresh session (with safe mode on) restores cleanly.
        s_manual = run_in_pty(
            str(binary), [str(f1)], b"",
            phases=[(0.0, b" qr")],
            cfg=str(cfg), cwd=str(ws), cols=110, rows=28, settle=0.6, after=0.35,
            env={**env, "JOT_SAFE_MODE": "1"},
        ).text()
        if "two_c = 30" not in s_manual or "Session restored" not in s_manual:
            print(f"session: fail: Space q r did not restore session\n{s_manual}", file=sys.stderr)
            return 1

        # 4. Delete session via Space q d -> subsequent Space q r reports none saved.
        s_del = run_in_pty(
            str(binary), [str(f1)], b"",
            phases=[(0.0, b" qd"), (0.2, b" qr")],
            cfg=str(cfg), cwd=str(ws), cols=110, rows=28, settle=0.6, after=0.3,
            env={**env, "JOT_SAFE_MODE": "1"},
        ).text()
        if "none saved" not in s_del:
            print(f"session: fail: Space q d did not delete session\n{s_del}", file=sys.stderr)
            return 1

        # 5. Single-tab workspace reopened twice never duplicates the tab.
        ws2 = root / "ws_solo"
        ws2.mkdir()
        solo = ws2 / "solo.py"
        solo.write_text("SOLO = 1\n", encoding="utf-8")
        run_in_pty(
            str(binary), [str(solo)], b"",
            phases=[(0.0, b" qs")],
            cfg=str(cfg), cwd=str(ws2), cols=110, rows=28, settle=0.6, after=0.3, env=env,
        )
        s_reopen1 = run_in_pty(
            str(binary), [str(ws2)], b"",
            cfg=str(cfg), cwd=str(ws2), cols=110, rows=28, settle=0.7, after=0.4, env=env,
        ).text()
        s_reopen2 = run_in_pty(
            str(binary), [str(ws2)], b"",
            cfg=str(cfg), cwd=str(ws2), cols=110, rows=28, settle=0.7, after=0.4, env=env,
        ).text()
        for label, scr in (("first reopen", s_reopen1), ("second reopen", s_reopen2)):
            row0 = scr.splitlines()[0].split("│", 1)[-1]
            if row0.count("solo.py") != 1:
                print(f"session: fail: {label} duplicated tab: {row0!r}\n{scr}", file=sys.stderr)
                return 1

    print("session: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
