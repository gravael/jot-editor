#!/usr/bin/env python3
import errno
import os
import select
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

if not sys.platform.startswith("linux"):
    print("perf: skip (requires Linux /proc)")
    sys.exit(2)

import fcntl
import pty
import termios

from pty_screen import Screen


CLK = os.sysconf("SC_CLK_TCK")


def read_proc(pid):
    proc = Path(f"/proc/{pid}")
    stat = (proc / "stat").read_text().rsplit(")", 1)[1].split()
    cpu_ms = int((int(stat[11]) + int(stat[12])) * 1000 / CLK)
    status = {}
    for line in (proc / "status").read_text().splitlines():
        if ":" in line:
            k, v = line.split(":", 1)
            status[k.strip()] = v.strip()
    maps = (proc / "maps").read_text()
    ts_libs = sorted({line.split()[-1] for line in maps.splitlines() if "tree-sitter" in line})
    return {
        "cpu_ms": cpu_ms,
        "rss_kib": int(status["VmRSS"].split()[0]),
        "threads": int(status["Threads"]),
        "vcs": int(status["voluntary_ctxt_switches"]),
        "ts_libs": ts_libs,
    }


def drain_into(fd, screen, seconds):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        r, _, _ = select.select([fd], [], [], max(0.0, end - time.monotonic()))
        if not r:
            break
        try:
            data = os.read(fd, 65536)
        except OSError as exc:
            if exc.errno == errno.EIO:
                break
            raise
        if not data:
            break
        screen.feed(data)


def launch(binary, args, env, cols=120, rows=36):
    master, slave = pty.openpty()
    fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, 0, 0))
    proc = subprocess.Popen(
        [str(binary), *args],
        stdin=slave,
        stdout=slave,
        stderr=slave,
        env=env,
    )
    os.close(slave)
    return proc, master, Screen(cols, rows)


def check_empty_idle(binary, root):
    cfg = root / "cfg_empty"
    cfg.mkdir()
    env = dict(
        os.environ,
        JOT_CONFIG_HOME=str(cfg),
        JOT_CACHE_HOME=str(cfg),
        JOT_KITTY_PROTOCOL="1",
        TERM="xterm-256color",
    )
    proc, master, screen = launch(binary, [], env)
    try:
        drain_into(master, screen, 0.8)
        before = read_proc(proc.pid)
        drain_into(master, screen, 2.0)
        after = read_proc(proc.pid)
        idle_cpu = after["cpu_ms"] - before["cpu_ms"]
        idle_vcs_rate = (after["vcs"] - before["vcs"]) / 2.0

        # Empty startup must not eagerly dlopen grammar .so files or spawn 8 workers.
        parser_sos = [p for p in after["ts_libs"] if "/parsers/" in p or "tree-sitter-" in p]
        assert len(parser_sos) == 0, f"unexpected eager tree-sitter parsers loaded: {parser_sos}"
        assert before["threads"] <= 4, f"too many startup threads: {before['threads']}"
        assert after["rss_kib"] < 38000, f"empty RSS regression: {after['rss_kib']} KiB"
        assert idle_vcs_rate <= 25.0, f"idle wakeup regression: {idle_vcs_rate:.1f} vcs/s"
        assert idle_cpu <= 100, f"idle CPU regression: {idle_cpu} ms in 2s"
        print(
            f"perf empty: rss={after['rss_kib']}KiB thr={before['threads']}->{after['threads']} "
            f"idle_cpu={idle_cpu}ms idle_vcs={idle_vcs_rate:.1f}/s"
        )
    finally:
        proc.kill()
        proc.wait(timeout=2)
        os.close(master)


