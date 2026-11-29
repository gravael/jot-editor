#!/usr/bin/env python3
"""Check Lua async workflows against the real editor in a PTY."""

import errno
import os
from pathlib import Path
import select
import struct
import subprocess
import sys
import tempfile
import time

if os.name != "posix":
    print("lua async: skip (requires a POSIX PTY)")
    sys.exit(2)

import fcntl
import pty
import termios


INIT = r'''
local async = require("jot.lib.async")
assert(jot.lib.async == async)

local immediate = async.run(function()
  for _ = 1, 5000 do
    local a, b, c = async.await(function(resolve)
      resolve(nil, "first", nil)
      resolve("ignored")
    end)
    assert(a == nil and b == "first" and c == nil)
  end
  return nil, "done", nil
end, function(ok, ...)
  assert(ok and select("#", ...) == 3 and select(2, ...) == "done")
end)
assert(immediate:status() == "done" and not immediate:cancel())

local fail = async.run(function()
  async.await(function() error("registration failed") end)
end, function(ok, err)
  assert(not ok and tostring(err):find("registration failed", 1, true))
end)
assert(fail:status() == "failed")
assert(not pcall(async.sleep, 0))

local resolve_late, cleaned
local waiting = async.run(function()
  async.await(function(resolve)
    resolve_late = resolve
    return function() cleaned = true end
  end)
  error("cancelled workflow resumed")
end, function() error("cancelled workflow completed") end)
assert(waiting:status() == "waiting" and waiting:cancel())
assert(waiting:status() == "cancelled" and cleaned and not waiting:cancel())
resolve_late("ignored")

jot.timer.set_timeout(100, function()
  local heartbeat = false
  local cancelled = async.run(function()
    async.sleep(10)
    error("cancelled timer resumed")
  end)
  assert(cancelled:cancel())
  local task = async.run(function()
    jot.timer.set_timeout(30, function() heartbeat = true end)
    local result = async.capture("sleep 0.2; printf 'job output'; exit 7", jot.workspace.path())
    assert(heartbeat and result.output == "job output")
    assert(not result.ok and result.exit_code == 7)
    async.sleep(0)
    return "ASYNC_PROBE_PASS"
  end, function(ok, result)
    jot.buffer.set_text(ok and result or ("ASYNC_PROBE_FAIL: " .. tostring(result)))
    jot.editor.request_redraw()
  end)
  assert(task:status() == "waiting")
end)
'''


def main():
    root = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root / "build/apps/jot/jot").resolve()
    if not os.access(binary, os.X_OK):
        print(f"lua async: skip (binary not found: {binary})")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot_lua_async_") as tmp:
        home = Path(tmp) / "config"
        home.mkdir()
        (home / "init.lua").write_text(INIT, encoding="utf-8")
        file = Path(tmp) / "probe.txt"
        file.write_text("ready\n", encoding="utf-8")
        env = dict(os.environ, JOT_CONFIG_HOME=str(home), JOT_CACHE_HOME=tmp,
                   JOT_KITTY_PROTOCOL="1", XDG_RUNTIME_DIR=tmp, TERM="xterm-256color")
        master, slave = pty.openpty()
        fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", 30, 100, 0, 0))
        output = bytearray()
        try:
            with subprocess.Popen([binary, file], stdin=slave, stdout=slave, stderr=slave,
                                  cwd=tmp, env=env) as editor:
                os.close(slave)
                slave = None
                try:
                    deadline = time.monotonic() + 10
                    while time.monotonic() < deadline:
                        if not select.select([master], [], [], 0.1)[0]:
                            continue
                        try:
                            data = os.read(master, 65536)
                        except OSError as exc:
                            if exc.errno != errno.EIO:
                                raise
                            break
                        output.extend(data)
                        if b"ASYNC_PROBE_FAIL" in output or not data:
                            break
                        if b"ASYNC_PROBE_PASS" in output:
                            print("lua async: pass")
                            return 0
                finally:
                    if editor.poll() is None:
                        editor.kill()
        finally:
            os.close(master)
            if slave is not None:
                os.close(slave)
    print(f"lua async: fail\n{bytes(output[-5000:])!r}", file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(main())
