#!/usr/bin/env python3
"""PTY probe for Encoding & Line Transforms (:Base64Encode/Decode, :UrlEncode, :ReverseLines, :NumberLines)."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("encode_tools: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("encode_tools: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-enc-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        f1 = ws / "b64.txt"
        f1.write_text("hello world\n", encoding="utf-8")

        # 1. :Base64Encode -> aGVsbG8gd29ybGQ=
        s_enc = run_in_pty(
            str(binary), [str(f1)], b"",
            phases=[(0.0, b":Base64Encode\r")],
            cfg=str(cfg), cwd=str(ws), cols=90, rows=20, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if "aGVsbG8gd29ybGQ=" not in s_enc:
            print(f"encode_tools: fail: Base64Encode wrong\n{s_enc}", file=sys.stderr)
            return 1

        # 2. :Base64Encode then :Base64Decode round-trips back to 'hello world'.
        s_dec = run_in_pty(
            str(binary), [str(f1)], b"",
            phases=[(0.0, b":Base64Encode\r"), (0.2, b":Base64Decode\r")],
            cfg=str(cfg), cwd=str(ws), cols=90, rows=20, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if "hello world" not in s_dec:
            print(f"encode_tools: fail: Base64Decode round-trip failed\n{s_dec}", file=sys.stderr)
            return 1

        # 3. :ReverseLines + :NumberLines on multi-line file.
        f2 = ws / "lines.txt"
        f2.write_text("first\nsecond\nthird\n", encoding="utf-8")
        s_rev = run_in_pty(
            str(binary), [str(f2)], b"",
            phases=[(0.0, b":ReverseLines\r"), (0.2, b":NumberLines\r")],
            cfg=str(cfg), cwd=str(ws), cols=90, rows=20, settle=0.6, after=0.3,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        if "1. third" not in s_rev or "2. second" not in s_rev or "3. first" not in s_rev:
            print(f"encode_tools: fail: ReverseLines/NumberLines wrong\n{s_rev}", file=sys.stderr)
            return 1

    print("encode_tools: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
