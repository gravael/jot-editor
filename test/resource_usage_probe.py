#!/usr/bin/env python3
import argparse
import errno
import os
from pathlib import Path
import select
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import time

if not sys.platform.startswith("linux"):
    print("resource usage: skip (requires Linux)")
    sys.exit(2)

import fcntl
import pty
import termios


def resize(fd, rows):
    fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", rows, 100, 0, 0))


def read_until(fd, seconds, marker=None):
    deadline = time.monotonic() + seconds
    output = bytearray()
    while time.monotonic() < deadline:
        if select.select([fd], [], [], max(0, deadline - time.monotonic()))[0]:
            try:
                data = os.read(fd, 65536)
            except OSError as exc:
                if exc.errno != errno.EIO:
                    raise
                break
            if not data:
                break
            output.extend(data)
            if marker is not None and marker in output:
                return
    if marker is not None:
        raise AssertionError(f"missing terminal output {marker!r}: {output[-1400:]!r}")
    return output


def metrics(pid):
    proc = Path(f"/proc/{pid}")
    stat = (proc / "stat").read_text().rsplit(")", 1)[1].split()
    status = dict(line.split(":", 1) for line in (proc / "status").read_text().splitlines())
    return int(stat[11]) + int(stat[12]), int(status["VmHWM"].split()[0])


def run(binary, idle_seconds, trace):
    with tempfile.TemporaryDirectory(prefix="jot-resource-") as tmp:
        root = Path(tmp)
        config = root / "config"
        config.mkdir()
        (config / "init.lua").write_text(r'''
jot.timer.set_interval(25, function()
  local trigger = io.open("save.trigger")
  if trigger then
    trigger:close()
    os.remove("save.trigger")
    local start = os.clock()
    for _ = 1, 12 do jot.execute(":w") end
    local result = assert(io.open("save.cpu", "w"))
    result:write(os.clock() - start)
    result:close()
  end
  local quit = io.open("quit.trigger")
  if quit then
    quit:close()
    jot.execute(":q!")
  end
end)
''', encoding="utf-8")
        path = root / "resource.txt"
        lines = [b"RESOURCE_READY", *[b"ordinary text row"] * 27, b"UNSIGNALED_RESIZE",
                 *[b"ordinary text row"] * 12, b"SIGNALED_RESIZE"]
        lines.extend([b"0123456789abcdef" * 58] * 9900)
        original = b"\n".join(lines)
        path.write_bytes(original)
        path.chmod(0o640)
        env = dict(os.environ, JOT_CONFIG_HOME=str(config), JOT_CACHE_HOME=tmp,
                   JOT_KITTY_PROTOCOL="1", XDG_RUNTIME_DIR=tmp, TERM="xterm-256color")
        log = root / "ioctl.log"
        command = [binary, str(path)]
        if trace:
            command = ["strace", "-o", str(log), "-e", "trace=ioctl", *command]
        master, slave = pty.openpty()
        try:
            resize(slave, 20)
            with subprocess.Popen(command, stdin=slave, stdout=slave, stderr=slave,
                                  cwd=tmp, env=env) as editor:
                os.close(slave)
                slave = None
                pid = editor.pid
                try:
                    read_until(master, 10, b"RESOURCE_READY")
                    if trace:
                        children = Path(f"/proc/{pid}/task/{pid}/children").read_text().split()
                        pid = int(children[0])
                    read_until(master, 1)
                    ticks_before, _ = metrics(pid)
                    if trace:
                        ioctl_before = log.read_text().count("TIOCGWINSZ")
                    read_until(master, idle_seconds)
                    ticks_after, memory_before = metrics(pid)
                    if trace:
                        count = log.read_text().count("TIOCGWINSZ") - ioctl_before
                        print(f"idle TIOCGWINSZ: {count} calls in {idle_seconds:g}s")

                    resize(master, 36)
                    read_until(master, 2, b"UNSIGNALED_RESIZE")
                    resize(master, 50)
                    os.kill(pid, signal.SIGWINCH)
                    read_until(master, 2, b"SIGNALED_RESIZE")
                    (root / "save.trigger").touch()
                    save_output = read_until(master, 2)
                    _, memory_after = metrics(pid)
                    saved = path.read_bytes()
                    assert saved == original + b"\n", (f"unexpected save ({len(saved)} bytes, "
                                                         f"expected {len(original) + 1}): {save_output[-1800:]!r}")
                    assert path.stat().st_mode & 0o777 == 0o640, "save changed file mode"
                    assert not Path(str(path) + ".jot-saving").exists(), "save left a temporary file"
                    save_cpu_ms = 1000 * float((root / "save.cpu").read_text())
                    print(f"12 saves: {save_cpu_ms:.1f} ms CPU")
                    print(f"idle CPU: {1000 * (ticks_after - ticks_before) / os.sysconf('SC_CLK_TCK'):g} ms "
                          f"in {idle_seconds:g}s; peak RSS before/after save: "
                          f"{memory_before}/{memory_after} KiB")
                    (root / "quit.trigger").touch()
                    read_until(master, 4)
                    assert editor.wait(timeout=2) == 0, "editor failed to quit"
                finally:
                    if editor.poll() is None:
                        try:
                            os.kill(pid, signal.SIGKILL)
                        except ProcessLookupError:
                            pass
                        if trace:
                            editor.kill()
        finally:
            os.close(master)
            if slave is not None:
                os.close(slave)


def main():
    parser = argparse.ArgumentParser()
    root = Path(__file__).resolve().parent.parent
    parser.add_argument("binary", nargs="?", type=Path, default=root / "build/apps/jot/jot")
    parser.add_argument("--idle", type=float, default=3)
    parser.add_argument("--trace", action="store_true")
    args = parser.parse_args()
    if not os.access(args.binary, os.X_OK):
        print("resource usage: skip (requires a built editor)")
        return 2
    if args.trace and not shutil.which("strace"):
        print("resource usage: skip (strace not found)")
        return 2
    try:
        run(str(args.binary.resolve()), args.idle, args.trace)
    except (AssertionError, OSError, subprocess.TimeoutExpired) as exc:
        print(f"resource usage: fail: {exc}", file=sys.stderr)
        return 1
    print("resource usage: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
