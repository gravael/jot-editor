#!/usr/bin/env python3
"""PTY probe for Whole-Word Rename in Buffer (Space s Shift+R / :RenameWord)."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("word_replace: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("word_replace: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-wordrep-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        f = ws / "code.py"
        f.write_text("foo = 1\nfoobar = foo + 2\nreturn foo\n", encoding="utf-8")

        # Space s R opens Rename Word prompt, Ctrl+U clears prefill, type 'bar' + Enter.
        # Must rename whole-word 'foo' (3 matches) WITHOUT touching 'foobar'!
        s = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" sR"), (0.2, b"\x15bar\r")],
            cfg=str(cfg), cwd=str(ws), cols=90, rows=20, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if "bar = 1" not in s or "foobar = bar + 2" not in s or "return bar" not in s:
            print(f"word_replace: fail: whole-word rename wrong\n{s}", file=sys.stderr)
            return 1

    print("word_replace: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
