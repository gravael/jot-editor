#!/usr/bin/env python3
"""Probe for GUI deprecation + MessagePack-RPC (--embed stdio, --listen unix & TCP)."""
import os
import select
import socket
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

if sys.platform == "win32":
    print("msgpack_rpc: skip (POSIX probe)")
    sys.exit(2)


# Minimal self-contained MessagePack encoder/decoder (zero external pip deps).
def mp_encode(v):
    if v is None:
        return b"\xc0"
    if isinstance(v, bool):
        return b"\xc3" if v else b"\xc2"
    if isinstance(v, int):
        if 0 <= v <= 0x7F:
            return bytes([v])
        if -32 <= v < 0:
            return struct.pack("b", v)
        if 0 <= v <= 0xFF:
            return b"\xcc" + struct.pack("B", v)
        if 0 <= v <= 0xFFFF:
            return b"\xcd" + struct.pack(">H", v)
        if 0 <= v <= 0xFFFFFFFF:
            return b"\xce" + struct.pack(">I", v)
        if v >= 0:
            return b"\xcf" + struct.pack(">Q", v)
        if -128 <= v:
            return b"\xd0" + struct.pack("b", v)
        if -32768 <= v:
            return b"\xd1" + struct.pack(">h", v)
        if -2147483648 <= v:
            return b"\xd2" + struct.pack(">i", v)
        return b"\xd3" + struct.pack(">q", v)
    if isinstance(v, float):
        return b"\xcb" + struct.pack(">d", v)
    if isinstance(v, str):
        b = v.encode("utf-8")
        n = len(b)
        if n <= 31:
            return bytes([0xA0 | n]) + b
        if n <= 0xFF:
            return b"\xd9" + struct.pack("B", n) + b
        if n <= 0xFFFF:
            return b"\xda" + struct.pack(">H", n) + b
        return b"\xdb" + struct.pack(">I", n) + b
    if isinstance(v, (bytes, bytearray)):
        n = len(v)
        if n <= 0xFF:
            return b"\xc4" + struct.pack("B", n) + bytes(v)
        if n <= 0xFFFF:
            return b"\xc5" + struct.pack(">H", n) + bytes(v)
        return b"\xc6" + struct.pack(">I", n) + bytes(v)
    if isinstance(v, (list, tuple)):
        n = len(v)
        hdr = (
            bytes([0x90 | n])
            if n <= 15
            else (b"\xdc" + struct.pack(">H", n) if n <= 0xFFFF else b"\xdd" + struct.pack(">I", n))
        )
        return hdr + b"".join(mp_encode(x) for x in v)
    if isinstance(v, dict):
        n = len(v)
        hdr = (
            bytes([0x80 | n])
            if n <= 15
            else (b"\xde" + struct.pack(">H", n) if n <= 0xFFFF else b"\xdf" + struct.pack(">I", n))
        )
        return hdr + b"".join(mp_encode(k) + mp_encode(val) for k, val in v.items())
    raise TypeError(f"unsupported type: {type(v)}")


class Incomplete(Exception):
    pass


def mp_decode_one(buf, pos=0):
    n = len(buf)
    if pos >= n:
        raise Incomplete()
    tag = buf[pos]
    pos += 1

    def need(k):
        if n - pos < k:
            raise Incomplete()

    if tag <= 0x7F:
        return tag, pos
    if tag >= 0xE0:
        return tag - 256, pos
    if (tag & 0xF0) == 0x80:
        cnt = tag & 0x0F
        out = {}
        for _ in range(cnt):
            k, pos = mp_decode_one(buf, pos)
            v, pos = mp_decode_one(buf, pos)
            out[k] = v
        return out, pos
    if (tag & 0xF0) == 0x90:
        cnt = tag & 0x0F
        out = []
        for _ in range(cnt):
            x, pos = mp_decode_one(buf, pos)
            out.append(x)
        return out, pos
    if (tag & 0xE0) == 0xA0:
        cnt = tag & 0x1F
        need(cnt)
        return buf[pos : pos + cnt].decode("utf-8", errors="replace"), pos + cnt
    if tag == 0xC0:
        return None, pos
    if tag == 0xC2:
        return False, pos
    if tag == 0xC3:
        return True, pos
    if tag in (0xC4, 0xC5, 0xC6):
        fmt = {0xC4: ("B", 1), 0xC5: (">H", 2), 0xC6: (">I", 4)}[tag]
        need(fmt[1])
        cnt = struct.unpack(fmt[0], buf[pos : pos + fmt[1]])[0]
        pos += fmt[1]
        need(cnt)
        return bytes(buf[pos : pos + cnt]), pos + cnt
    if tag == 0xCA:
        need(4)
        return struct.unpack(">f", buf[pos : pos + 4])[0], pos + 4
    if tag == 0xCB:
        need(8)
        return struct.unpack(">d", buf[pos : pos + 8])[0], pos + 8
    if tag in (0xCC, 0xCD, 0xCE, 0xCF, 0xD0, 0xD1, 0xD2, 0xD3):
        fmt = {
            0xCC: ("B", 1),
            0xCD: (">H", 2),
            0xCE: (">I", 4),
            0xCF: (">Q", 8),
            0xD0: ("b", 1),
            0xD1: (">h", 2),
            0xD2: (">i", 4),
            0xD3: (">q", 8),
        }[tag]
        need(fmt[1])
        return struct.unpack(fmt[0], buf[pos : pos + fmt[1]])[0], pos + fmt[1]
    if tag in (0xD9, 0xDA, 0xDB):
        fmt = {0xD9: ("B", 1), 0xDA: (">H", 2), 0xDB: (">I", 4)}[tag]
        need(fmt[1])
        cnt = struct.unpack(fmt[0], buf[pos : pos + fmt[1]])[0]
        pos += fmt[1]
        need(cnt)
        return buf[pos : pos + cnt].decode("utf-8", errors="replace"), pos + cnt
    if tag in (0xDC, 0xDD):
        fmt = {0xDC: (">H", 2), 0xDD: (">I", 4)}[tag]
        need(fmt[1])
        cnt = struct.unpack(fmt[0], buf[pos : pos + fmt[1]])[0]
        pos += fmt[1]
        out = []
        for _ in range(cnt):
            x, pos = mp_decode_one(buf, pos)
            out.append(x)
        return out, pos
    if tag in (0xDE, 0xDF):
        fmt = {0xDE: (">H", 2), 0xDF: (">I", 4)}[tag]
        need(fmt[1])
        cnt = struct.unpack(fmt[0], buf[pos : pos + fmt[1]])[0]
        pos += fmt[1]
        out = {}
        for _ in range(cnt):
            k, pos = mp_decode_one(buf, pos)
            v, pos = mp_decode_one(buf, pos)
            out[k] = v
        return out, pos
    raise ValueError(f"unsupported msgpack tag 0x{tag:02x}")


