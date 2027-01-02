-- Comment markers and unified pure-Lua language support catalog
-- (features/comments/init.lua).
-- Registers text.comments policy, jot.langs / require("jot.lib.langs"),
-- per-language indent defaults, :LangInfo, :LangList, and :FormatFile.

local styles = require("jot_comments.styles")

if not jot.policy.has("text.comments") then
  jot.policy.set("text.comments", styles)
end

local langs = (function()
-- Unified pure-Lua language profile catalog (runtime/lua/lib/langs.lua).
-- Single source of truth for per-language comment prefixes, indent widths,
-- debug prints, variable declarations, docstub styles, block wrappers,
-- runners, test commands, formatters, import/function patterns, and alternates.
-- Plugins or user config.lua can extend it via `jot.langs.register(spec)`.

local fs = require("jot.lib.fs")

local M = {}

local by_id = {}
local by_ext = {}

local function shell_quote(s)
  return "'" .. tostring(s):gsub("'", "'\\''") .. "'"
end

local function file_exists(path)
  local f = io.open(path, "r")
  if f then f:close(); return true end
  return false
end

local function norm_ext(raw)
  if type(raw) ~= "string" then return "" end
  return raw:gsub("^%.", ""):lower()
end

-- Registers (or updates) a language profile and indexes all its extensions.
function M.register(spec)
  if type(spec) ~= "table" or type(spec.id) ~= "string" or spec.id == "" then
    return nil
  end
  local id = spec.id:lower()
  spec.id = id
  by_id[id] = spec
  by_ext[id] = spec
  for _, ext in ipairs(spec.extensions or {}) do
    local k = norm_ext(ext)
    if k ~= "" then
      by_ext[k] = spec
    end
  end
  return spec
end

function M.get(id_or_ext)
  local k = norm_ext(id_or_ext)
  if k == "" then return nil end
  return by_id[k] or by_ext[k]
end

function M.for_path(path)
  if type(path) ~= "string" or path == "" then return nil end
  local name = fs.name(path):lower()
  if name == "dockerfile" or name:match("^dockerfile%.") then
    return by_id["dockerfile"]
  end
  if name == "makefile" or name == "gnumakefile" then
    return by_id["make"]
  end
  if name == "justfile" or name == ".justfile" then
    return by_id["just"]
  end
  if name == "cmakelists.txt" then
    return by_id["cmake"]
  end
  local two = name:match("%.([^%.]+%.[^%.]+)$")
  if two and by_ext[two] then
    return by_ext[two]
  end
  local ext = name:match("%.([^%.]+)$")
  return ext and by_ext[ext] or nil
end

function M.for_buffer(buf)
  local ok_f, path = pcall(jot.buffer.current_file)
  if buf and jot.buffer.meta then
    local ok_m, meta = pcall(jot.buffer.meta, buf)
    if ok_m and type(meta) == "table" and type(meta.path) == "string" and meta.path ~= "" then
      path = meta.path
    end
  end
  local spec = ok_f and M.for_path(path) or nil
  if spec then return spec end
  local ok_ft, ft = pcall(jot.buffer.filetype, buf)
  return ok_ft and M.get(ft) or nil
end

function M.list()
  local out = {}
  for _, spec in pairs(by_id) do
    out[#out + 1] = spec
  end
  table.sort(out, function(a, b) return a.id < b.id end)
  return out
end

-- Helper constructors for concise per-language definitions.
local function c_wrap_try(ind)
  return { ind .. "try {" }, { ind .. "} catch (err) {", ind .. "}" }
end

local function c_wrap_if(ind)
  return { ind .. "if (condition) {" }, { ind .. "}" }
end

local function brace_wrap_if(ind)
  return { ind .. "if condition {" }, { ind .. "}" }
end

local CATALOG = {
  {
    id = "python", name = "Python", extensions = { "py", "pyw", "pyi" },
    tab_size = 4, comment = "#", doc = "python",
    debug_print = function(p, v) return string.format('print(f"%s %s = {%s!r}")', p, v, v) end,
    decl = function(n, e) return n .. " = " .. e end,
    wrap_try = function(ind, step) return { ind .. "try:" }, { ind .. "except Exception as err:", ind .. step .. "raise" } end,
    wrap_if = function(ind) return { ind .. "if condition:" }, {} end,
    run = function(p) return "python3 " .. shell_quote(p) end,
    test = function(p)
      if fs.name(p):match("_probe%.py$") then return "python3 " .. shell_quote(p) end
      return "pytest -q " .. shell_quote(p) .. " 2>&1 || python3 -m unittest " .. shell_quote(p)
    end,
    format = function(p) return "ruff format " .. shell_quote(p) .. " 2>/dev/null || black -q " .. shell_quote(p) end,
    def_patterns = { "^%s*def%s+[%a_]", "^%s*async%s+def%s+[%a_]", "^%s*class%s+[%a_]" },
  },
  {
    id = "javascript", name = "JavaScript", extensions = { "js", "jsx", "mjs", "cjs" },
    tab_size = 2, comment = "//", doc = "jsdoc",
    debug_print = function(p, v) return string.format('console.log("%s %s =", %s);', p, v, v) end,
    decl = function(n, e) return "const " .. n .. " = " .. e .. ";" end,
    wrap_try = c_wrap_try, wrap_if = c_wrap_if,
    run = function(p) return "node " .. shell_quote(p) end,
    test = function(p, root)
      if file_exists(fs.join(root, "package.json")) then return "npm test -- " .. shell_quote(p) end
      return "node --test " .. shell_quote(p)
    end,
    format = function(p) return "prettier --write " .. shell_quote(p) end,
    def_patterns = { "^%s*export%s+async%s+function%s+[%a_]", "^%s*export%s+function%s+[%a_]", "^%s*async%s+function%s+[%a_]", "^%s*function%s+[%a_]", "^%s*class%s+[%a_]" },
  },
  {
    id = "typescript", name = "TypeScript", extensions = { "ts", "tsx", "mts", "cts" },
    tab_size = 2, comment = "//", doc = "jsdoc",
    debug_print = function(p, v) return string.format('console.log("%s %s =", %s);', p, v, v) end,
    decl = function(n, e) return "const " .. n .. " = " .. e .. ";" end,
    wrap_try = c_wrap_try, wrap_if = c_wrap_if,
    run = function(p) return "tsx " .. shell_quote(p) .. " 2>/dev/null || bun run " .. shell_quote(p) .. " 2>/dev/null || npx ts-node " .. shell_quote(p) end,
    test = function(p, root)
      if file_exists(fs.join(root, "package.json")) then return "npm test -- " .. shell_quote(p) end
      return "node --test " .. shell_quote(p)
    end,
    format = function(p) return "prettier --write " .. shell_quote(p) end,
    def_patterns = { "^%s*export%s+async%s+function%s+[%a_]", "^%s*export%s+function%s+[%a_]", "^%s*function%s+[%a_]", "^%s*export%s+class%s+[%a_]", "^%s*class%s+[%a_]", "^%s*export%s+interface%s+[%a_]", "^%s*interface%s+[%a_]" },
  },
  {
    id = "rust", name = "Rust", extensions = { "rs" },
    tab_size = 4, comment = "//", doc = "rust",
    debug_print = function(p, v) return string.format('eprintln!("%s %s = {:?}", &%s);', p, v, v) end,
    decl = function(n, e) return "let " .. n .. " = " .. e .. ";" end,
    wrap_try = function(ind, step) return { ind .. "match (|| -> Result<_, Box<dyn std::error::Error>> {" }, { ind .. step .. "Ok(())", ind .. "})() {", ind .. step .. "Ok(v) => v,", ind .. step .. "Err(err) => return Err(err),", ind .. "}" } end,
    wrap_if = brace_wrap_if,
    run = function() return "cargo run" end,
    test = function() return "cargo test" end,
    format = function(p) return "rustfmt " .. shell_quote(p) end,
    def_patterns = { "^%s*pub%s+async%s+fn%s+[%a_]", "^%s*pub%s+fn%s+[%a_]", "^%s*async%s+fn%s+[%a_]", "^%s*fn%s+[%a_]", "^%s*pub%s+struct%s+[%a_]", "^%s*struct%s+[%a_]", "^%s*impl%s+" },
  },
  {
    id = "go", name = "Go", extensions = { "go" },
    tab_size = 4, comment = "//", doc = "go",
    debug_print = function(p, v) return string.format('fmt.Printf("%s %s = %%#v\\n", %s)', p, v, v) end,
    decl = function(n, e) return n .. " := " .. e end,
    wrap_try = function(ind) return { ind .. "if err != nil {" }, { ind .. "}" } end,
    wrap_if = brace_wrap_if,
    run = function(p) return "go run " .. shell_quote(p) end,
    test = function(p) return "go test -v ./...", fs.parent(p) end,
    format = function(p) return "gofmt -w " .. shell_quote(p) end,
    def_patterns = { "^%s*func%s+[%a_%(]", "^%s*type%s+[%a_]+%s+struct", "^%s*type%s+[%a_]+%s+interface" },
  },
  {
    id = "cpp", name = "C++", extensions = { "cpp", "cc", "cxx", "hpp", "hh", "hxx" },
    tab_size = 2, comment = "//", doc = "jsdoc",
    debug_print = function(p, v) return string.format('std::cerr << "%s %s = " << (%s) << "\\n";', p, v, v) end,
    decl = function(n, e) return "const auto " .. n .. " = " .. e .. ";" end,
    wrap_try = function(ind) return { ind .. "try {" }, { ind .. "} catch (const std::exception &err) {", ind .. "}" } end,
    wrap_if = c_wrap_if,
    run = function(p) return "c++ -std=c++17 -O2 " .. shell_quote(p) .. " -o /tmp/jot_run_cpp && /tmp/jot_run_cpp" end,
    test = function(_, root)
      if file_exists(fs.join(root, "build/CTestTestfile.cmake")) then return "ctest --test-dir build --output-on-failure" end
      return nil
    end,
    format = function(p) return "clang-format -i " .. shell_quote(p) end,
    def_patterns = { "^%s*class%s+[%a_]", "^%s*struct%s+[%a_]", "^%s*namespace%s+[%a_]" },
  },
  {
    id = "c", name = "C", extensions = { "c", "h" },
    tab_size = 2, comment = "//", doc = "jsdoc",
    debug_print = function(p, v) return string.format('fprintf(stderr, "%s %s = %%d\\n", %s);', p, v, v) end,
    decl = function(n, e) return "int " .. n .. " = " .. e .. ";" end,
    wrap_try = c_wrap_if, wrap_if = c_wrap_if,
    run = function(p) return "cc -O2 " .. shell_quote(p) .. " -o /tmp/jot_run_c && /tmp/jot_run_c" end,
    format = function(p) return "clang-format -i " .. shell_quote(p) end,
    def_patterns = { "^%s*struct%s+[%a_]", "^%s*typedef%s+struct" },
  },
  {
    id = "lua", name = "Lua", extensions = { "lua" },
    tab_size = 2, comment = "--", doc = "lua",
    debug_print = function(p, v) return string.format('print("%s %s =", %s)', p, v, v) end,
    decl = function(n, e) return "local " .. n .. " = " .. e end,
    wrap_try = function(ind, step) return { ind .. "local ok, err = pcall(function()" }, { ind .. "end)", ind .. "if not ok then", ind .. step .. "error(err)", ind .. "end" } end,
    wrap_if = function(ind) return { ind .. "if condition then" }, { ind .. "end" } end,
    run = function(p) return "luajit " .. shell_quote(p) .. " 2>/dev/null || lua " .. shell_quote(p) end,
    test = function(p, root)
      local stem = fs.name(p):gsub("%.lua$", "")
      local probe = fs.join(fs.join(root, "test"), stem .. "_probe.py")
      if file_exists(probe) then return "python3 " .. shell_quote(probe) end
      return "lua " .. shell_quote(p)
    end,
    format = function(p) return "stylua " .. shell_quote(p) end,
    def_patterns = { "^%s*local%s+function%s+[%a_]", "^%s*function%s+[%a_]" },
  },
  {
    id = "zig", name = "Zig", extensions = { "zig", "zon" },
    tab_size = 4, comment = "//", doc = "triple_slash",
    debug_print = function(p, v) return string.format('std.debug.print("%s %s = {any}\\n", .{%s});', p, v, v) end,
    decl = function(n, e) return "const " .. n .. " = " .. e .. ";" end,
    wrap_try = function(ind, step) return { ind .. "if (" }, { ind .. ") |val| {", ind .. step .. "_ = val;", ind .. "} else |err| {", ind .. step .. "return err;", ind .. "}" } end,
    wrap_if = c_wrap_if,
    run = function(p) return "zig run " .. shell_quote(p) end,
    test = function(p, root)
      if file_exists(fs.join(root, "build.zig")) then return "zig build test" end
      return "zig test " .. shell_quote(p)
    end,
    format = function(p) return "zig fmt " .. shell_quote(p) end,
    def_patterns = { "^%s*pub%s+fn%s+[%a_]", "^%s*fn%s+[%a_]", "^%s*test%s+\"" },
  },
  {
    id = "java", name = "Java", extensions = { "java" },
    tab_size = 4, comment = "//", doc = "jsdoc",
    debug_print = function(p, v) return string.format('System.err.println("%s %s = " + (%s));', p, v, v) end,
    decl = function(n, e) return "var " .. n .. " = " .. e .. ";" end,
    wrap_try = function(ind) return { ind .. "try {" }, { ind .. "} catch (Exception err) {", ind .. "}" } end,
    wrap_if = c_wrap_if,
    run = function(p) return "java " .. shell_quote(p) end,
    test = function(_, root)
      if file_exists(fs.join(root, "gradlew")) then return "./gradlew test" end
      if file_exists(fs.join(root, "pom.xml")) then return "mvn test" end
      return "gradle test"
    end,
    format = function(p) return "google-java-format -i " .. shell_quote(p) end,
    def_patterns = { "^%s*public%s+class%s+[%a_]", "^%s*class%s+[%a_]", "^%s*interface%s+[%a_]", "^%s*record%s+[%a_]" },
  },
  {
    id = "kotlin", name = "Kotlin", extensions = { "kt", "kts" },
    tab_size = 4, comment = "//", doc = "jsdoc",
    debug_print = function(p, v) return string.format('System.err.println("%s %s = $%s")', p, v, v) end,
    decl = function(n, e) return "val " .. n .. " = " .. e end,
    wrap_try = function(ind) return { ind .. "try {" }, { ind .. "} catch (err: Exception) {", ind .. "}" } end,
    wrap_if = c_wrap_if,
    run = function(p) return "kotlin " .. shell_quote(p) end,
    test = function(_, root)
      if file_exists(fs.join(root, "gradlew")) then return "./gradlew test" end
      return "gradle test"
    end,
    format = function(p) return "ktfmt " .. shell_quote(p) end,
    def_patterns = { "^%s*fun%s+[%a_]", "^%s*suspend%s+fun%s+[%a_]", "^%s*class%s+[%a_]", "^%s*data%s+class%s+[%a_]", "^%s*object%s+[%a_]" },
  },
  {
    id = "swift", name = "Swift", extensions = { "swift" },
    tab_size = 4, comment = "//", doc = "triple_slash",
    debug_print = function(p, v) return string.format('print("%s %s = \\(%s)")', p, v, v) end,
    decl = function(n, e) return "let " .. n .. " = " .. e end,
    wrap_try = function(ind) return { ind .. "do {" }, { ind .. "} catch {", ind .. "}" } end,
    wrap_if = brace_wrap_if,
    run = function(p) return "swift " .. shell_quote(p) end,
    test = function() return "swift test" end,
    format = function(p) return "swift-format -i " .. shell_quote(p) end,
    def_patterns = { "^%s*func%s+[%a_]", "^%s*public%s+func%s+[%a_]", "^%s*struct%s+[%a_]", "^%s*class%s+[%a_]", "^%s*actor%s+[%a_]", "^%s*protocol%s+[%a_]" },
  },
  {
    id = "csharp", name = "C#", extensions = { "cs" },
    tab_size = 4, comment = "//", doc = "csharp",
    debug_print = function(p, v) return string.format('Console.Error.WriteLine($"%s %s = {%s}");', p, v, v) end,
    decl = function(n, e) return "var " .. n .. " = " .. e .. ";" end,
    wrap_try = function(ind) return { ind .. "try {" }, { ind .. "} catch (Exception err) {", ind .. "}" } end,
    wrap_if = c_wrap_if,
    run = function() return "dotnet run" end,
    test = function() return "dotnet test" end,
    format = function() return "dotnet format" end,
    def_patterns = { "^%s*public%s+class%s+[%a_]", "^%s*class%s+[%a_]", "^%s*record%s+[%a_]", "^%s*interface%s+[%a_]" },
  },
  {
    id = "php", name = "PHP", extensions = { "php" },
    tab_size = 4, comment = "//", doc = "jsdoc",
    debug_print = function(p, v) return string.format('error_log("%s %s = " . print_r(%s, true));', p, v, v) end,
    decl = function(n, e)
      local var = n:sub(1, 1) == "$" and n or ("$" .. n)
      return var .. " = " .. e .. ";"
    end,
    wrap_try = function(ind) return { ind .. "try {" }, { ind .. "} catch (\\Throwable $err) {", ind .. "}" } end,
    wrap_if = c_wrap_if,
    run = function(p) return "php " .. shell_quote(p) end,
    test = function(p, root)
      if file_exists(fs.join(root, "vendor/bin/pest")) then return "./vendor/bin/pest " .. shell_quote(p) end
      if file_exists(fs.join(root, "vendor/bin/phpunit")) then return "./vendor/bin/phpunit " .. shell_quote(p) end
      return "phpunit " .. shell_quote(p)
    end,
    format = function(p) return "php-cs-fixer fix " .. shell_quote(p) end,
    def_patterns = { "^%s*function%s+[%a_]", "^%s*public%s+function%s+[%a_]", "^%s*private%s+function%s+[%a_]", "^%s*protected%s+function%s+[%a_]", "^%s*class%s+[%a_]" },
  },
  {
    id = "ruby", name = "Ruby", extensions = { "rb", "rake", "gemspec" },
    tab_size = 2, comment = "#", doc = "ruby",
    debug_print = function(p, v) return string.format('warn "%s %s = #{%s.inspect}"', p, v, v) end,
    decl = function(n, e) return n .. " = " .. e end,
    wrap_try = function(ind, step) return { ind .. "begin" }, { ind .. "rescue StandardError => err", ind .. step .. "raise err", ind .. "end" } end,
    wrap_if = function(ind) return { ind .. "if condition" }, { ind .. "end" } end,
    run = function(p) return "ruby " .. shell_quote(p) end,
    test = function(p, root)
      if fs.name(p):match("_spec%.rb$") or file_exists(fs.join(root, "spec")) then
        return "bundle exec rspec " .. shell_quote(p) .. " 2>/dev/null || rspec " .. shell_quote(p)
      end
      return "ruby " .. shell_quote(p)
    end,
    format = function(p) return "rubocop -A " .. shell_quote(p) end,
    def_patterns = { "^%s*def%s+[%a_]", "^%s*class%s+[%a_]", "^%s*module%s+[%a_]" },
  },
  {
    id = "elixir", name = "Elixir", extensions = { "ex", "exs" },
    tab_size = 2, comment = "#", doc = "elixir",
    debug_print = function(p, v) return string.format('IO.inspect(%s, label: "%s %s")', v, p, v) end,
    decl = function(n, e) return n .. " = " .. e end,
    wrap_try = function(ind, step) return { ind .. "try do" }, { ind .. "rescue", ind .. step .. "err -> reraise err, __STACKTRACE__", ind .. "end" } end,
    wrap_if = function(ind) return { ind .. "if condition do" }, { ind .. "end" } end,
    run = function(p) return "elixir " .. shell_quote(p) end,
    test = function(p) return "mix test " .. shell_quote(p) end,
    format = function(p) return "mix format " .. shell_quote(p) end,
    def_patterns = { "^%s*def%s+[%a_]", "^%s*defp%s+[%a_]", "^%s*defmodule%s+[%a_]" },
  },
  {
    id = "dart", name = "Dart", extensions = { "dart" },
    tab_size = 2, comment = "//", doc = "triple_slash",
    debug_print = function(p, v) return string.format("print('%s %s = $%s');", p, v, v) end,
    decl = function(n, e) return "final " .. n .. " = " .. e .. ";" end,
    wrap_try = function(ind) return { ind .. "try {" }, { ind .. "} catch (err) {", ind .. "}" } end,
    wrap_if = c_wrap_if,
    run = function(p) return "dart run " .. shell_quote(p) end,
    test = function(p, root)
      if file_exists(fs.join(root, "pubspec.yaml")) then return "dart test " .. shell_quote(p) end
      return "dart test"
    end,
    format = function(p) return "dart format " .. shell_quote(p) end,
    def_patterns = { "^%s*class%s+[%a_]", "^%s*mixin%s+[%a_]", "^%s*extension%s+[%a_]" },
  },
  {
    id = "haskell", name = "Haskell", extensions = { "hs", "lhs" },
    tab_size = 2, comment = "--", doc = "haskell",
    debug_print = function(p, v) return string.format('Debug.Trace.trace ("%s %s = " ++ show (%s)) (%s)', p, v, v, v) end,
    decl = function(n, e) return "let " .. n .. " = " .. e end,
    wrap_try = function(ind) return { ind .. "do" }, {} end,
    wrap_if = function(ind, step) return { ind .. "if condition" }, { ind .. step .. "then undefined", ind .. step .. "else undefined" } end,
    run = function(p) return "runghc " .. shell_quote(p) end,
    test = function(_, root)
      if file_exists(fs.join(root, "stack.yaml")) then return "stack test" end
      return "cabal test"
    end,
    format = function(p) return "ormolu --mode inplace " .. shell_quote(p) end,
    def_patterns = { "^[%a_][%w_']*%s*::", "^%s*data%s+[%a_]", "^%s*newtype%s+[%a_]", "^%s*class%s+[%a_]" },
  },
  {
    id = "ocaml", name = "OCaml", extensions = { "ml", "mli" },
    tab_size = 2, comment = "(*", doc = "jsdoc",
    debug_print = function(p, v) return string.format('Printf.eprintf "%s %s = %%s\\n%%!" (Stdlib.string_of_int %s);', p, v, v) end,
    decl = function(n, e) return "let " .. n .. " = " .. e .. " in" end,
    wrap_try = function(ind) return { ind .. "try" }, { ind .. "with exn -> raise exn" } end,
    wrap_if = function(ind) return { ind .. "if condition then begin" }, { ind .. "end" } end,
    run = function(p) return "ocaml " .. shell_quote(p) end,
    test = function() return "dune runtest" end,
    format = function(p) return "ocamlformat -i " .. shell_quote(p) end,
    def_patterns = { "^%s*let%s+rec%s+[%a_]", "^%s*let%s+[%a_]", "^%s*module%s+[%a_]" },
  },
  {
    id = "scala", name = "Scala", extensions = { "scala", "sc" },
    tab_size = 2, comment = "//", doc = "jsdoc",
    debug_print = function(p, v) return string.format('System.err.println(s"%s %s = $%s")', p, v, v) end,
    decl = function(n, e) return "val " .. n .. " = " .. e end,
    wrap_try = function(ind, step) return { ind .. "try {" }, { ind .. "} catch {", ind .. step .. "case err: Throwable => throw err", ind .. "}" } end,
    wrap_if = c_wrap_if,
    run = function(p) return "scala-cli run " .. shell_quote(p) .. " 2>/dev/null || scala " .. shell_quote(p) end,
    test = function() return "sbt test" end,
    format = function(p) return "scalafmt " .. shell_quote(p) end,
    def_patterns = { "^%s*def%s+[%a_]", "^%s*class%s+[%a_]", "^%s*case%s+class%s+[%a_]", "^%s*object%s+[%a_]", "^%s*trait%s+[%a_]" },
  },
  {
    id = "gleam", name = "Gleam", extensions = { "gleam" },
    tab_size = 2, comment = "//", doc = "triple_slash",
    debug_print = function(p, v) return string.format('io.debug(#("%s %s", %s))', p, v, v) end,
    decl = function(n, e) return "let " .. n .. " = " .. e end,
    wrap_try = function(ind) return { ind .. "case result {" }, { ind .. "}" } end,
    wrap_if = function(ind) return { ind .. "case condition {" }, { ind .. "}" } end,
    run = function() return "gleam run" end,
    test = function() return "gleam test" end,
    format = function(p) return "gleam format " .. shell_quote(p) end,
    def_patterns = { "^%s*pub%s+fn%s+[%a_]", "^%s*fn%s+[%a_]", "^%s*pub%s+type%s+[%a_]", "^%s*type%s+[%a_]" },
  },
  {
    id = "odin", name = "Odin", extensions = { "odin" },
    tab_size = 4, comment = "//", doc = "go",
    debug_print = function(p, v) return string.format('fmt.eprintln("%s %s =", %s)', p, v, v) end,
    decl = function(n, e) return n .. " := " .. e end,
    wrap_try = brace_wrap_if, wrap_if = brace_wrap_if,
    run = function(p) return "odin run " .. shell_quote(p) .. " -file" end,
    test = function(p) return "odin test " .. shell_quote(fs.parent(p) or ".") end,
    def_patterns = { "^%s*[%a_][%w_]*%s*::%s*proc", "^%s*[%a_][%w_]*%s*::%s*struct" },
  },
  {
    id = "nim", name = "Nim", extensions = { "nim", "nims", "nimble" },
    tab_size = 2, comment = "#", doc = "python",
    debug_print = function(p, v) return string.format('stderr.writeLine("%s %s = ", %s)', p, v, v) end,
    decl = function(n, e) return "let " .. n .. " = " .. e end,
    wrap_try = function(ind, step) return { ind .. "try:" }, { ind .. "except CatchableError as err:", ind .. step .. "raise" } end,
    wrap_if = function(ind) return { ind .. "if condition:" }, {} end,
    run = function(p) return "nim c -r " .. shell_quote(p) end,
    test = function() return "nimble test" end,
    format = function(p) return "nph " .. shell_quote(p) end,
    def_patterns = { "^%s*proc%s+[%a_]", "^%s*func%s+[%a_]", "^%s*method%s+[%a_]", "^%s*template%s+[%a_]" },
  },
  {
    id = "shell", name = "Shell", extensions = { "sh", "bash", "zsh" },
    tab_size = 2, comment = "#", doc = "go",
    debug_print = function(p, v) return string.format('echo "%s %s=$%s" >&2', p, v, v) end,
    decl = function(n, e) return n .. "=" .. e end,
    wrap_try = function(ind) return { ind .. "if ! (" }, { ind .. "); then exit 1; fi" } end,
    wrap_if = function(ind) return { ind .. "if [ condition ]; then" }, { ind .. "fi" } end,
    run = function(p) return "bash " .. shell_quote(p) end,
    test = function(p) return "bash " .. shell_quote(p) end,
    format = function(p) return "shfmt -w " .. shell_quote(p) end,
    def_patterns = { "^%s*function%s+[%a_]", "^%s*[%a_][%w_]*%s*%(%)%s*{" },
  },
  {
    id = "fish", name = "Fish", extensions = { "fish" },
    tab_size = 4, comment = "#",
    debug_print = function(p, v) return string.format('echo "%s %s=$%s" >&2', p, v, v) end,
    decl = function(n, e) return "set -l " .. n .. " " .. e end,
    wrap_if = function(ind) return { ind .. "if test condition" }, { ind .. "end" } end,
    run = function(p) return "fish " .. shell_quote(p) end,
    format = function(p) return "fish_indent -w " .. shell_quote(p) end,
    def_patterns = { "^%s*function%s+[%a_]" },
  },
  {
    id = "powershell", name = "PowerShell", extensions = { "ps1", "psm1", "psd1" },
    tab_size = 4, comment = "#",
    debug_print = function(p, v) return string.format('Write-Host "%s %s = $%s"', p, v, v) end,
    decl = function(n, e) return "$" .. n .. " = " .. e end,
    wrap_try = c_wrap_try, wrap_if = c_wrap_if,
    run = function(p) return "pwsh -File " .. shell_quote(p) end,
    def_patterns = { "^%s*function%s+[%a_]", "^%s*class%s+[%a_]" },
  },
  {
    id = "perl", name = "Perl", extensions = { "pl", "pm" },
    tab_size = 4, comment = "#",
    debug_print = function(p, v) return string.format('warn "%s %s = $%s\\n";', p, v, v) end,
    decl = function(n, e) return "my $" .. n .. " = " .. e .. ";" end,
    wrap_if = c_wrap_if,
    run = function(p) return "perl " .. shell_quote(p) end,
    test = function(p) return "prove -v " .. shell_quote(p) end,
    def_patterns = { "^%s*sub%s+[%a_]", "^%s*package%s+[%a_]" },
  },
  {
    id = "julia", name = "Julia", extensions = { "jl" },
    tab_size = 4, comment = "#", doc = "python",
    debug_print = function(p, v) return string.format('@info "%s" %s', p, v) end,
    decl = function(n, e) return n .. " = " .. e end,
    wrap_try = function(ind) return { ind .. "try" }, { ind .. "catch err", ind .. "end" } end,
    wrap_if = function(ind) return { ind .. "if condition" }, { ind .. "end" } end,
    run = function(p) return "julia " .. shell_quote(p) end,
    test = function(p) return "julia " .. shell_quote(p) end,
    def_patterns = { "^%s*function%s+[%a_]", "^%s*struct%s+[%a_]", "^%s*module%s+[%a_]" },
  },
  {
    id = "r", name = "R", extensions = { "r" },
    tab_size = 2, comment = "#",
    debug_print = function(p, v) return string.format('message("%s %s = ", %s)', p, v, v) end,
    decl = function(n, e) return n .. " <- " .. e end,
    wrap_if = c_wrap_if,
    run = function(p) return "Rscript " .. shell_quote(p) end,
  },
  {
    id = "crystal", name = "Crystal", extensions = { "cr" },
    tab_size = 2, comment = "#", doc = "ruby",
    debug_print = function(p, v) return string.format('STDERR.puts "%s %s = #{%s.inspect}"', p, v, v) end,
    decl = function(n, e) return n .. " = " .. e end,
    wrap_try = function(ind) return { ind .. "begin" }, { ind .. "rescue err", ind .. "end" } end,
    wrap_if = function(ind) return { ind .. "if condition" }, { ind .. "end" } end,
    run = function(p) return "crystal run " .. shell_quote(p) end,
    test = function() return "crystal spec" end,
    format = function(p) return "crystal tool format " .. shell_quote(p) end,
    def_patterns = { "^%s*def%s+[%a_]", "^%s*class%s+[%a_]", "^%s*struct%s+[%a_]", "^%s*module%s+[%a_]" },
  },
  {
    id = "d", name = "D", extensions = { "d", "di" },
    tab_size = 4, comment = "//", doc = "jsdoc",
    debug_print = function(p, v) return string.format('stderr.writeln("%s %s = ", %s);', p, v, v) end,
    decl = function(n, e) return "const " .. n .. " = " .. e .. ";" end,
    wrap_try = function(ind) return { ind .. "try {" }, { ind .. "} catch (Exception err) {", ind .. "}" } end,
    wrap_if = c_wrap_if,
    run = function(p) return "rdmd " .. shell_quote(p) end,
    test = function() return "dub test" end,
  },
  {
    id = "clojure", name = "Clojure", extensions = { "clj", "cljs", "cljc", "edn" },
    tab_size = 2, comment = ";",
    debug_print = function(p, v) return string.format('(prn "%s %s" %s)', p, v, v) end,
    decl = function(n, e) return "(let [" .. n .. " " .. e .. "])" end,
    run = function(p) return "bb " .. shell_quote(p) .. " 2>/dev/null || clojure -M " .. shell_quote(p) end,
    def_patterns = { "^%s*%(defn%-?%s+", "^%s*%(defmacro%s+", "^%s*%(defrecord%s+" },
  },
  {
    id = "erlang", name = "Erlang", extensions = { "erl", "hrl" },
    tab_size = 4, comment = "%%",
    debug_print = function(p, v) return string.format('io:format(standard_error, "%s %s = ~p~n", [%s]),', p, v, v) end,
    decl = function(n, e) return n:sub(1, 1):upper() .. n:sub(2) .. " = " .. e .. "," end,
    test = function() return "rebar3 eunit" end,
  },
  {
    id = "nix", name = "Nix", extensions = { "nix" },
    tab_size = 2, comment = "#",
    debug_print = function(p, v) return string.format('builtins.trace "%s %s" (%s)', p, v, v) end,
    decl = function(n, e) return "let " .. n .. " = " .. e .. "; in" end,
    format = function(p) return "nixfmt " .. shell_quote(p) .. " 2>/dev/null || alejandra -q " .. shell_quote(p) end,
  },
  {
    id = "sql", name = "SQL", extensions = { "sql" },
    tab_size = 2, comment = "--",
    format = function(p) return "sql-formatter -o " .. shell_quote(p) .. " " .. shell_quote(p) end,
  },
  {
    id = "typst", name = "Typst", extensions = { "typ", "typst" },
    tab_size = 2, comment = "//",
    run = function(p) return "typst compile " .. shell_quote(p) end,
    format = function(p) return "typstyle -i " .. shell_quote(p) end,
  },
  {
    id = "vue", name = "Vue", extensions = { "vue" },
    tab_size = 2, comment = "//", doc = "jsdoc",
    debug_print = function(p, v) return string.format('console.log("%s %s =", %s);', p, v, v) end,
    decl = function(n, e) return "const " .. n .. " = " .. e .. ";" end,
    wrap_try = c_wrap_try, wrap_if = c_wrap_if,
    format = function(p) return "prettier --write " .. shell_quote(p) end,
  },
  {
    id = "svelte", name = "Svelte", extensions = { "svelte" },
    tab_size = 2, comment = "//", doc = "jsdoc",
    debug_print = function(p, v) return string.format('console.log("%s %s =", %s);', p, v, v) end,
    decl = function(n, e) return "const " .. n .. " = " .. e .. ";" end,
    wrap_try = c_wrap_try, wrap_if = c_wrap_if,
    format = function(p) return "prettier --write " .. shell_quote(p) end,
  },
  {
    id = "astro", name = "Astro", extensions = { "astro" },
    tab_size = 2, comment = "//", doc = "jsdoc",
    debug_print = function(p, v) return string.format('console.log("%s %s =", %s);', p, v, v) end,
    decl = function(n, e) return "const " .. n .. " = " .. e .. ";" end,
    wrap_try = c_wrap_try, wrap_if = c_wrap_if,
    format = function(p) return "prettier --write " .. shell_quote(p) end,
  },
  {
    id = "html", name = "HTML", extensions = { "html", "htm", "heex", "ejs", "erb", "hbs", "handlebars", "twig", "blade.php" },
    tab_size = 2, comment = "<!--",
    format = function(p) return "prettier --write " .. shell_quote(p) end,
  },
  {
    id = "css", name = "CSS / SCSS", extensions = { "css", "scss", "sass", "less" },
    tab_size = 2, comment = "//",
    format = function(p) return "prettier --write " .. shell_quote(p) end,
  },
  {
    id = "json", name = "JSON", extensions = { "json", "jsonc", "json5" },
    tab_size = 2, comment = "//",
    format = function(p) return "prettier --write " .. shell_quote(p) end,
  },
  {
    id = "yaml", name = "YAML", extensions = { "yaml", "yml" },
    tab_size = 2, comment = "#",
    format = function(p) return "prettier --write " .. shell_quote(p) end,
  },
  {
    id = "toml", name = "TOML", extensions = { "toml" },
    tab_size = 2, comment = "#",
    format = function(p) return "taplo fmt " .. shell_quote(p) end,
  },
  {
    id = "markdown", name = "Markdown", extensions = { "md", "markdown", "mdx" },
    tab_size = 2, comment = "<!--",
    format = function(p) return "prettier --write " .. shell_quote(p) end,
  },
  {
    id = "terraform", name = "Terraform / HCL", extensions = { "tf", "tfvars", "hcl", "tofu" },
    tab_size = 2, comment = "#",
    format = function(p) return "terraform fmt " .. shell_quote(p) end,
  },
  {
    id = "dockerfile", name = "Dockerfile", extensions = { "dockerfile" },
    tab_size = 2, comment = "#",
  },
  {
    id = "cmake", name = "CMake", extensions = { "cmake" },
    tab_size = 2, comment = "#",
  },
  {
    id = "make", name = "Makefile", extensions = { "mk", "make" },
    tab_size = 4, comment = "#",
  },
  {
    id = "just", name = "Justfile", extensions = { "just", "justfile" },
    tab_size = 4, comment = "#",
    format = function() return "just --fmt --unstable" end,
  },
}

for _, spec in ipairs(CATALOG) do
  M.register(spec)
end

-- Formatting helpers consumed by features/debug_print.lua, extract_var.lua, etc.
function M.debug_print(ft, prefix, var)
  local spec = M.get(ft)
  if spec and spec.debug_print then
    return spec.debug_print(prefix, var)
  end
  return string.format('print("%s %s =", %s)', prefix, var, var)
end

function M.decl(ft, indent, name, expr)
  local spec = M.get(ft)
  if spec and spec.decl then
    return indent .. spec.decl(name, expr)
  end
  return indent .. name .. " = " .. expr
end

function M.doc_style(ft)
  local spec = M.get(ft)
  return (spec and spec.doc) or "jsdoc"
end

function M.wrap_templates(kind, ft, ind, step)
  local spec = M.get(ft)
  if kind == "try" then
    if spec and spec.wrap_try then return spec.wrap_try(ind, step) end
    return c_wrap_try(ind, step)
  end
  if spec and spec.wrap_if then return spec.wrap_if(ind, step) end
  return c_wrap_if(ind, step)
end

function M.comment_prefix(ft)
  local spec = M.get(ft)
  local c = (spec and spec.comment) or "//"
  if c:sub(-1) == " " then return c end
  return c .. " "
end

function M.run_cmd(path, root)
  local spec = M.for_path(path)
  if spec and spec.run then
    local cmd, dir = spec.run(path, root)
    return cmd, dir or root
  end
  return nil, root
end

function M.test_cmd(path, root)
  local spec = M.for_path(path)
  if spec and spec.test then
    local cmd, dir = spec.test(path, root)
    return cmd, dir or root
  end
  return nil, root
end

function M.format_cmd(path, root)
  local spec = M.for_path(path)
  if spec and spec.format then
    local cmd, dir = spec.format(path, root)
    return cmd, dir or root
  end
  return nil, root
end

return M

end)()

package.loaded["jot.lib.langs"] = langs
if type(jot.lib) == "table" then
  jot.lib.langs = langs
end
jot.langs = langs

local function apply_lang_indent(buf)
  local spec = langs.for_buffer(buf)
  if not spec or not spec.tab_size then return end
  local ok_cur, cur = pcall(jot.buffer.get_option, "tab_size", buf)
  if ok_cur and cur ~= nil then return end
  pcall(jot.buffer.set_option, "tab_size", spec.tab_size, buf)
end

if jot.autocmd then
  jot.autocmd("BufOpen", function(ev)
    apply_lang_indent(ev and ev.buffer or nil)
  end)
end

jot.command("LangInfo", function()
  local buf = jot.buffer.current()
  local spec = langs.for_buffer(buf)
  if not spec then
    jot.notify("LangInfo: unknown language (" .. (jot.buffer.filetype(buf) or "plain") .. ")")
    return
  end
  local parts = {
    spec.name .. " [" .. spec.id .. "]",
    "indent=" .. tostring(spec.tab_size or 2),
    "comment=" .. tostring(spec.comment or "//"),
  }
  if spec.format then parts[#parts + 1] = "fmt" end
  if spec.run then parts[#parts + 1] = "run" end
  if spec.test then parts[#parts + 1] = "test" end
  jot.notify(table.concat(parts, " | "))
end, "Show detected language profile for current buffer")

jot.command("LangList", function()
  local all = langs.list()
  local names = {}
  for _, s in ipairs(all) do names[#names + 1] = s.id end
  jot.notify(string.format("%d languages: %s", #names, table.concat(names, ", ")))
end, "List all supported Lua language profiles")

local function format_current_file()
  local path = jot.buffer.current_file() or ""
  if path == "" then
    jot.notify("FormatFile: save buffer first")
    return false
  end
  local ok_ws, ws = pcall(jot.workspace.path)
  local root = (ok_ws and type(ws) == "string" and ws ~= "") and ws or "."
  local cmd, dir = langs.format_cmd(path, root)
  if not cmd then
    jot.notify("FormatFile: no formatter configured for " .. path)
    return false
  end
  pcall(jot.save)
  jot.job.capture(cmd .. " 2>&1", dir, function(res)
    if res and res.exit_code == 0 then
      pcall(jot.buffer.reload)
      jot.notify("Formatted with " .. cmd:match("^%S+"))
    else
      local out = (res and res.output or ""):match("^[^\n]+") or "formatter failed"
      jot.notify("FormatFile failed: " .. out)
    end
  end)
  return true
end

jot.command("FormatFile", format_current_file, "Format current file with language CLI formatter")
jot.keymap.set("n", "Space c Shift+F", format_current_file, "Format file (CLI)")
