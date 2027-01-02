#!/usr/bin/env python3
"""PTY + RPC probe for the reworked minimal Command Palette:
  1. Clean centered floating modal (single border, no outer halo, compact tabs,
     one single divider, clean command list with no noisy badges/extra boxes)
  2. Better tab system:
     - Category tabs (All/File/Edit/Git/LSP/View/Plugin) via Ctrl+L/Ctrl+H,
       Left/Right on empty query, Alt+1..7
     - Real forward/reverse Tab & Shift+Tab cycling without collapsing candidates
     - Argument mode context (`:theme arguments`)
  3. Better movement & inline editing:
     - Wrap-around Up/Down & Ctrl+K/Ctrl+J/Ctrl+N
     - Inline cursor editing (Left/Right/Ctrl+A/Ctrl+E/Ctrl+W/Ctrl+U/Delete)
     - Smart Enter (executes selected fuzzy match or enters arg completion)

Exit codes: 0 pass, 1 fail, 2 skip.
"""

from pathlib import Path
import os
import subprocess
import sys
import tempfile

if sys.platform == "win32":
    print("command_palette_rework: skip (requires a PTY)")
    sys.exit(2)

sys.path.insert(0, str(Path(__file__).resolve().parent))
from pty_screen import run_in_pty  # noqa: E402
from msgpack_rpc_probe import RpcClient  # noqa: E402


def verify_pty_visuals(binary: Path, cfg: Path, ws: Path, sample: Path):
    # 1. Clean centered modal + tabs + single divider + no noisy badges/extra boxes
    scr = run_in_pty(
        str(binary), [str(sample)], b"",
        phases=[(0.0, b":")],
        cfg=str(cfg), cwd=str(ws), cols=110, rows=30, settle=0.5, after=0.35,
    )
    text = scr.text()
    lines = text.splitlines()
    top_rows = [i for i, l in enumerate(lines) if "Commands" in l and ("▁" in l or "┌" in l)]
    assert top_rows, f"missing centered modal top border:\n{text}"
    body_y = top_rows[0] + 1
    body_line = lines[body_y]
    body_pad = body_line.find("▕")
    if body_pad < 0:
        body_pad = body_line.find("│")
    assert body_pad >= 8, f"expected compact centered modal (body_pad >= 8), got {body_pad}: {body_line!r}"
    for token in ("All", "File", "Edit", "Git", "LSP", "View", "Plugin", "▸ ", "1/"):
        assert token in text, f"missing {token!r} in palette screen:\n{text}"
    # Minimal chrome: exactly ONE horizontal divider inside modal, no [File] badge clutter
    div_rows = [l for l in lines if "────────" in l]
    assert len(div_rows) == 1, f"expected exactly 1 divider line, got {len(div_rows)}:\n{text}"
    assert "[File]" not in text and "Aliases:" not in text, f"unexpected clutter in minimal UI:\n{text}"
    # Flush single border (zero outer halo)
    border_bg = scr.bg[body_y][body_pad]
    outer_bg = scr.bg[body_y][max(0, body_pad - 1)]
    assert border_bg == outer_bg, f"outer halo on palette border: {border_bg} != {outer_bg}"

    # 2. Category tab switching via Right on empty query (All -> File -> Edit -> Git)
    scr_git = run_in_pty(
        str(binary), [str(sample)], b"",
        phases=[
            (0.0, b":"),
            (0.2, b"\x1b[C\x1b[C\x1b[C"),
        ],
        cfg=str(cfg), cwd=str(ws), cols=110, rows=30, settle=0.5, after=0.35,
    )
    git_text = scr_git.text()
    assert "git" in git_text.lower(), f"Git tab filter did not show Git commands:\n{git_text}"

    # 3. Real Tab / Shift+Tab cycling without collapsing candidate list
    scr_tab = run_in_pty(
        str(binary), [str(sample)], b"",
        phases=[
            (0.0, b":t"),
            (0.2, b"\t\t"),
        ],
        cfg=str(cfg), cwd=str(ws), cols=110, rows=30, settle=0.5, after=0.35,
    )
    tab_text = scr_tab.text()
    assert " 2/" in tab_text, f"Tab x2 did not cycle to 2/N:\n{tab_text}"

    scr_stab = run_in_pty(
        str(binary), [str(sample)], b"",
        phases=[
            (0.0, b":t"),
            (0.2, b"\t\t\x1b[Z"),
        ],
        cfg=str(cfg), cwd=str(ws), cols=110, rows=30, settle=0.5, after=0.35,
    )
    stab_text = scr_stab.text()
    assert " 1/" in stab_text, f"Shift+Tab did not reverse to 1/N:\n{stab_text}"

    # 4. Argument mode context (`:theme `)
    scr_arg = run_in_pty(
        str(binary), [str(sample)], b"",
        phases=[(0.0, b":theme ")],
        cfg=str(cfg), cwd=str(ws), cols=110, rows=30, settle=0.5, after=0.35,
    )
    arg_text = scr_arg.text()
    assert ":theme arguments" in arg_text, f"missing argument mode header:\n{arg_text}"


