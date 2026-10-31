#!/usr/bin/env python3
"""Discord presence leaves with the editor, even when a job outlives it.

The bug this pins down: the IPC socket was inheritable, so a detached compile
job kept the connection open after jot exited and Discord went on showing the
presence. The job here is a compile command that stays alive (`sleep 60`), which
is what the editor deliberately allows. The probe boots the real binary in a
pty against a fake Discord and asserts:

  - jot exits cleanly,
  - the clear frame reaches Discord before the connection ends,
  - the connection itself closes while the job is still running,
  - the surviving job holds no socket descriptor.

Exit 0 pass, 1 fail, 2 skip (no binary).

Usage: test/discord_shutdown_probe.py [path-to-jot-binary]
"""

import fcntl
import json
import os
import pty
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import termios
import threading
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BIN = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "build", "apps", "jot", "jot")
FAKE = os.path.join(ROOT, "test", "discord_fake_server.py")


def read_entries(path):
    try:
        with open(path, encoding="utf-8") as handle:
            return [json.loads(line) for line in handle if line.strip()]
    except FileNotFoundError:
        return []


def wait_for(path, seconds):
    deadline = time.time() + seconds
    while time.time() < deadline:
        if os.path.exists(path):
            return True
        time.sleep(0.05)
    return False


def drain(fd):
    # A TUI writes a lot; a pty nobody reads fills up and blocks the editor
    # before it can reach its own quit timer.
    try:
        while os.read(fd, 65536):
            pass
    except OSError:
        pass


def fail(message):
    print(f"discord shutdown: FAIL - {message}", file=sys.stderr)
    sys.exit(1)


def main():
    if not os.access(BIN, os.X_OK):
        print(f"discord shutdown: skip - binary not found: {BIN}")
        return 2

    work = tempfile.mkdtemp(prefix="jot_discord_shutdown_")
    runtime = os.path.join(work, "runtime")
    home = os.path.join(work, "home")
    project = os.path.join(work, "project")
    for directory in (runtime, home, os.path.join(home, "configs"), project):
        os.makedirs(directory, exist_ok=True)

    frames = os.path.join(work, "frames.jsonl")
    pid_file = os.path.join(work, "job.pid")
    endpoint = os.path.join(runtime, "discord-ipc-0")
    server = None
    editor = None
    job_pid = 0
    try:
        with open(os.path.join(home, "init.lua"), "w", encoding="utf-8") as handle:
            handle.write(
                "jot.timer.set_timeout(1500, function()\n"
                f'  jot.execute(":compile echo $$ > {pid_file}; sleep 60")\n'
                "end)\n"
                "jot.timer.set_timeout(4500, function() jot.execute(':q') end)\n"
            )

        server = subprocess.Popen(
            [sys.executable, FAKE, endpoint, frames],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.PIPE,
        )
        if not wait_for(endpoint, 5):
            fail("the fake Discord never bound its socket")

        env = dict(os.environ)
        env.update(
            {
                "XDG_RUNTIME_DIR": runtime,
                "JOT_CONFIG_HOME": home,
                "JOT_CACHE_HOME": home,
                "JOT_KITTY_PROTOCOL": "1",
                "TERM": "xterm-256color",
            }
        )
        master, slave = pty.openpty()
        fcntl.ioctl(master, termios.TIOCSWINSZ, struct.pack("HHHH", 40, 120, 0, 0))
        editor = subprocess.Popen(
            [BIN, project],
            stdin=slave,
            stdout=slave,
            stderr=slave,
            env=env,
            close_fds=True,
        )
        os.close(slave)
        threading.Thread(target=drain, args=(master,), daemon=True).start()

        deadline = time.time() + 15
        while editor.poll() is None and time.time() < deadline:
            time.sleep(0.05)
        if editor.poll() is None:
            fail("jot did not quit within 15s")
        if editor.returncode != 0:
            fail(f"jot exited with {editor.returncode}")

        # Discord has to see the clear frame and then the end of the session.
        # The close is compared to the clear, not to the process exit time:
        # teardown saves state and stops language servers after the presence is
        # already down, and that tail can take a moment.
        deadline = time.time() + 3
        closed = []
        cleared = []
        while time.time() < deadline:
            entries = read_entries(frames)
            cleared = [
                e
                for e in entries
                if e.get("opcode") == 1
                and "SET_ACTIVITY" in e.get("body", "")
                and '"activity"' not in e.get("body", "")
            ]
            if cleared:
                cleared_at = max(e["at"] for e in cleared)
                closed = [e for e in entries if e.get("closed") and e["at"] >= cleared_at]
            if closed:
                break
            time.sleep(0.05)
        if not cleared:
            fail("Discord never received the clear frame on shutdown")
        if not closed:
            fail("the IPC connection stayed open after jot exited")

        # The job is the point: it outlives the editor, and still the presence
        # is gone. Reading the pid also proves the job actually started.
        if not wait_for(pid_file, 2):
            fail("the compile job never started")
        with open(pid_file, encoding="utf-8") as handle:
            job_pid = int(handle.read().strip())
        try:
            os.kill(job_pid, 0)
        except OSError:
            fail("the compile job did not outlive the editor, so the case was not covered")

        fd_dir = f"/proc/{job_pid}/fd"
        if os.path.isdir(fd_dir):
            leaked = []
            for name in os.listdir(fd_dir):
                try:
                    target = os.readlink(os.path.join(fd_dir, name))
                except OSError:
                    continue
                if "socket:" in target:
                    leaked.append(target)
            if leaked:
                fail(f"the surviving job holds {len(leaked)} socket descriptor(s)")

        print("discord shutdown: PASS - clear frame sent, connection closed, job survived")
        return 0
    finally:
        if job_pid > 0:
            try:
                os.killpg(job_pid, signal.SIGKILL)
            except OSError:
                pass
        if editor is not None and editor.poll() is None:
            editor.kill()
        if server is not None:
            server.terminate()
            try:
                server.wait(timeout=3)
            except subprocess.TimeoutExpired:
                server.kill()
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
