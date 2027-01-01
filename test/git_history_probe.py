#!/usr/bin/env python3
"""PTY probe for Git File History viewer (Space g h / :GitHistory)."""
import subprocess
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("git_history: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def git(cwd, *args):
    subprocess.run(
        ["git", *args],
        cwd=str(cwd),
        check=True,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("git_history: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-githist-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "repo"
        ws.mkdir()

        git(ws, "init", "-q")
        git(ws, "config", "user.email", "test@example.com")
        git(ws, "config", "user.name", "Test")

        f = ws / "app.py"
        f.write_text("v = 'first_version'\n", encoding="utf-8")
        git(ws, "add", "app.py")
        git(ws, "commit", "-q", "-m", "commit one alpha")

        f.write_text("v = 'second_version'\n", encoding="utf-8")
        git(ws, "add", "app.py")
        git(ws, "commit", "-q", "-m", "commit two beta")

        # 1. Space g h opens commit list + live diff for latest commit.
        s_open = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" gh")],
            cfg=str(cfg), cwd=str(ws), cols=116, rows=28, settle=0.6, after=0.6,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        for needle in ("Git History: app.py (2)", "commit two beta", "commit one alpha", "+v = 'second_version'"):
            if needle not in s_open:
                print(f"git_history: fail: missing {needle!r}\n{s_open}", file=sys.stderr)
                return 1

        # 2. Pressing j switches to older commit diff, q closes viewer.
        s_prev = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" gh"), (0.5, b"j")],
            cfg=str(cfg), cwd=str(ws), cols=116, rows=28, settle=0.6, after=0.5,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if "+v = 'first_version'" not in s_prev:
            print(f"git_history: fail: j did not load first commit diff\n{s_prev}", file=sys.stderr)
            return 1

        s_close = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" gh"), (0.4, b"q")],
            cfg=str(cfg), cwd=str(ws), cols=116, rows=28, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if "Git History:" in s_close:
            print(f"git_history: fail: q did not close viewer\n{s_close}", file=sys.stderr)
            return 1

    print("git_history: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
