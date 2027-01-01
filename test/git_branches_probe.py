#!/usr/bin/env python3
"""PTY probe for Git Branch Switcher (Space g c / :GitBranches)."""
import subprocess
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("git_branches: skip (requires a PTY)")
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
        print("git_branches: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-gitbranch-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "repo"
        ws.mkdir()

        git(ws, "init", "-q", "-b", "main")
        git(ws, "config", "user.email", "test@example.com")
        git(ws, "config", "user.name", "Test")
        f = ws / "app.py"
        f.write_text("BRANCH = 'main'\n", encoding="utf-8")
        git(ws, "add", "app.py")
        git(ws, "commit", "-q", "-m", "initial on main")
        git(ws, "checkout", "-q", "-b", "feat-alpha")
        f.write_text("BRANCH = 'feat-alpha'\n", encoding="utf-8")
        git(ws, "add", "app.py")
        git(ws, "commit", "-q", "-m", "work on alpha")

        # 1. Space g c opens branch picker listing feat-alpha and main.
        s_open = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" gc")],
            cfg=str(cfg), cwd=str(ws), cols=100, rows=24, settle=0.6, after=0.5,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if "Git Branches (2)" not in s_open or "feat-alpha" not in s_open or "main" not in s_open:
            print(f"git_branches: fail: branch picker missing entries\n{s_open}", file=sys.stderr)
            return 1

        # 2. Filter 'main' + Enter checks out main branch.
        run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" gc"), (0.4, b"main\r")],
            cfg=str(cfg), cwd=str(ws), cols=100, rows=24, settle=0.6, after=0.5,
            env={"JOT_SAFE_MODE": "1"},
        )
        head = git(ws, "rev-parse", "--abbrev-ref", "HEAD").stdout.strip()
        if head != "main":
            print(f"git_branches: fail: expected HEAD=main, got {head!r}", file=sys.stderr)
            return 1

    print("git_branches: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
