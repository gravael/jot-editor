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
        src = repo / "demo.txt"
        src.write_text("line one\nline two\n", encoding="utf-8")
        subprocess.run(["git", "-C", str(repo), "add", "demo.txt"], check=True)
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

    print("git_blame: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
