#!/usr/bin/env python3
import subprocess
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("git_blame: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("git_blame: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-git-blame-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        repo = root / "repo"
        repo.mkdir()
        subprocess.run(["git", "init", "-q", str(repo)], check=True)
        subprocess.run(["git", "-C", str(repo), "config", "user.name", "BlameTester"], check=True)
        subprocess.run(["git", "-C", str(repo), "config", "user.email", "blame@example.com"], check=True)
        src = repo / "demo.py"
        src.write_text("# regular python comment\nx = 42\n", encoding="utf-8")
        subprocess.run(["git", "-C", str(repo), "add", "demo.py"], check=True)
        subprocess.run(["git", "-C", str(repo), "commit", "-q", "-m", "initial blame commit"], check=True)

        screen = run_in_pty(
            str(binary),
            [str(src)],
            b"j",
            cfg=str(cfg),
            cwd=str(repo),
            cols=110,
            rows=30,
            settle=0.8,
            after=0.9,
        )
        text = screen.text()
        if "BlameTester" not in text or "initial blame commit" not in text:
            print(f"git_blame: fail: inline blame text missing\n{text}", file=sys.stderr)
            return 1

        # Verify inline git blame renders in a distinct foreground color from code comments.
        lines = text.splitlines()
        comment_fg = None
        blame_fg = None
        for r, line in enumerate(lines):
            c_idx = line.find("# regular python comment")
            if c_idx >= 0:
                comment_fg = screen.fg[r][c_idx + 2]
            b_idx = line.find("BlameTester")
            if b_idx >= 0:
                blame_fg = screen.fg[r][b_idx]
        if comment_fg is None or blame_fg is None:
            print(f"git_blame: fail: could not sample comment_fg={comment_fg} blame_fg={blame_fg}\n{text}", file=sys.stderr)
            return 1
        if comment_fg == blame_fg:
            print(f"git_blame: fail: blame fg ({blame_fg}) matches comment fg ({comment_fg})", file=sys.stderr)
            return 1

        # Verify inline git blame hides when focus moves to sidebar and returns on editor focus.
        unfocused = run_in_pty(
            str(binary),
            [str(src)],
            b"j",
            phases=[(0.8, b"\x02")],
            cfg=str(cfg),
            cwd=str(repo),
            cols=110,
            rows=30,
            settle=0.6,
            after=0.35,
        ).text()
        if "BlameTester" in unfocused:
            print(f"git_blame: fail: inline blame stayed visible while sidebar focused\n{unfocused}", file=sys.stderr)
            return 1

        refocused = run_in_pty(
            str(binary),
            [str(src)],
            b"j",
            phases=[(0.8, b"\x02"), (0.2, b"\x1b")],
            cfg=str(cfg),
            cwd=str(repo),
            cols=110,
            rows=30,
            settle=0.6,
            after=0.35,
        ).text()
        if "BlameTester" not in refocused:
            print(f"git_blame: fail: inline blame did not reappear after returning to editor\n{refocused}", file=sys.stderr)
            return 1

    print("git_blame: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