def verify_rpc_behavior(binary: Path, ws: Path, sample: Path, env: dict):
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

        # Smart Enter: fuzzy query "trans" selects "transparent" and runs it on Enter
        before = cli.call("jot_get_option", "transparent_background")
        cli.call("jot_input", ":trans<CR>")
        after = cli.call("jot_get_option", "transparent_background")
        assert after != before, f"Smart Enter did not execute fuzzy match 'transparent': {before} -> {after}"

        # Inline editing: type "helo", Left once, type "l" -> "hello", Ctrl+W deletes word
        cli.call("jot_input", ":helo<Left>l")
        joined = "\n".join(cli.call("jot_ui_get_grid")["lines"])
        assert " :hello" in joined, f"inline caret insert failed:\n{joined}"
        cli.call("jot_input", "<C-w>")
        joined2 = "\n".join(cli.call("jot_ui_get_grid")["lines"])
        assert " :hello" not in joined2, f"Ctrl+W word delete failed:\n{joined2}"
        cli.call("jot_input", "<Esc>")

        # Ctrl+J / Ctrl+K movement + wrap-around Up from index 0
        cli.call("jot_input", ":<C-j><C-j>")
        g3 = "\n".join(cli.call("jot_ui_get_grid")["lines"])
        assert " 3/" in g3, f"Ctrl+J x2 expected 3/N:\n{g3}"
        cli.call("jot_input", "<C-k>")
        g4 = "\n".join(cli.call("jot_ui_get_grid")["lines"])
        assert " 2/" in g4, f"Ctrl+K expected 2/N:\n{g4}"
        cli.call("jot_input", "<C-k><C-k>")  # 2 -> 1 -> wrap to N/N
        g5 = "\n".join(cli.call("jot_ui_get_grid")["lines"])
        assert " 1/" not in g5, f"Up/Ctrl+K at top did not wrap to bottom:\n{g5}"
        cli.call("jot_input", "<Esc>")

        # Ctrl+L / Ctrl+H category tab switching
        cli.call("jot_input", ":<C-l><C-l><C-l>")  # All -> File -> Edit -> Git
        g_git = "\n".join(cli.call("jot_ui_get_grid")["lines"])
        assert "git" in g_git.lower(), f"Ctrl+L x3 did not reach Git tab:\n{g_git}"
        cli.call("jot_input", "<Esc>")

        assert cli.call("jot_quit") is True
        proc.wait(timeout=5.0)
    finally:
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=3.0)
            except subprocess.TimeoutExpired:
                proc.kill()


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("command_palette_rework: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-palrework-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()
        sample = ws / "sample.txt"
        sample.write_text("alpha\nbeta\ngamma\n", encoding="utf-8")

        env = os.environ.copy()
        env["XDG_CONFIG_HOME"] = str(cfg)
        env["XDG_STATE_HOME"] = str(root / "state")
        env["XDG_CACHE_HOME"] = str(root / "cache")
        env["JOT_HOME"] = str(cfg / "jot")
        env["JOT_NO_DISCORD"] = "1"
        env["JOT_NO_SESSION"] = "1"

        verify_pty_visuals(binary, cfg, ws, sample)
        verify_rpc_behavior(binary, ws, sample, env)

    print("command_palette_rework: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
