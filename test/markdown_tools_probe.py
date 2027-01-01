#!/usr/bin/env python3
"""PTY probe for Markdown Table Formatter & URL Opener (Space c Shift+T / Space c u)."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("markdown_tools: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("markdown_tools: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-mdtools-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        f = ws / "doc.md"
        f.write_text(
            "| name | score |\n"
            "|---|---|\n"
            "| a | 100 |\n"
            "| longer_name | 7 |\n"
            "\n"
            "See https://example.com/docs for details.\n",
            encoding="utf-8",
        )

        # 1. Space c T formats pipe table with aligned columns.
        s_tbl = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b" cT")],
            cfg=str(cfg), cwd=str(ws), cols=90, rows=22, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        for expected in ("| name        | score |", "| ----------- | ----- |", "| a           | 100   |"):
            if expected not in s_tbl:
                print(f"markdown_tools: fail: table missing {expected!r}\n{s_tbl}", file=sys.stderr)
                return 1

        # 2. Space c u on line 6 extracts and opens URL via overridden safe command.
        s_url = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b"6G"), (0.15, b" cu")],
            cfg=str(cfg), cwd=str(ws), cols=90, rows=22, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1", "JOT_OPEN_URL_CMD": "true"},
        ).text()
        if "Opening https://example.com/docs" not in s_url:
            print(f"markdown_tools: fail: OpenUrl did not extract URL\n{s_url}", file=sys.stderr)
            return 1

    print("markdown_tools: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
