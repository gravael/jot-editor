#!/usr/bin/env python3
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


def run(binary):
    import pty
    from resource_usage_probe import read_until, resize

    caret = re.compile(rb"\x1b\[(\d+);(\d+)H\x1b\[\?25h\x1b\[([26]) q")
    with tempfile.TemporaryDirectory(prefix="jot-caret-") as tmp:
        root = Path(tmp)
        config = root / "config"
        config.mkdir()
        path = root / "caret.txt"
        path.write_text("CARET_PROBE_READY\n")
        env = dict(os.environ, JOT_CONFIG_HOME=str(config), JOT_CACHE_HOME=tmp,
                   XDG_RUNTIME_DIR=tmp, JOT_KITTY_PROTOCOL="1", TERM="xterm-256color")
        master, slave = pty.openpty()
        try:
            resize(slave, 24)
            with subprocess.Popen([binary, str(path)], stdin=slave, stdout=slave,
                                  stderr=slave, cwd=tmp, env=env) as editor:
                try:
                    read_until(master, 8, b"CARET_PROBE_READY")
                    os.write(master, b"\x1b[C")
                    before = caret.findall(read_until(master, 0.5))
                    assert before, "no steady cursor after moving right"
                    idle = read_until(master, 4.3)
                    assert editor.poll() is None, "editor exited during idle check"
                    assert b"\x1b[6n" not in idle, "idle size probe moved and hid the cursor"
                    os.write(master, b"\x1b[C")
                    after = caret.findall(read_until(master, 0.5))
                    assert after, "no steady cursor after idle"
                    row, col, shape = before[-1]
                    assert after[-1] == (row, str(int(col) + 1).encode(), shape), (
                        f"cursor did not advance one cell: {before[-1]!r} -> {after[-1]!r}")
                finally:
                    editor.terminate()
                    try:
                        editor.wait(timeout=2)
                    except subprocess.TimeoutExpired:
                        editor.kill()
        finally:
            os.close(master)
            os.close(slave)


def main():
    root = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root / "build/apps/jot/jot").resolve()
    if not sys.platform.startswith("linux") or not os.access(binary, os.X_OK):
        print("cursor flicker: skip (requires Linux and a built editor)")
        return 2
    try:
        run(str(binary))
    except (AssertionError, OSError) as exc:
        print(f"cursor flicker: fail: {exc}", file=sys.stderr)
        return 1
    print("cursor flicker: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
