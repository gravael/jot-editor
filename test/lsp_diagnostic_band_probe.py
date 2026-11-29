#!/usr/bin/env python3
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


def fake_clangd():
    def send(**fields):
        payload = json.dumps(dict(jsonrpc="2.0", **fields)).encode()
        sys.stdout.buffer.write(f"Content-Length: {len(payload)}\r\n\r\n".encode() + payload)
        sys.stdout.buffer.flush()

    def diagnostic(start, end, end_col, message):
        return {"range": {"start": {"line": start, "character": 0},
                          "end": {"line": end, "character": end_col}},
                "severity": 2, "message": message}

    stream = sys.stdin.buffer
    while True:
        headers = {}
        for line in stream:
            if not line.strip():
                break
            key, value = line.split(b":", 1)
            headers[key.lower()] = value.strip()
        if not headers:
            return
        msg = json.loads(stream.read(int(headers[b"content-length"])))
        method = msg.get("method")
        if method == "initialize":
            send(id=msg["id"], result={"capabilities": {"textDocumentSync": 1}})
        elif method == "textDocument/didOpen":
            doc = msg["params"]["textDocument"]
            send(method="textDocument/publishDiagnostics", params={"uri": doc["uri"],
                 "diagnostics": [diagnostic(0, 1, 0, "exclusive endpoint"),
                                 diagnostic(3, 4, 1, "covered endpoint"),
                                 diagnostic(6, 6, 0, "point warning")]})
        elif method == "exit":
            return
        elif "id" in msg:
            send(id=msg["id"], result=None)


def check_frame(frame):
    rows = {}
    parts = re.split(rb"\x1b\[(\d+);1H", frame)
    for row, data in zip(parts[1::2], parts[2::2]):
        rows[int(row)] = data
    text = {row: re.sub(rb"\x1b\[[0-9;:]*m", b"", data) for row, data in rows.items()}
    first = next((row for row, data in text.items() if b"probe_first" in data), None)
    if first is None or not all(first + offset in rows for offset in range(7)):
        return False
    warn_bg = b"\x1b[48;2;58;53;28m"
    if not all(warn_bg in rows[first + offset] for offset in (0, 3, 4, 6)):
        return False
    assert warn_bg not in rows[first + 1], "warning band spilled onto the empty endpoint row"
    assert warn_bg not in rows[first + 2], "warning band painted an unrelated row"
    return True


def run(binary):
    import fcntl
    import pty
    import select
    import struct
    import termios
    import time

    with tempfile.TemporaryDirectory(prefix="jot-diagnostic-band-") as tmp:
        root = Path(tmp)
        config = root / "config"
        config.mkdir()
        bin_dir = root / "bin"
        bin_dir.mkdir()
        clangd = bin_dir / "clangd"
        clangd.write_text('#!/bin/sh\nexec "$JOT_PROBE_PYTHON" "$JOT_PROBE_SCRIPT" --server\n')
        clangd.chmod(0o755)
        (root / "compile_flags.txt").write_text("-std=c++17\n")
        source = root / "probe.cpp"
        source.write_text("int probe_first;\n\nint clean;\nint probe_multi;\n"
                          "int probe_end;\n\nint probe_point;\n")
        env = dict(os.environ, JOT_CONFIG_HOME=str(config), JOT_CACHE_HOME=tmp,
                   XDG_DATA_HOME=str(root / "data"), XDG_RUNTIME_DIR=tmp,
                   JOT_KITTY_PROTOCOL="1", TERM="xterm-256color",
                   COLORTERM="truecolor", JOT_SAFE_MODE="0",
                   JOT_RENDER_CAPTURE=str(root / "capture.log"), JOT_RENDER_CAPTURE_RAW="1",
                   JOT_PROBE_PYTHON=sys.executable, JOT_PROBE_SCRIPT=str(Path(__file__).resolve()),
                   PATH=str(bin_dir) + os.pathsep + os.environ.get("PATH", ""))
        master, slave = pty.openpty()
        try:
            fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", 24, 100, 0, 0))
            with subprocess.Popen([binary, str(source)], cwd=root, env=env,
                                  stdin=slave, stdout=slave, stderr=slave) as editor:
                os.close(slave)
                slave = None
                pending = b""
                try:
                    deadline = time.monotonic() + 8
                    while editor.poll() is None and time.monotonic() < deadline:
                        if not select.select([master], [], [], 0.1)[0]:
                            continue
                        data = os.read(master, 65536)
                        if not data:
                            break
                        *frames, pending = (pending + data).split(b"\x1b[?2026l")
                        if any(check_frame(frame) for frame in frames):
                            return
                    raise AssertionError("no terminal frame showed all expected warning bands")
                finally:
                    if editor.poll() is None:
                        editor.terminate()
                        try:
                            editor.wait(timeout=2)
                        except subprocess.TimeoutExpired:
                            editor.kill()
        finally:
            os.close(master)
            if slave is not None:
                os.close(slave)


def main():
    root = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root / "build/apps/jot/jot").resolve()
    if os.name != "posix" or not os.access(binary, os.X_OK):
        print("lsp diagnostic band: skip (requires a POSIX PTY and built editor)")
        return 2
    try:
        run(str(binary))
    except (AssertionError, OSError) as exc:
        print(f"lsp diagnostic band: fail: {exc}", file=sys.stderr)
        return 1
    print("lsp diagnostic band: pass")
    return 0


if __name__ == "__main__":
    if sys.argv[1:] == ["--server"]:
        fake_clangd()
    else:
        sys.exit(main())
