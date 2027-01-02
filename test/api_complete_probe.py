#!/usr/bin/env python3
"""End-to-end probe for full MessagePack-RPC v1.1 + Lua API v3.2 completeness."""
import os
import select
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

if sys.platform == "win32":
    print("api_complete: skip (POSIX probe)")
    sys.exit(2)

from msgpack_rpc_probe import RpcClient, mp_decode_one, mp_encode


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("api_complete: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-apicomplete-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()
        f = ws / "sample.py"
        f.write_text("first_line = 1\nsecret_token = 999\nthird_line = 3\n", encoding="utf-8")

        env = os.environ.copy()
        env["JOT_CONFIG_HOME"] = str(cfg)
        env["JOT_SAFE_MODE"] = "1"

        sock_path = root / "peer.sock"
        proc = subprocess.Popen(
            [str(binary), "--embed", "--listen", str(sock_path), str(f)],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            cwd=str(ws), env=env,
        )
        try:
            cli = RpcClient(proc.stdout.fileno(), lambda b: (proc.stdin.write(b), proc.stdin.flush()))

            # 1. API version & atomic batching
            info = cli.call("jot_get_api_info")
            assert info["version"] == "1.1.0", f"bad version: {info}"
            chan_id = info["channel_id"]
            assert chan_id >= 1

            atomic_res = cli.call("jot_call_atomic", [
                ["jot_ping", []],
                ["jot_buf_line_count", [0]],
                ["jot_get_mode", []],
            ])
            assert atomic_res[1] is None, f"atomic error: {atomic_res}"
            assert atomic_res[0][0] == "pong"
            assert atomic_res[0][1] == 3
            assert atomic_res[0][2]["mode"] == "n"

            atomic_err = cli.call("jot_call_atomic", [
                ["jot_ping", []],
                ["no_such_method", []],
            ])
            assert atomic_err[0] == ["pong"] and atomic_err[1][0] == 1, f"expected atomic err at idx 1: {atomic_err}"

            # 2. Client info, channels & pub/sub
            assert cli.call("jot_set_client_info", "test-gui", {"major": 1}, "ui", {}, {}) is True
            cinfo = cli.call("jot_get_chan_info", chan_id)
            assert cinfo["client"]["name"] == "test-gui"
            assert len(cli.call("jot_list_chans")) >= 1

            assert cli.call("jot_subscribe", "build_done") is True
            cli.call("jot_eval_lua", "jot.rpc.publish('build_done', 'ok', 7)")
            ev = cli.wait_notification("build_done", timeout=3.0)
            assert ev[2] == ["ok", 7], f"bad pub/sub event: {ev}"
            assert cli.call("jot_unsubscribe", "build_done") is True

            # 3. Bidirectional server -> client RPC request (jot.rpc.request)
            cli.call(
                "jot_eval_lua",
                f"jot.rpc.request({chan_id}, 'client_add', {{10, 32}}, function(err, res) _G._bi_res = res end)",
            )
            # Server sends [0, mid, "client_add", [10, 32]]
            deadline = time.monotonic() + 3.0
            got_req = None
            for i, req in enumerate(cli.requests):
                if req[2] == "client_add":
                    got_req = cli.requests.pop(i)
                    break
            while got_req is None and time.monotonic() < deadline:
                msg = cli.next_message(max(0.05, deadline - time.monotonic()))
                if isinstance(msg, list) and len(msg) == 4 and msg[0] == 0 and msg[2] == "client_add":
                    got_req = msg
                    break
                if isinstance(msg, list) and len(msg) >= 3 and msg[0] == 2:
                    cli.notifications.append(msg)
            assert got_req is not None, "did not receive server->client RPC request"
            ans = got_req[3][0] + got_req[3][1]
            proc.stdin.write(mp_encode([1, got_req[1], None, ans]))
            proc.stdin.flush()
            assert cli.call("jot_eval_lua", "return _G._bi_res") == 42

            # 4. Rich UI redraw events (ext_hlstate + ext_multigrid + mode_change + set_title + win_float_pos)
            assert cli.call("jot_ui_attach", 96, 26, {"ext_hlstate": True, "ext_multigrid": True}) is True
            redraw = cli.wait_notification("redraw", timeout=3.0)
            ev_names = [e[0] for e in redraw[2]]
            for req in ("mode_info_set", "mouse_on", "grid_resize", "default_colors_set", "set_title", "mode_change", "hl_attr_define", "grid_line", "grid_cursor_goto", "flush"):
                assert req in ev_names, f"missing rich UI event {req} in {ev_names}"
            # Verify ext_hlstate compact grid_line cells ([ch, hl_id] or [ch, hl_id, repeat])
            first_gl = next(e for e in redraw[2] if e[0] == "grid_line")
            first_cell = first_gl[1][2][0]
            assert len(first_cell) in (2, 3) and isinstance(first_cell[1], int), f"expected compact hl_id cell, got {first_cell}"

            # Mode change event on entering insert mode
            cli.notifications.clear()
            cli.call("jot_input", "i")
            rd_ins = cli.wait_notification("redraw", timeout=3.0)
            mc = [e for e in rd_ins[2] if e[0] == "mode_change"]
            assert mc and mc[-1][1][0] == "insert", f"missing insert mode_change: {rd_ins[2]}"
            cli.call("jot_input", "<Esc>")

            # Open perf monitor float -> win_float_pos emitted
            cli.notifications.clear()
            cli.call("jot_command", ":PerfMonitor")
            rd_flt = cli.wait_notification("redraw", timeout=3.0)
            wf = [e for e in rd_flt[2] if e[0] == "win_float_pos"]
            assert wf and len(wf[-1][1][0]) >= 1, f"missing win_float_pos on float open: {rd_flt[2]}"
            cli.call("jot_input", "q")

            # 5. Live buffer streaming (jot_buf_attach / jot_buf_lines_event / changedtick)
            cli.notifications.clear()
            assert cli.call("jot_buf_attach", 0, True) is True
            init_ev = cli.wait_notification("jot_buf_lines_event", timeout=3.0)
            assert init_ev[2][4][0] == "first_line = 1"
            tick0 = cli.call("jot_buf_get_changedtick", 0)
            cli.call("jot_buf_set_lines", 0, 0, 1, ["first_line = 100"])
            upd_ev = cli.wait_notification("jot_buf_lines_event", timeout=3.0)
            assert upd_ev[2][1] > tick0 and upd_ev[2][4][0] == "first_line = 100"
            assert cli.call("jot_buf_detach", 0) is True

            # 6. Direct typed pane/window, buffer CRUD, option, diagnostics & LSP RPC
            new_bid = cli.call("jot_create_buf", True, False)
            assert new_bid >= 2
            assert cli.call("jot_buf_set_option", new_bid, "tab_size", 4) is True
            assert cli.call("jot_buf_get_option", new_bid, "tab_size") == "4"
            wins = cli.call("jot_list_wins")
            assert len(wins) >= 1 and cli.call("jot_get_current_win") == 1
            wcfg = cli.call("jot_win_get_config", 1)
            assert wcfg["width"] > 0 and wcfg["height"] > 0
            assert isinstance(cli.call("jot_get_diagnostics"), list)
            assert isinstance(cli.call("jot_list_lsp_clients"), list)

            # 7. Lua API: Conceal + virt_lines decorations
            cli.call("jot_set_cursor", 1, 0)
            cli.call(
                "jot_eval_lua",
                """
                local b = jot.buffer.current()
                jot.decoration.set(b, { row = 1, col = 1, virt_lines = { "-- VLINE_ONE", "-- VLINE_TWO" } })
                jot.decoration.set(b, { row = 2, col = 1, width = 12, conceal = "*" })
                """,
            )
            grid = cli.call("jot_ui_get_grid")
            joined = "\n".join(grid["lines"])
            assert "-- VLINE_ONE" in joined and "-- VLINE_TWO" in joined, f"virt_lines missing in grid:\n{joined}"
            assert "secret_token" not in joined and "*" in joined, f"conceal did not hide span:\n{joined}"

            # 8. Lua API: Buffer-local keymaps override global only in owning buffer
            cur_b = cli.call("jot_get_current_buf")
            cli.call(
                "jot_eval_lua",
                """
                _G._km_hit = "none"
                jot.keymap.set("n", "Space z", function() _G._km_hit = "global" end, "global z")
                jot.keymap.set("n", "Space z", function() _G._km_hit = "buf_local" end, { desc = "local z", buffer = 0 })
                """,
            )
            cli.call("jot_input", "<Space>z")
            assert cli.call("jot_eval_lua", "return _G._km_hit") == "buf_local"
            cli.call("jot_set_current_buf", new_bid)
            cli.call("jot_input", "<Space>z")
            assert cli.call("jot_eval_lua", "return _G._km_hit") == "global"
            cli.call("jot_set_current_buf", cur_b)

            # 9. Lua API: Outbound jot.rpc.connect() talking to our own Unix socket listener
            assert sock_path.exists(), "listener socket not ready"
            cli.call(
                "jot_eval_lua",
                f"""
                _G._out_pong = nil
                _G._out_cli = jot.rpc.connect({str(sock_path)!r})
                _G._out_cli:request("jot_ping", {{}}, function(err, res)
                  _G._out_pong = res
                end)
                """,
            )
            deadline = time.monotonic() + 3.0
            got_pong = None
            while time.monotonic() < deadline:
                got_pong = cli.call("jot_eval_lua", "return _G._out_pong")
                if got_pong == "pong":
                    break
                time.sleep(0.05)
            assert got_pong == "pong", f"outbound jot.rpc.connect failed: {got_pong!r}"
            cli.call("jot_eval_lua", "_G._out_cli:close()")

            cli.call("jot_quit")
            assert proc.wait(timeout=4) == 0
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()

    print("api_complete: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
