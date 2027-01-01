#!/usr/bin/env python3
"""PTY probe verifying single-press keybind dispatch, toggles, and Ctrl+C dismissal."""
import os
import subprocess
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("keybind_audit: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def run_case(binary, args, phases, cfg, cwd, cols=110, rows=32, settle=0.45, after=0.3, env=None):
    merged = {"JOT_SAFE_MODE": "1", "SHELL": "/bin/sh"}
    if env:
        merged.update(env)
    return run_in_pty(
        str(binary),
        args,
        b"",
        phases=phases,
        cfg=str(cfg),
        cwd=str(cwd),
        cols=cols,
        rows=rows,
        settle=settle,
        after=after,
        env=merged,
    ).text()


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("keybind_audit: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-keybind-audit-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        repo = root / "repo"
        repo.mkdir()

        subprocess.run(["git", "init", "-q"], cwd=repo, check=True)
        subprocess.run(["git", "config", "user.email", "t@t.t"], cwd=repo, check=True)
        subprocess.run(["git", "config", "user.name", "t"], cwd=repo, check=True)

        f1 = repo / "alpha.py"
        f2 = repo / "beta.py"
        body = (
            "def foo():\n"
            "    # TODO: check keybind\n"
            "    return 1\n\n"
            "def bar():\n"
            "    return 2\n"
            + "\n".join(f"line_{i} = {i}" for i in range(35))
            + "\n"
        )
        f1.write_text(body, encoding="utf-8")
        f2.write_text("second_file_marker = True\n", encoding="utf-8")
        subprocess.run(["git", "add", "."], cwd=repo, check=True)
        subprocess.run(["git", "commit", "-q", "-m", "init"], cwd=repo, check=True)

        failures = []

        def check(name, phases, pred):
            txt = run_case(binary, [str(f1)], phases, cfg, repo)
            ok, detail = pred(txt)
            if not ok:
                failures.append(f"{name}: {detail}")

        # 1. Space u e opens explorer on 1 chord and toggles off while sidebar is focused.
        check(
            "Space u e (toggle explorer ON)",
            [(0.0, b" ue")],
            lambda s: ("beta.py" in s, "beta.py missing from explorer"),
        )
        check(
            "Space u e toggles explorer OFF from focused sidebar",
            [(0.0, b" ue"), (0.2, b" ue")],
            lambda s: ("beta.py" not in s, "Space u e did not close sidebar while focused"),
        )
        check(
            "q closes focused sidebar",
            [(0.0, b" ue"), (0.2, b"q")],
            lambda s: ("beta.py" not in s, "q did not close focused sidebar"),
        )
        check(
            "Leader keybind works from sidebar even when opened from Insert mode",
            [(0.0, b"i"), (0.1, b"\x02"), (0.2, b" ue")],
            lambda s: ("beta.py" not in s, "Space u e failed in sidebar opened from Insert mode"),
        )
        check(
            "Space f f works from focused sidebar",
            [(0.0, b" ue"), (0.2, b" ff")],
            lambda s: ("Results" in s, "Space f f failed from focused sidebar"),
        )
        check(
            "Ctrl+W l leaves focused sidebar to editor",
            [(0.0, b" ue"), (0.2, b"\x17l"), (0.15, b"iZ\x03")],
            lambda s: ("Zdef foo" in s, "Ctrl+W l did not return focus to editor"),
        )

        # 2. Space b l / Space b h switch buffers on 1 chord.
        check(
            "Space b l (next buffer)",
            [(0.0, b":e beta.py\r"), (0.25, b" bl")],
            lambda s: ("def foo():" in s, "did not switch back from beta.py to alpha.py"),
        )
        check(
            "Space b h (prev buffer)",
            [(0.0, b":e beta.py\r"), (0.25, b" bh")],
            lambda s: ("def foo():" in s, "did not switch back from beta.py to alpha.py"),
        )

        # 3. Space h 1 jumps to Harpoon slot 1 without Count: 1.
        check(
            "Space h 1 (harpoon slot 1)",
            [(0.0, b" ha"), (0.2, b":e beta.py\r"), (0.25, b" h1")],
            lambda s: (
                "Count:" not in s and "def foo():" in s,
                f"bottom={s.splitlines()[-1].strip()!r}",
            ),
        )

        # 4. Normal 's' opens Flash overlay visibly on 1st press (coexists with ts_context).
        check(
            "Normal 's' shows Flash overlay on 1st press",
            [(0.0, b"s")],
            lambda s: ("Flash:" in s, f"bottom={s.splitlines()[-1].strip()!r}"),
        )

        # 5. Space u t opens Theme Chooser.
        check(
            "Space u t opens Theme Chooser",
            [(0.0, b" ut")],
            lambda s: (
                "Apply color theme" in s or "flexoki-dark" in s.lower(),
                "theme chooser did not open",
            ),
        )

        # 6. Space f g opens Project Search (not in-file Find).
        check(
            "Space f g opens Project Search",
            [(0.0, b" fg")],
            lambda s: (
                "Project Search" in s or "Search Project" in s or "Search:" in s or "alpha.py" in s,
                f"top={[l.strip() for l in s.splitlines()[:5]]!r}",
            ),
        )

        # 7. Ctrl+P opens then closes Command Palette on single press each.
        check(
            "Ctrl+P toggles Command Palette ON then OFF",
            [(0.0, b"\x10"), (0.2, b"\x10")],
            lambda s: ("Aliases:" not in s and ":quit" not in s, "palette stayed open"),
        )

        # 8. Ctrl+C closes Telescope (VT ^C, CSI-u, and CSI-u :1 press), Settings,
        # QuickPick (Todo & Yank Ring), Harpoon menu, Outline, Undotree, Trouble, Git panel.
        check(
            "Telescope closes on VT Ctrl+C",
            [(0.0, b"\x05"), (0.25, b"\x03")],
            lambda s: ("Results" not in s, "Telescope stayed open on VT ^C"),
        )
        check(
            "Telescope closes on CSI-u Ctrl+C",
            [(0.0, b"\x05"), (0.25, b"\x1b[99;5u")],
            lambda s: ("Results" not in s, "Telescope stayed open on CSI-u Ctrl+C"),
        )
        check(
            "Telescope closes on CSI-u :1 press event",
            [(0.0, b"\x05"), (0.25, b"\x1b[99;5:1u")],
            lambda s: ("Results" not in s, "Telescope stayed open on CSI-u :1 Ctrl+C"),
        )
        check(
            "Telescope Ctrl+N moves selection without typing 'n'",
            [(0.0, b"\x05"), (0.25, b"\x0e")],
            lambda s: ("> n" not in s and "Query: n" not in s, "Ctrl+N leaked 'n' into Telescope"),
        )
        check(
            "Settings closes on Ctrl+C",
            [(0.0, b" us"), (0.25, b"\x03")],
            lambda s: ("Settings" not in s, "Settings stayed open on Ctrl+C"),
        )
        check(
            "QuickPick (Space f t) closes on Ctrl+C",
            [(0.0, b" ft"), (0.25, b"\x03")],
            lambda s: ("Todo Comments" not in s, "QuickPick stayed open on Ctrl+C"),
        )
        check(
            "Yank Ring (Space y) closes on Ctrl+C",
            [(0.0, b"yy"), (0.15, b" y"), (0.25, b"\x03")],
            lambda s: ("Yank" not in s, "Yank Ring stayed open on Ctrl+C"),
        )
        check(
            "Harpoon menu closes on Ctrl+C",
            [(0.0, b" ha"), (0.15, b" hm"), (0.2, b"\x03")],
            lambda s: (
                "Harpoon (" not in s and "Harpoon ·" not in s and "1  alpha.py" not in s and "Enter jump" not in s,
                "Harpoon menu stayed open on Ctrl+C",
            ),
        )
        check(
            "Outline (Space c o) toggles ON then OFF",
            [(0.0, b" co"), (0.25, b" co")],
            lambda s: ("Outline" not in s, "Outline stayed open on Space c o toggle"),
        )
        check(
            "Undotree (Space u u) closes on Ctrl+C",
            [(0.0, b" uu"), (0.25, b"\x03")],
            lambda s: ("Undo" not in s, "Undotree stayed open on Ctrl+C"),
        )
        check(
            "Trouble (Space x t) closes on Ctrl+C",
            [(0.0, b" xt"), (0.25, b"\x03")],
            lambda s: ("Trouble" not in s, "Trouble stayed open on Ctrl+C"),
        )

        # 9. Right-dock panels toggle ON then OFF with their own Space chord.
        check(
            "Undotree (Space u u) toggles ON then OFF",
            [(0.0, b" uu"), (0.25, b" uu")],
            lambda s: ("Undo" not in s, "Space u u did not toggle off"),
        )
        check(
            "Trouble (Space x t) toggles ON then OFF",
            [(0.0, b" xt"), (0.25, b" xt")],
            lambda s: ("Trouble" not in s, "Space x t did not toggle off"),
        )

        # 10. Global dock toggle Ctrl+B works while integrated terminal has focus.
        check(
            "Ctrl+B toggles sidebar while terminal focused",
            [(0.0, b"\x0a"), (0.35, b"\x02")],
            lambda s: ("beta.py" in s, "Ctrl+B swallowed by focused terminal"),
        )

        # 11. Lowercase single-letter user keymap matches cleanly.
        cfg_lower = root / "cfg_lower"
        cfg_lower.mkdir()
        (cfg_lower / "init.lua").write_text(
            'jot.keymap.set("n", "z", function() jot.notify("LOWER_Z_OK") end, "Test lower z")\n',
            encoding="utf-8",
        )
        txt_lower = run_case(binary, [str(f1)], [(0.0, b"z")], cfg_lower, repo)
        if "LOWER_Z_OK" not in txt_lower:
            failures.append("Lowercase single-letter keymap 'z' did not trigger")

        if failures:
            for msg in failures:
                print(f"keybind_audit: FAIL: {msg}", file=sys.stderr)
            return 1

    print("keybind_audit: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