class RpcClient:
    def __init__(self, rfd, send_fn):
        self.rfd = rfd
        self.send_fn = send_fn
        self.buf = bytearray()
        self.next_id = 1
        self.notifications = []
        self.requests = []

    def _read_some(self, timeout=3.0):
        r, _, _ = select.select([self.rfd], [], [], timeout)
        if not r:
            raise TimeoutError("RPC read timeout")
        chunk = os.read(self.rfd, 65536)
        if not chunk:
            raise EOFError("RPC EOF")
        self.buf.extend(chunk)

    def next_message(self, timeout=3.0):
        deadline = time.monotonic() + timeout
        while True:
            if self.buf:
                try:
                    msg, consumed = mp_decode_one(self.buf, 0)
                    del self.buf[:consumed]
                    return msg
                except Incomplete:
                    pass
            rem = deadline - time.monotonic()
            if rem <= 0:
                raise TimeoutError("RPC message timeout")
            self._read_some(rem)

    def call(self, method, *params, timeout=4.0):
        mid = self.next_id
        self.next_id += 1
        self.send_fn(mp_encode([0, mid, method, list(params)]))
        deadline = time.monotonic() + timeout
        while True:
            msg = self.next_message(max(0.05, deadline - time.monotonic()))
            if isinstance(msg, list) and len(msg) >= 3 and msg[0] == 2:
                self.notifications.append(msg)
                continue
            if isinstance(msg, list) and len(msg) == 4 and msg[0] == 0:
                self.requests.append(msg)
                continue
            if isinstance(msg, list) and len(msg) == 4 and msg[0] == 1 and msg[1] == mid:
                if msg[2] is not None:
                    raise RuntimeError(f"RPC error on {method}: {msg[2]}")
                return msg[3]

    def wait_notification(self, name, timeout=3.0):
        for i, n in enumerate(self.notifications):
            if n[1] == name:
                return self.notifications.pop(i)
        deadline = time.monotonic() + timeout
        while True:
            msg = self.next_message(max(0.05, deadline - time.monotonic()))
            if isinstance(msg, list) and len(msg) >= 3 and msg[0] == 2:
                if msg[1] == name:
                    return msg
                self.notifications.append(msg)
            elif isinstance(msg, list) and len(msg) == 4 and msg[0] == 0:
                self.requests.append(msg)


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("msgpack_rpc: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-rpc-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()
        f = ws / "demo.py"
        f.write_text("alpha = 1\nbeta = 2\n", encoding="utf-8")

        base_env = os.environ.copy()
        base_env["JOT_CONFIG_HOME"] = str(cfg)
        base_env["JOT_SAFE_MODE"] = "1"

        # 1. Verify --gui is deprecated and disabled by default.
        gui_res = subprocess.run(
            [str(binary), "--gui"],
            capture_output=True, text=True, timeout=5, env=base_env,
        )
        if gui_res.returncode == 0 or "deprecated" not in gui_res.stderr.lower():
            print(f"msgpack_rpc: fail (--gui deprecation): rc={gui_res.returncode} stderr={gui_res.stderr!r}", file=sys.stderr)
            return 1

        # 2. Verify --embed (stdio MessagePack-RPC) + UI attach/redraw + Lua + input + buffers.
        proc = subprocess.Popen(
            [str(binary), "--embed", str(f)],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            cwd=str(ws), env=base_env,
        )
        try:
            cli = RpcClient(proc.stdout.fileno(), lambda b: (proc.stdin.write(b), proc.stdin.flush()))
            assert cli.call("jot_ping") == "pong"
            info = cli.call("jot_get_api_info")
            assert info["protocol"] == "msgpack-rpc"
            assert "jot_ui_attach" in info["methods"]

            # Buffer read/write
            lines = cli.call("jot_buf_get_lines", 0, 0, -1)
            assert lines == ["alpha = 1", "beta = 2"], f"unexpected lines: {lines}"
            assert cli.call("jot_buf_set_lines", 0, 0, 1, ["gamma = 9"]) is True
            assert cli.call("jot_buf_get_lines", 0, 0, -1) == ["gamma = 9", "beta = 2"]

            # UI attach -> redraw notification stream
            assert cli.call("jot_ui_attach", 90, 26, {}) is True
            redraw = cli.wait_notification("redraw", timeout=3.0)
            ev_names = [e[0] for e in redraw[2]]
            for req in ("grid_resize", "default_colors_set", "grid_line", "grid_cursor_goto", "flush"):
                assert req in ev_names, f"missing redraw event {req} in {ev_names}"

            # Input injection
            assert cli.call("jot_input", "o# rpc line<Esc>") > 0
            lines_after = cli.call("jot_buf_get_lines", 0, 0, -1)
            assert "# rpc line" in lines_after, f"jot_input did not insert line: {lines_after}"

            # Lua eval + jot.rpc.* bridge
            lua_res = cli.call("jot_eval_lua", "return { sum = 2 + 3, addr = jot.rpc.address(), n = jot.rpc.clients() }")
            assert lua_res["sum"] == 5 and lua_res["addr"] == "stdio" and lua_res["n"] == 1, f"bad lua_res: {lua_res}"

            cli.call("jot_eval_lua", "jot.rpc.notify('custom_ping', 42, 'ok')")
            custom = cli.wait_notification("custom_ping", timeout=3.0)
            assert custom[2] == [42, "ok"], f"bad custom notification: {custom}"

            # Resize + grid snapshot + telemetry
            assert cli.call("jot_ui_try_resize", 100, 30) is True
            grid = cli.call("jot_ui_get_grid")
            assert grid["width"] == 100 and grid["height"] == 30
            assert any("gamma = 9" in row for row in grid["lines"]), "grid missing buffer text"
            stats = cli.call("jot_get_stats")
            assert stats["rpc_clients"] >= 1 and stats["buffers"] >= 1

            # Clean quit
            cli.call("jot_quit")
            rc = proc.wait(timeout=4)
            assert rc == 0, f"--embed exited with {rc}"
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()

        # 3. Verify --headless --listen <unix-socket>
        sock_path = root / "jot.sock"
        p_unix = subprocess.Popen(
            [str(binary), "--headless", "--listen", str(sock_path), str(f)],
            stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            cwd=str(ws), env=base_env,
        )
        try:
            deadline = time.monotonic() + 4.0
            while not sock_path.exists() and time.monotonic() < deadline:
                time.sleep(0.05)
            assert sock_path.exists(), f"unix socket not created: stderr={p_unix.stderr.read().decode()}"
            s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            s.connect(str(sock_path))
            try:
                ucli = RpcClient(s.fileno(), s.sendall)
                assert ucli.call("jot_ping") == "pong"
                assert ucli.call("jot_get_mode")["mode"] == "n"
                assert ucli.call("jot_set_option", "transparent_background", True) is True
                assert ucli.call("jot_get_option", "transparent_background") == "true"
                ucli.call("jot_quit")
            finally:
                s.close()
            assert p_unix.wait(timeout=4) == 0
            assert not sock_path.exists(), "unix socket was not cleaned up on exit"
        finally:
            if p_unix.poll() is None:
                p_unix.kill()
                p_unix.wait()

        # 4. Verify --headless --listen 127.0.0.1:<port> (TCP)
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as probe_sock:
            probe_sock.bind(("127.0.0.1", 0))
            port = probe_sock.getsockname()[1]
        tcp_addr = f"127.0.0.1:{port}"
        p_tcp = subprocess.Popen(
            [str(binary), "--headless", "--listen", tcp_addr, str(f)],
            stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            cwd=str(ws), env=base_env,
        )
        try:
            s = None
            deadline = time.monotonic() + 4.0
            while time.monotonic() < deadline:
                try:
                    s = socket.create_connection(("127.0.0.1", port), timeout=0.5)
                    break
                except OSError:
                    time.sleep(0.05)
            assert s is not None, "could not connect to TCP msgpack-rpc listener"
            try:
                tcli = RpcClient(s.fileno(), s.sendall)
                assert tcli.call("jot_ping") == "pong"
                tcli.call("jot_quit")
            finally:
                s.close()
            assert p_tcp.wait(timeout=4) == 0
        finally:
            if p_tcp.poll() is None:
                p_tcp.kill()
                p_tcp.wait()

    print("msgpack_rpc: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
