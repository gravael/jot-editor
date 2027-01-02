#!/usr/bin/env python3
"""End-to-end probe for strict 100% Lua API 3.3.0 & MessagePack-RPC 1.2.0:
  1. Buffer-local user commands (jot.command with {buffer=...}, remove, list)
  2. Operator-pending (`o`-mode) textobject & single-key motion hooks
  3. Lua foldexpr (Vim-style level strings + fast range-table form)
  4. Incremental line-diff ranges in jot_buf_lines_event
  5. Externalized UI events (ext_cmdline, ext_messages, ext_tabline, ext_popupmenu)
  6. Neovim `nvim_*` RPC compatibility shim (Neovide / msgpack-rpc clients)

Exit codes: 0 pass, 1 fail, 2 skip.
"""

from pathlib import Path
import os
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from msgpack_rpc_probe import RpcClient, mp_encode  # noqa: E402


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("api_100: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-api100-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()
        sample = ws / "sample.txt"
        sample.write_text("alpha\nbeta\ngamma\ndelta\nepsilon\nzeta\n", encoding="utf-8")

        env = os.environ.copy()
        env["XDG_CONFIG_HOME"] = str(cfg)
        env["XDG_STATE_HOME"] = str(root / "state")
        env["XDG_CACHE_HOME"] = str(root / "cache")
        env["JOT_HOME"] = str(cfg / "jot")
        env["JOT_NO_DISCORD"] = "1"
        env["JOT_NO_SESSION"] = "1"

        proc = subprocess.Popen(
            [str(binary), "--embed", str(sample)],
            cwd=str(ws),
            env=env,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        try:
            cli = RpcClient(proc.stdout.fileno(), lambda d: (proc.stdin.write(d), proc.stdin.flush()))

            # 0. API versions
            api_ver = cli.call("jot_eval_lua", "return jot.api_version")
            assert api_ver == "3.3.0", f"expected Lua API 3.3.0, got {api_ver}"
            rpc_info = cli.call("jot_get_api_info")
            assert rpc_info["version"] == "1.2.0" and rpc_info["nvim_compat"] is True, rpc_info
            for ev in ("cmdline_show", "cmdline_hide", "popupmenu_show", "popupmenu_select", "popupmenu_hide", "msg_show", "msg_clear", "tabline_update"):
                assert ev in rpc_info["ui_events"], f"missing ui_event {ev}"

            # 1. Buffer-local user commands
            b1 = cli.call("jot_get_current_buf")
            b2 = cli.call("jot_create_buf", ["buf2 line"])
            cli.call("jot_set_current_buf", b1)
            cli.call(
                "jot_eval_lua",
                """
                _G._cmd_hits = {}
                jot.command("PingCmd", function(arg) table.insert(_G._cmd_hits, "global:" .. (arg or "")) end, "Global ping")
                jot.command("PingCmd", function(arg) table.insert(_G._cmd_hits, "buf1:" .. (arg or "")) end, { desc = "Buf1 ping", buffer = true })
                """,
            )
            cli.call("jot_command", ":PingCmd hi")
            cli.call("jot_set_current_buf", b2)
            cli.call("jot_command", ":PingCmd there")
            cli.call("jot_set_current_buf", b1)
            cli.call("jot_eval_lua", "jot.command.remove('PingCmd', { buffer = true })")
            cli.call("jot_command", ":PingCmd after")
            hits = cli.call("jot_eval_lua", "return _G._cmd_hits")
            assert hits == ["buf1:hi", "global:there", "global:after"], f"buffer-local command failed: {hits}"
            clist = cli.call("jot_eval_lua", "return #jot.command.list()")
            assert isinstance(clist, int) and clist >= 1

            # 2. Operator-pending (`o`-mode) textobject & single-key motion hooks
            cli.call("jot_buf_set_lines", b1, 0, -1, ["one two three", "four five", "six seven"])
            cli.call("jot_set_cursor", 1, 1)
            cli.call(
                "jot_eval_lua",
                """
                _G._op_seen = {}
                jot.keymap.set("o", "ie", function(ctx)
                    table.insert(_G._op_seen, ctx.op .. ":" .. ctx.lhs)
                    return { start_line = 1, start_col = 1, end_line = 3, end_col = 9, linewise = true }
                end, { desc = "Entire buffer textobject" })
                jot.keymap.set("o", "Q", function(ctx)
                    table.insert(_G._op_seen, ctx.op .. ":" .. ctx.lhs)
                    return { start_line = 1, start_col = 1, end_line = 1, end_col = 5 }
                end, { desc = "First 4 chars motion" })
                """,
            )
            cli.call("jot_input", "dQ")
            after_dq = cli.call("jot_buf_get_lines", b1, 0, 1)
            assert after_dq == ["two three"], f"o-mode single-key dQ failed: {after_dq}"
            cli.call("jot_input", "yie")
            op_seen = cli.call("jot_eval_lua", "return _G._op_seen")
            assert op_seen == ["d:Q", "y:ie"], f"o-mode callbacks wrong: {op_seen}"

            # 3. Lua foldexpr (Vim-style levels + fast range table)
            cli.call(
                "jot_buf_set_lines",
                b1,
                0,
                -1,
                [
                    "# Section A",
                    "body a1",
                    "body a2",
                    "plain",
                    "# Section B",
                    "body b1",
                    "body b2",
                ],
            )
            cli.call(
                "jot_eval_lua",
                """
                jot.fold.set_expr(function(lnum, line)
                    if line:sub(1, 2) == "# " then return ">1" end
                    if line == "plain" then return 0 end
                    return "="
                end)
                """,
            )
            folds = cli.call("jot_eval_lua", "return jot.fold.list()")
            assert len(folds) == 2, f"expected 2 folds from foldexpr, got {folds}"
            assert (folds[0]["start"], folds[0]["end"]) == (1, 3), f"bad fold 0: {folds}"
            assert (folds[1]["start"], folds[1]["end"]) == (5, 7), f"bad fold 1: {folds}"

            # Fast range-table foldexpr + clear_expr
            cli.call("jot_eval_lua", "jot.fold.set_expr(function() return { {2, 4} } end)")
            folds2 = cli.call("jot_eval_lua", "return jot.fold.list()")
            assert len(folds2) == 1 and (folds2[0]["start"], folds2[0]["end"]) == (2, 4), f"bad table fold: {folds2}"
            cli.call("jot_eval_lua", "jot.fold.clear_expr()")

            # 4. Incremental line-diff ranges in jot_buf_lines_event
            cli.call("jot_buf_set_lines", b1, 0, -1, ["L0", "L1", "L2", "L3", "L4", "L5"])
            cli.notifications.clear()
            assert cli.call("jot_buf_attach", b1, True) is True
            init_ev = cli.wait_notification("jot_buf_lines_event", timeout=3.0)
            assert init_ev[2][2] == 0 and init_ev[2][3] == -1 and len(init_ev[2][4]) == 6, f"bad init attach: {init_ev}"

            # Edit only line index 2 -> incremental diff [2, 3, ["L2_EDITED"]]
            cli.call("jot_buf_set_lines", b1, 2, 3, ["L2_EDITED"])
            diff_ev = cli.wait_notification("jot_buf_lines_event", timeout=3.0)
            assert diff_ev[2][0] == b1
            assert diff_ev[2][2] == 2 and diff_ev[2][3] == 3, f"expected incremental range [2, 3], got {diff_ev[2]}"
            assert diff_ev[2][4] == ["L2_EDITED"], f"expected single-line diff payload, got {diff_ev[2]}"
            assert diff_ev[2][5] is False
            assert cli.call("jot_buf_detach", b1) is True

            # 5. Externalized UI events (ext_cmdline, ext_messages, ext_tabline, ext_popupmenu)
            cli.notifications.clear()
            assert cli.call(
                "jot_ui_attach",
                90,
                25,
                {
                    "ext_hlstate": True,
                    "ext_cmdline": True,
                    "ext_popupmenu": True,
                    "ext_messages": True,
                    "ext_tabline": True,
                },
            ) is True
            rd0 = cli.wait_notification("redraw", timeout=3.0)
            names0 = [e[0] for e in rd0[2]]
            assert "tabline_update" in names0, f"missing tabline_update on attach: {names0}"
            tl = next(e for e in rd0[2] if e[0] == "tabline_update")
            assert len(tl[1][3]) >= 2, f"expected >=2 buffers in tabline_update: {tl}"

            # Trigger ext_cmdline show & hide
            cli.notifications.clear()
            cli.call("jot_input", ":")
            rd_cmd = cli.wait_notification("redraw", timeout=3.0)
            cshow = [e for e in rd_cmd[2] if e[0] == "cmdline_show"]
            assert cshow and cshow[-1][1][2] == ":", f"missing cmdline_show: {rd_cmd[2]}"
            cli.notifications.clear()
            cli.call("jot_input", "<Esc>")
            rd_hide = cli.wait_notification("redraw", timeout=3.0)
            assert any(e[0] == "cmdline_hide" for e in rd_hide[2]), f"missing cmdline_hide: {rd_hide[2]}"

            # Trigger ext_messages
            cli.notifications.clear()
            cli.call("nvim_out_write", "hello ext msg")
            rd_msg = cli.wait_notification("redraw", timeout=3.0)
            mshow = [e for e in rd_msg[2] if e[0] == "msg_show"]
            assert mshow and mshow[-1][1][1][0][1] == "hello ext msg", f"missing msg_show: {rd_msg[2]}"

            # Dynamic UI option toggle
            assert cli.call("nvim_ui_set_option", "ext_messages", False) is True

            # 6. Neovim `nvim_*` compatibility shim
            nv_info = cli.call("nvim_get_api_info")
            assert isinstance(nv_info, list) and len(nv_info) == 2, f"nvim_get_api_info must return [chan, meta]: {nv_info}"
            assert nv_info[1]["version"]["api_level"] == 12
            assert nv_info[1]["jot_version"] == "1.2.0"

            cli.call("nvim_set_var", "nv_probe_val", {"k": "v", "nums": [1, 2, 3]})
            got_var = cli.call("nvim_get_var", "nv_probe_val")
            assert got_var == {"k": "v", "nums": [1, 2, 3]}, f"nvim_get_var mismatch: {got_var}"

            cli.call("nvim_win_set_cursor", 0, [3, 4])
            cur = cli.call("nvim_win_get_cursor", 0)
            assert cur == [3, 4], f"nvim_win_get_cursor mismatch: {cur}"

            nv_lines = cli.call("nvim_buf_get_lines", b1, 2, 3, False)
            assert nv_lines == ["L2_EDITED"], f"nvim_buf_get_lines mismatch: {nv_lines}"

            nv_atomic = cli.call("nvim_call_atomic", [
                ["nvim_exec_lua", ["return 20 + 22", []]],
                ["nvim_buf_line_count", [b1]],
            ])
            assert nv_atomic[1] is None and nv_atomic[0] == [42, 6], f"nvim_call_atomic failed: {nv_atomic}"

            assert cli.call("jot_quit") is True
            proc.wait(timeout=5.0)
        finally:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=3.0)
                except subprocess.TimeoutExpired:
                    proc.kill()

    print("api_100: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
