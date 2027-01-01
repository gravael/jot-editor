#!/usr/bin/env python3
"""PTY probe for Git Stash Manager (Space g z / :GitStash)."""
import subprocess
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("git_stash: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def git(cwd, *args):
    return subprocess.run(
        ["git", *args],
        cwd=str(cwd),
        check=True,
        capture_output=True,
        text=True,
    )


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("git_stash: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-stash-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "repo"
        ws.mkdir()

        git(ws, "init", "-q")
        git(ws, "config", "user.email", "test@example.com")
        git(ws, "config", "user.name", "Test")
        f = ws / "app.py"
        f.write_text("STATE = 'clean'\n", encoding="utf-8")
        git(ws, "add", "app.py")
        git(ws, "commit", "-q", "-m", "init")

        f.write_text("STATE = 'stashed_work'\n", encoding="utf-8")
        git(ws, "stash", "push", "-m", "wip-feature-x")

        # 1. Space g z lists stash@{0} and previews diff '+STATE = stashed_work'.
        s_open = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" gz")],
            cfg=str(cfg), cwd=str(ws), cols=114, rows=24, settle=0.6, after=0.6,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        for needle in ("Git Stash (1)", "stash@{0}", "wip-feature-x", "+STATE = 'stashed_work'"):
            if needle not in s_open:
                print(f"git_stash: fail: missing {needle!r}\n{s_open}", file=sys.stderr)
                return 1

        # 2. Pressing 'p' pops stash back onto working tree.
        run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" gz"), (0.4, b"p")],
            cfg=str(cfg), cwd=str(ws), cols=114, rows=24, settle=0.6, after=0.5,
            env={"JOT_SAFE_MODE": "1"},
        )
        if "stashed_work" not in f.read_text(encoding="utf-8"):
            print(f"git_stash: fail: pop did not restore stashed_work: {f.read_text()!r}", file=sys.stderr)
            return 1

    print("git_stash: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
