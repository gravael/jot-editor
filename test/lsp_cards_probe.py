#!/usr/bin/env python3
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time


SIGNATURE = "probeCall(int deliberately_long_first_argument, int target)"


def serve():
    stream = sys.stdin.buffer
    for header in stream:
        size = int(header.split(b":", 1)[1])
        while stream.readline().strip():
            pass
        message = json.loads(stream.read(size))
        method = message["method"]
        if method == "textDocument/didOpen":
            Path("server-ready").touch()
        if method == "exit":
            return
        if "id" not in message:
            continue
        result = None
        if method == "initialize":
            result = {"capabilities": {"textDocumentSync": 1,
                      "hoverProvider": True,
                      "completionProvider": {},
                      "signatureHelpProvider": {"triggerCharacters": ["("]}}}
        elif method == "textDocument/completion":
            result = [{"label": "probeCall", "kind": 3, "detail": "int",
                       "documentation": "Completion note"},
                      {"label": "probeOther", "kind": 6}]
        elif method == "textDocument/signatureHelp":
            result = {"signatures": [{"label": SIGNATURE, "parameters": [
                      {"label": "int deliberately_long_first_argument"}, {"label": "int target"}]}],
                      "activeParameter": 1}
        elif method == "textDocument/hover":
            result = {"contents": {"kind": "markdown", "value": "```cpp\nint hover_probe;\n```"}}
        payload = json.dumps({"jsonrpc": "2.0", "id": message["id"], "result": result}).encode()
        sys.stdout.buffer.write(f"Content-Length: {len(payload)}\r\n\r\n".encode() + payload)
        sys.stdout.buffer.flush()


def run(binary):
    import fcntl
    import pty
    import struct
    import termios
    from resource_usage_probe import read_until

    with tempfile.TemporaryDirectory(prefix="jot-lsp-cards-") as tmp:
        root = Path(tmp)
        (root / "config").mkdir()
        (root / "config" / "init.lua").write_text("jot.lsp.hover_ui(function() return false end)\n")
        clangd = root / "clangd"
        clangd.write_text('#!/bin/sh\nexec "$PROBE_PYTHON" "$PROBE_SCRIPT" --server\n')
        clangd.chmod(0o755)
        (root / "compile_flags.txt").write_text("-std=c++17\n")
        (root / "probe.cpp").write_text("\n")
        env = dict(os.environ, JOT_CONFIG_HOME=str(root / "config"), JOT_CACHE_HOME=tmp,
                   XDG_DATA_HOME=str(root / "data"), XDG_RUNTIME_DIR=tmp,
                   JOT_KITTY_PROTOCOL="1", TERM="xterm-256color", COLORTERM="truecolor",
                   PROBE_PYTHON=sys.executable, PROBE_SCRIPT=str(Path(__file__).resolve()),
                   PATH=tmp + os.pathsep + os.environ.get("PATH", ""))
        master, slave = pty.openpty()
        try:
            fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", 16, 44, 0, 0))
            with subprocess.Popen([binary, "probe.cpp"], cwd=root, env=env,
                                  stdin=slave, stdout=slave, stderr=slave) as editor:
                try:
                    deadline = time.monotonic() + 8
                    while not (root / "server-ready").exists() and time.monotonic() < deadline:
                        read_until(master, 0.1)
                    assert (root / "server-ready").exists(), "fake server did not attach"
                    read_until(master, 0.25)
                    os.write(master, b"ipro")
                    completion = read_until(master, 3)
                    text = re.sub(rb"\x1b\[[0-9;:]*m", b"", completion)
                    assert any((">" + icon + " probeCall").encode() in text
                               for icon in ("[F]", "󰊕")), "no marked completion row"
                    assert b"probeOther" in text and b"Completion note" in text, "missing list or docs"
                    os.write(master, b"\x1b")
                    read_until(master, 0.25)
                    os.write(master, b"abeCall(")
                    signature = read_until(master, 3)
                    text = re.sub(rb"\x1b\[[0-9;:]*m", b"", signature)
                    assert "…int target".encode() in text, "active argument clipped in narrow card"
                    assert re.search(rb"\x1b\[48;2;[0-9;]+m(?:\x1b\[[0-9;:]*m)*int target", signature), (
                        "active argument missing styled background")
                    os.write(master, b"\x1b")
                    read_until(master, 0.25)
                    os.write(master, b"\x1bp:hover\r")
                    hover = read_until(master, 3)
                    text = re.sub(rb"\x1b\[[0-9;:]*m", b"", hover)
                    assert b"int hover_probe;" in text, "missing hover fallback content"
                    assert b"```cpp" not in text, "hover fallback exposed the markdown fence"
                finally:
                    editor.terminate()
                    try:
                        editor.wait(timeout=2)
                    except subprocess.TimeoutExpired:
                        editor.kill()
        finally:
            os.close(master)
            os.close(slave)


if __name__ == "__main__":
    if sys.argv[1:] == ["--server"]:
        serve()
        sys.exit(0)
    project = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else project / "build/apps/jot/jot").resolve()
    if not sys.platform.startswith("linux") or not os.access(binary, os.X_OK):
        print("LSP cards: skip (requires Linux and a built editor)")
        sys.exit(2)
    try:
        run(str(binary))
    except (AssertionError, OSError) as exc:
        print(f"LSP cards: fail: {exc}", file=sys.stderr)
        sys.exit(1)
    print("LSP cards: pass")
