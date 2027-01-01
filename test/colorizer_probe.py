#!/usr/bin/env python3
import sys
import tempfile
from pathlib import Path

if sys.platform == "win32":
    print("colorizer: skip (requires a PTY)")
    sys.exit(2)

from pty_screen import run_in_pty


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("colorizer: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-colorizer-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        marker = root / "decs.txt"
        (cfg / "init.lua").write_text(
            f"""
jot.timer.set_timeout(350, function()
  local buf = jot.buffer.current()
  local decs = jot.decoration.list(buf) or {{}}
  local bgs = {{}}
  for _, d in ipairs(decs) do
    if d.bg then bgs[#bgs + 1] = tostring(d.bg) end
  end
  local f = assert(io.open({str(marker)!r}, "w"))
  f:write(tostring(#decs) .. "\\n" .. table.concat(bgs, ","))
  f:close()
  jot.execute(":q!")
end)
""",
            encoding="utf-8",
        )
        src = root / "theme.css"
        src.write_text(
            "a { color: #ff0088; background: rgb(10, 200, 30); border: #0af; }\n",
            encoding="utf-8",
        )
        env = {"JOT_SAFE_MODE": "1"}

        screen = run_in_pty(
            str(binary),
            [str(src)],
            b"",
            cfg=str(cfg),
            cwd=str(root),
            cols=100,
            rows=30,
            settle=0.9,
            after=0.3,
            env=env,
        )
        if not marker.is_file():
            print(f"colorizer: fail: marker not written\n{screen.text()}", file=sys.stderr)
            return 1
        lines = marker.read_text().splitlines()
        count = int(lines[0])
        if count < 3:
            print(f"colorizer: fail: expected >=3 color decorations, got {count}", file=sys.stderr)
            return 1

    print("colorizer: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
