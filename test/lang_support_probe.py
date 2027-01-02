#!/usr/bin/env python3
"""End-to-end probe verifying pure-Lua language support expansion:
  - Tree-sitter registry additions (astro, typst, scss, nim, ron, wat, etc.)
  - Comment style additions (.astro, .typ, .blade.php, .tfvars, .wat, .nim, etc.)
  - LSP presets (25+ presets including rust, go, zig, kotlin, elixir, frontend, devops)
  - Shared `jot.langs` catalog (45+ languages) + custom `jot.langs.register`
  - Language-aware tools: debug_print, docgen, extract_var, wrap_block, func_nav,
    imports, quick_test / RunFile, alternate, per-language indent, :LangInfo/:LangList

Exit codes: 0 pass, 1 fail, 2 skip.
"""

from pathlib import Path
import os
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from msgpack_rpc_probe import RpcClient  # noqa: E402


def main():
    root_dir = Path(__file__).resolve().parent.parent
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else root_dir / "build/apps/jot/jot").resolve()
    if not binary.is_file():
        print("lang_support: skip (missing Jot binary)")
        return 2

    with tempfile.TemporaryDirectory(prefix="jot-langs-") as tmp:
        root = Path(tmp)
        cfg = root / "cfg"
        cfg.mkdir()
        ws = root / "ws"
        ws.mkdir()

        # Create multi-language test fixtures
        zig_file = ws / "demo.zig"
        zig_file.write_text("pub fn add(a: i32, b: i32) i32 {\n    const total = a + b;\n    return total;\n}\n", encoding="utf-8")

        kt_file = ws / "Main.kt"
        kt_file.write_text("fun greet(name: String) {\n    val msg = name\n}\ndata class User(val id: Int)\n", encoding="utf-8")

        (ws / "lib").mkdir()
        (ws / "test").mkdir()
        ex_file = ws / "lib" / "math.ex"
        ex_test = ws / "test" / "math_test.exs"
        ex_file.write_text("defmodule Math do\n  def double(x) do\n    x * 2\n  end\nend\n", encoding="utf-8")
        ex_test.write_text("defmodule MathTest do\nend\n", encoding="utf-8")

        cs_file = ws / "Calc.cs"
        cs_file.write_text("public class Calc {\n    public int Add(int x, int y) {\n        return x + y;\n    }\n}\n", encoding="utf-8")

        env = os.environ.copy()
        env["XDG_CONFIG_HOME"] = str(cfg)
        env["XDG_STATE_HOME"] = str(root / "state")
        env["XDG_CACHE_HOME"] = str(root / "cache")
        env["JOT_HOME"] = str(cfg / "jot")
        env["JOT_NO_DISCORD"] = "1"
        env["JOT_NO_SESSION"] = "1"

        proc = subprocess.Popen(
            [str(binary), "--embed", str(zig_file)],
            cwd=str(ws),
            env=env,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        try:
            cli = RpcClient(proc.stdout.fileno(), lambda d: (proc.stdin.write(d), proc.stdin.flush()))

            # 1. Shared jot.langs catalog loaded with >= 45 languages
            lang_count = cli.call("jot_eval_lua", "return #jot.langs.list()")
            assert isinstance(lang_count, int) and lang_count >= 45, f"expected >=45 languages, got {lang_count}"

            # 2. Tree-sitter registry new grammars
            ts_root = str((root_dir / "runtime/lua/treesitter").resolve())
            ts_check = cli.call(
                "jot_eval_lua",
                f"""
                jot.treesitter = jot.treesitter or {{}}
                jot.treesitter.runtime_path = jot.treesitter.runtime_path or {ts_root!r}
                local reg = dofile(jot.treesitter.runtime_path .. "/registry.lua")
                local need = {{ "astro", "typst", "scss", "hlsl", "nim", "ron", "json5", "blade", "terraform", "wat", "vala", "d", "mermaid", "http", "jinja", "liquid", "pug", "gitignore" }}
                local missing = {{}}
                for _, n in ipairs(need) do
                  if not reg.find(n) then missing[#missing + 1] = n end
                end
                return missing
                """,
            )
            assert ts_check == [], f"missing treesitter grammars: {ts_check}"

            # 3. Comment styles new extensions
            cm_check = cli.call(
                "jot_eval_lua",
                """
                local styles = require("jot_comments.styles")
                local need = { ".astro", ".typ", ".scss", ".nim", ".ron", ".blade.php", ".tfvars", ".wat", ".env", ".gitignore", ".mdx", ".zon" }
                local missing = {}
                for _, ext in ipairs(need) do
                  if not styles[ext] or not styles[ext].line then missing[#missing + 1] = ext end
                end
                return missing
                """,
            )
            assert cm_check == [], f"missing comment styles: {cm_check}"

            # 4. LSP presets (25+ presets)
            policy_path = str((root_dir / "runtime/lua/lsp/policy.lua").resolve())
            presets = cli.call(
                "jot_eval_lua",
                f"""
                if not (jot.lsp and jot.lsp.policy and jot.lsp.policy.presets) then
                  dofile({policy_path!r})
                end
                return jot.lsp.policy.presets()
                """,
            )
            assert len(presets) >= 25, f"expected >=25 LSP presets, got {len(presets)}: {presets}"
            for p in ("rust", "go", "python", "cpp", "zig", "kotlin", "elixir", "frontend", "devops", "typst", "nix", "ocaml", "odin", "nim", "sql"):
                assert p in presets, f"missing LSP preset {p}"

            # 5. Zig live tools: indent=4, debug_print, docgen (///), wrap_block, run/test/fmt cmds
            zig_info = cli.call(
                "jot_eval_lua",
                """
                local s = jot.langs.for_buffer()
                local run_c = jot.langs.run_cmd("demo.zig", ".")
                local tst_c = jot.langs.test_cmd("demo.zig", ".")
                local fmt_c = jot.langs.format_cmd("demo.zig", ".")
                return { id = s.id, tab = s.tab_size, run = run_c, test = tst_c, fmt = fmt_c }
                """,
            )
            assert zig_info["id"] == "zig" and zig_info["tab"] == 4, zig_info
            assert "zig run" in zig_info["run"] and "zig test" in zig_info["test"] and "zig fmt" in zig_info["fmt"], zig_info

            # DebugPrint on Zig line 2 (`const total = a + b;`)
            cli.call("jot_set_cursor", 2, 12)
            cli.call("jot_command", ":DebugPrint")
            zlines = cli.call("jot_buf_get_lines", 0, 0, -1)
            assert any("std.debug.print" in l and "DEBUGPRINT" in l for l in zlines), f"zig DebugPrint failed: {zlines}"

            # DocStub on Zig line 1 (`pub fn add(...)`)
            cli.call("jot_set_cursor", 1, 1)
            cli.call("jot_command", ":DocStub")
            zlines2 = cli.call("jot_buf_get_lines", 0, 0, 4)
            assert zlines2[0].startswith("/// add"), f"zig DocStub failed: {zlines2}"

            # 6. Elixir: @doc, IO.inspect, try do, alternate lib/math.ex <-> test/math_test.exs
            cli.call("jot_eval_lua", f"jot.file.open({str(ex_file)!r})")
            ex_alt = cli.call("jot_eval_lua", f"return jot.alternate.find({str(ex_file)!r})")
            assert any(str(ex_test) in p for p in ex_alt), f"elixir alternate failed: {ex_alt}"
            cli.call("jot_set_cursor", 2, 3)
            cli.call("jot_command", ":DocStub")
            ex_lines = cli.call("jot_buf_get_lines", 0, 0, 5)
            assert any('@doc """' in l for l in ex_lines), f"elixir DocStub failed: {ex_lines}"
            ex_dp = cli.call("jot_eval_lua", 'return jot.langs.debug_print("ex", "[t]", "val")')
            assert "IO.inspect(val" in ex_dp, f"elixir debug_print wrong: {ex_dp}"

            # 7. C#: /// <summary> XML doc + Console.Error.WriteLine
            cli.call("jot_eval_lua", f"jot.file.open({str(cs_file)!r})")
            cli.call("jot_set_cursor", 2, 5)
            cli.call("jot_command", ":DocStub")
            cs_lines = cli.call("jot_buf_get_lines", 0, 0, 6)
            assert any("<summary>Add</summary>" in l for l in cs_lines), f"csharp DocStub failed: {cs_lines}"

            # 8. Kotlin: fun/data class jump + val decl
            cli.call("jot_eval_lua", f"jot.file.open({str(kt_file)!r})")
            cli.call("jot_set_cursor", 1, 1)
            cli.call("jot_command", ":NextFunction")
            kt_row = cli.call("jot_get_cursor")[0]
            assert kt_row == 4, f"kotlin NextFunction expected line 4 (data class), got {kt_row}"
            kt_decl = cli.call("jot_eval_lua", 'return jot.langs.decl("kt", "  ", "x", "42")')
            assert kt_decl == "  val x = 42", f"kotlin decl wrong: {kt_decl}"

            # 9. Custom language registration + :LangInfo / :LangList commands
            custom_ok = cli.call(
                "jot_eval_lua",
                """
                jot.langs.register({
                  id = "mytoy",
                  name = "MyToy",
                  extensions = { "toy" },
                  tab_size = 3,
                  comment = ";;",
                  decl = function(n, e) return "def " .. n .. " := " .. e end,
                })
                return jot.langs.decl("toy", "", "v", "1")
                """,
            )
            assert custom_ok == "def v := 1", f"custom lang register failed: {custom_ok}"
            cli.call("jot_command", ":LangInfo")
            cli.call("jot_command", ":LangList")

            assert cli.call("jot_quit") is True
            proc.wait(timeout=5.0)
        finally:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=3.0)
                except subprocess.TimeoutExpired:
                    proc.kill()

    print("lang_support: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
