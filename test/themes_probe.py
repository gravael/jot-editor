#!/usr/bin/env python3
"""PTY probe verifying all bundled themes load via :theme chooser and :colorscheme."""
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("themes: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty

NEW_THEMES = [
    "catppuccin-latte",
    "catppuccin-mocha",
    "dracula",
    "everforest-dark",
    "gruvbox-dark",
    "kanagawa",
    "nord",
    "one-dark",
    "rose-pine",
    "tokyo-night",
]


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("themes: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-themes-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()
        f = ws / "app.ts"
        f.write_text("const greeting = 'hello';\n", encoding="utf-8")

        # 1. Open :theme chooser and verify newly bundled themes are listed.
        s_chooser = run_in_pty(
            str(binary), [str(f)], b"",
            phases=[(0.0, b":theme\r")],
            cfg=str(cfg), cwd=str(ws), cols=100, rows=30, settle=0.6, after=0.35,
            env={"JOT_SAFE_MODE": "1"},
        ).text()
        for name in ("catppuccin-mocha", "tokyo-night", "gruvbox-dark", "kanagawa", "nord", "rose-pine"):
            if name not in s_chooser:
                print(f"themes: fail: '{name}' missing from :theme chooser\n{s_chooser}", file=sys.stderr)
                return 1

        # 2. Apply every new theme via :colorscheme and verify none report Unknown theme.
        phases = []
        for idx, name in enumerate(NEW_THEMES):
            delay = 0.0 if idx == 0 else 0.12
            phases.append((delay, f":colorscheme {name}\r".encode("utf-8")))
        sc = run_in_pty(
            str(binary), [str(f)], b"",
            phases=phases,
            cfg=str(cfg), cwd=str(ws), cols=100, rows=24, settle=0.6, after=0.35,
            env={"JOT_SAFE_MODE": "1", "COLORTERM": "truecolor"},
        )
        screen_txt = sc.text()
        if "Unknown theme" in screen_txt:
            print(f"themes: fail: a theme failed to load\n{screen_txt}", file=sys.stderr)
            return 1

        # Verify persisted config holds the final applied theme (tokyo-night)
        # and the stream emitted tokyo-night's 24-bit ground (#1A1B26 -> 26;27;38).
        cfg_file = cfg / "configs" / "settings.conf"
        cfg_text = cfg_file.read_text(encoding="utf-8") if cfg_file.is_file() else ""
        if "tokyo-night" not in cfg_text:
            print(f"themes: fail: final theme tokyo-night not persisted in {cfg_file}:\n{cfg_text}", file=sys.stderr)
            return 1
        if b"48;2;26;27;38" not in sc.raw:
            print("themes: fail: tokyo-night 24-bit background RGB (26,27,38) not emitted", file=sys.stderr)
            return 1

    print("themes: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