def check_cpp_typing_no_backtrack(binary, root):
    cfg = root / "cfg_cpp"
    cfg.mkdir()
    (cfg / "config.lua").write_text("jot.config.set('winbar', 'on')\n", encoding="utf-8")
    src = root / "sample.cpp"
    lines = ["struct Widget {", "  int value = 0;", "};", "int main() {"]
    for idx in range(200):
        lines.append(f"  int var_{idx} = {idx};")
    lines.append("  return 0;")
    lines.append("}")
    src.write_text("\n".join(lines) + "\n", encoding="utf-8")

    env = dict(
        os.environ,
        JOT_CONFIG_HOME=str(cfg),
        JOT_CACHE_HOME=str(cfg),
        JOT_KITTY_PROTOCOL="1",
        JOT_SAFE_MODE="1",
        TERM="xterm-256color",
    )
    proc, master, screen = launch(binary, [str(src)], env)
    try:
        drain_into(master, screen, 0.8)
        os.write(master, b"i")
        drain_into(master, screen, 0.05)
        # Long spaced identifier sequence that used to trigger exponential std::regex
        # backtracking in SymbolIndex::extract_document_symbols during winbar refresh.
        payload = b"alpha beta gamma delta epsilon zeta eta theta iota kappa lambda mu " * 2
        for b in payload:
            os.write(master, bytes([b]))
            drain_into(master, screen, 0.004)
        os.write(master, b"\x03")
        drain_into(master, screen, 0.4)
        text = screen.text()
        assert "alpha beta gamma" in text, f"typed text missing on screen:\n{text}"

        before = read_proc(proc.pid)
        drain_into(master, screen, 1.5)
        after = read_proc(proc.pid)
        post_cpu = after["cpu_ms"] - before["cpu_ms"]
        assert post_cpu <= 200, f"post-typing CPU runaway (regex regression): {post_cpu} ms in 1.5s"
        print(f"perf cpp-type: post_idle_cpu={post_cpu}ms rss={after['rss_kib']}KiB")
    finally:
        proc.kill()
        proc.wait(timeout=2)
        os.close(master)


def check_lazy_lsp_installer(binary, root):
    cfg = root / "cfg_lsp"
    cfg.mkdir()
    marker = root / "lsp_count.txt"
    (cfg / "init.lua").write_text(
        f"""
jot.timer.set_timeout(150, function()
  local before = rawget(jot.lsp, "installer") ~= nil
  local list = jot.lsp.list()
  local after = rawget(jot.lsp, "installer") ~= nil
  local f = assert(io.open({str(marker)!r}, "w"))
  f:write(tostring(before) .. "," .. tostring(after) .. "," .. tostring(#list))
  f:close()
  jot.execute(":q!")
end)
""",
        encoding="utf-8",
    )
    env = dict(
        os.environ,
        JOT_CONFIG_HOME=str(cfg),
        JOT_CACHE_HOME=str(cfg),
        JOT_KITTY_PROTOCOL="1",
        JOT_SAFE_MODE="1",
        TERM="xterm-256color",
    )
    proc, master, screen = launch(binary, [], env)
    try:
        drain_into(master, screen, 3.0)
        rc = proc.wait(timeout=3)
        assert rc == 0, f"editor exited with {rc}"
        assert marker.is_file(), "lazy lsp marker was not written"
        before, after, count = marker.read_text().strip().split(",")
        assert before == "false", f"lsp installer loaded eagerly at boot: {before}"
        assert after == "true", f"lsp installer failed to lazy-load: {after}"
        assert int(count) > 20, f"unexpected lsp catalog size: {count}"
        print(f"perf lazy-lsp: before={before} after={after} servers={count}")
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait(timeout=2)
        os.close(master)


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not os.access(binary, os.X_OK):
        print("perf: skip (requires a built editor)")
        return 2
    try:
        with tempfile.TemporaryDirectory(prefix="jot-perf-probe-") as tmp:
            tmp_path = Path(tmp)
            check_empty_idle(binary, tmp_path)
            check_cpp_typing_no_backtrack(binary, tmp_path)
            check_lazy_lsp_installer(binary, tmp_path)
    except (AssertionError, OSError, subprocess.TimeoutExpired) as exc:
        print(f"perf: fail: {exc}", file=sys.stderr)
        return 1
    print("perf: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
