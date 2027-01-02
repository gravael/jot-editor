-- Alternate / test file switcher (features/alternate.lua): jumps between
-- implementation and test or header/source pairs, bound to Space b a / :Alternate.

local fs = require("jot.lib.fs")

local function file_exists(path)
  if type(path) ~= "string" or path == "" then return false end
  local f = io.open(path, "r")
  if f then f:close(); return true end
  return false
end

local function workspace_root(file)
  local ok, ws = pcall(jot.workspace.path)
  if ok and type(ws) == "string" and ws ~= "" and ws ~= "." and fs.is_absolute(ws) then
    return fs.normalize(ws)
  end
  local p = fs.parent(file)
  return (p and p ~= "") and fs.normalize(p) or (os.getenv("PWD") or ".")
end

local function split_ext(name)
  local stem, ext = name:match("^(.+)%.([^%.]+)$")
  if stem then return stem, ext end
  return name, ""
end

local function unique_existing(candidates, self_path)
  local seen = { [fs.normalize(self_path)] = true }
  local out = {}
  for _, p in ipairs(candidates) do
    if type(p) == "string" and p ~= "" then
      local norm = fs.normalize(p)
      if not seen[norm] and file_exists(norm) then
        seen[norm] = true
        out[#out + 1] = norm
      end
    end
  end
  return out
end

local function find_alternates(path)
  local dir = fs.parent(path) or "."
  local name = fs.name(path)
  local stem, ext = split_ext(name)
  local root = workspace_root(path)
  local cands = {}

  local function add(p)
    cands[#cands + 1] = p
  end

  -- C / C++ header <-> source pairs.
  if ext == "cpp" or ext == "cc" or ext == "cxx" or ext == "c" then
    for _, hext in ipairs({ "h", "hpp", "hh", "hxx" }) do
      add(fs.join(dir, stem .. "." .. hext))
    end
  elseif ext == "h" or ext == "hpp" or ext == "hh" or ext == "hxx" then
    for _, sext in ipairs({ "cpp", "cc", "cxx", "c" }) do
      add(fs.join(dir, stem .. "." .. sext))
    end
  end

  -- JS / TS / Vue / Svelte / Astro source <-> .test / .spec pairs.
  if ext == "ts" or ext == "tsx" or ext == "js" or ext == "jsx"
      or ext == "vue" or ext == "svelte" or ext == "astro" then
    local base = stem:match("^(.+)%.test$") or stem:match("^(.+)%.spec$")
    if base then
      for _, e in ipairs({ ext, "ts", "tsx", "js", "jsx", "vue", "svelte", "astro" }) do
        add(fs.join(dir, base .. "." .. e))
        add(fs.join(fs.parent(dir) or dir, base .. "." .. e))
      end
    else
      local test_exts = (ext == "vue" or ext == "svelte" or ext == "astro") and { "ts", "js" } or { ext }
      for _, kind in ipairs({ "test", "spec" }) do
        for _, te in ipairs(test_exts) do
          add(fs.join(dir, stem .. "." .. kind .. "." .. te))
          add(fs.join(fs.join(dir, "__tests__"), stem .. "." .. kind .. "." .. te))
        end
      end
    end
  end

  -- Java / Kotlin / Scala / C# / PHP / Swift: Foo.<ext> <-> FooTest / FooTests / FooSpec.
  if ext == "java" or ext == "kt" or ext == "scala" or ext == "cs" or ext == "php" or ext == "swift" then
    local base = stem:match("^(.+)Tests$") or stem:match("^(.+)Test$") or stem:match("^(.+)Spec$")
    if base then
      add(fs.join(dir, base .. "." .. ext))
      local main_dir = dir:gsub("/test/", "/main/"):gsub("/tests/", "/src/")
      add(fs.join(main_dir, base .. "." .. ext))
    else
      local test_dir = dir:gsub("/main/", "/test/"):gsub("/src/", "/tests/")
      for _, suf in ipairs({ "Test", "Tests", "Spec" }) do
        add(fs.join(dir, stem .. suf .. "." .. ext))
        add(fs.join(test_dir, stem .. suf .. "." .. ext))
      end
    end
  end

  -- Ruby: foo.rb <-> foo_spec.rb / foo_test.rb.
  if ext == "rb" then
    local base = stem:match("^(.+)_spec$") or stem:match("^(.+)_test$")
    if base then
      add(fs.join(dir, base .. ".rb"))
      add(fs.join(fs.join(root, "lib"), base .. ".rb"))
      add(fs.join(fs.join(root, "app"), base .. ".rb"))
    else
      add(fs.join(dir, stem .. "_spec.rb"))
      add(fs.join(dir, stem .. "_test.rb"))
      add(fs.join(fs.join(root, "spec"), stem .. "_spec.rb"))
      add(fs.join(fs.join(root, "test"), stem .. "_test.rb"))
    end
  end

  -- Elixir: lib/foo.ex <-> test/foo_test.exs.
  if ext == "ex" then
    add(fs.join(fs.join(root, "test"), stem .. "_test.exs"))
    add(fs.join(dir:gsub("/lib", "/test"), stem .. "_test.exs"))
  elseif ext == "exs" and stem:match("_test$") then
    local base = stem:gsub("_test$", "")
    add(fs.join(fs.join(root, "lib"), base .. ".ex"))
    add(fs.join(dir:gsub("/test", "/lib"), base .. ".ex"))
  end

  -- Dart / Zig / Gleam / Haskell / OCaml.
  if ext == "dart" or ext == "zig" or ext == "gleam" then
    local base = stem:match("^(.+)_test$")
    if base then
      add(fs.join(dir, base .. "." .. ext))
      add(fs.join(fs.join(root, "lib"), base .. "." .. ext))
      add(fs.join(fs.join(root, "src"), base .. "." .. ext))
    else
      add(fs.join(dir, stem .. "_test." .. ext))
      add(fs.join(fs.join(root, "test"), stem .. "_test." .. ext))
    end
  elseif ext == "hs" then
    local base = stem:match("^(.+)Spec$")
    if base then
      add(fs.join(fs.join(root, "src"), base .. ".hs"))
    else
      add(fs.join(fs.join(root, "test"), stem .. "Spec.hs"))
    end
  elseif ext == "ml" then
    add(fs.join(dir, stem .. ".mli"))
  elseif ext == "mli" then
    add(fs.join(dir, stem .. ".ml"))
  end

  -- Python source <-> test_<name>.py / <name>_test.py / <name>_probe.py.
  if ext == "py" then
    local base = stem:match("^test_(.+)$") or stem:match("^(.+)_test$") or stem:match("^(.+)_probe$")
    if base then
      add(fs.join(dir, base .. ".py"))
      add(fs.join(root, base .. ".py"))
      add(fs.join(fs.join(root, "src"), base .. ".py"))
      add(fs.join(fs.join(root, "runtime/lua/features"), base .. ".lua"))
    else
      add(fs.join(dir, "test_" .. stem .. ".py"))
      add(fs.join(dir, stem .. "_test.py"))
      add(fs.join(fs.join(root, "tests"), "test_" .. stem .. ".py"))
      add(fs.join(fs.join(root, "test"), "test_" .. stem .. ".py"))
      add(fs.join(fs.join(root, "test"), stem .. "_test.py"))
      add(fs.join(fs.join(root, "test"), stem .. "_probe.py"))
    end
  end

  -- Go source <-> _test.go.
  if ext == "go" then
    local base = stem:match("^(.+)_test$")
    if base then
      add(fs.join(dir, base .. ".go"))
    else
      add(fs.join(dir, stem .. "_test.go"))
    end
  end

  -- Rust source <-> tests/<name>.rs.
  if ext == "rs" then
    add(fs.join(fs.join(root, "tests"), stem .. ".rs"))
    add(fs.join(fs.join(root, "src"), stem .. ".rs"))
  end

  -- Lua feature <-> test/<name>_probe.py or test/<name>_spec.lua.
  if ext == "lua" then
    local base = stem:match("^(.+)_spec$") or stem:match("^(.+)_test$")
    if base then
      add(fs.join(dir, base .. ".lua"))
      add(fs.join(fs.join(root, "runtime/lua/features"), base .. ".lua"))
    else
      add(fs.join(fs.join(root, "test"), stem .. "_probe.py"))
      add(fs.join(dir, stem .. "_spec.lua"))
      add(fs.join(fs.join(root, "test"), stem .. "_spec.lua"))
    end
  end

  return unique_existing(cands, path)
end

local function switch_alternate()
  local path = jot.buffer.current_file()
  if type(path) ~= "string" or path == "" then
    jot.notify("Alternate: buffer has no file path")
    return false
  end
  local matches = find_alternates(path)
  if #matches == 0 then
    jot.notify("Alternate: no matching file for " .. fs.name(path))
    return false
  end
  if #matches == 1 then
    jot.file.open(matches[1])
    pcall(jot.editor.request_redraw)
    return true
  end
  local items = {}
  for _, p in ipairs(matches) do
    items[#items + 1] = { label = fs.name(p), detail = p, value = p }
  end
  jot.show_picker("Alternate Files", function() return items end, function(chosen)
    if type(chosen) == "string" and chosen ~= "" then
      jot.file.open(chosen)
      pcall(jot.editor.request_redraw)
    end
  end)
  return true
end

jot.command("Alternate", switch_alternate, "Switch between implementation and test/header file")
jot.keymap.set("n", "Space b a", switch_alternate, "Alternate / test file")

jot.alternate = {
  switch = switch_alternate,
  find = find_alternates,
}

return jot.alternate
