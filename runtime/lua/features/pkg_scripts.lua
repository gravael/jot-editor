-- Project script runner picker (features/pkg_scripts.lua): discovers runnable
-- scripts from package.json, Makefile, Justfile, and Cargo.toml, then executes
-- the selected command in the QuickTest runner float, Space r p / :RunScript.

local fs = require("jot.lib.fs")
local json = require("jot.lib.json")

local function read_text(path)
  local ok, raw = pcall(jot.file.read, path)
  if ok and type(raw) == "string" then return raw end
  return nil
end

local function resolve_root()
  local ok, ws = pcall(jot.workspace.path)
  if ok and type(ws) == "string" and ws ~= "" and ws ~= "." and fs.is_absolute(ws) then
    return fs.normalize(ws)
  end
  local ok2, file = pcall(jot.buffer.current_file)
  if ok2 and type(file) == "string" and file ~= "" and fs.is_absolute(file) then
    local p = fs.parent(file)
    if p and p ~= "" then return fs.normalize(p) end
  end
  return os.getenv("PWD") or "."
end

local function discover_scripts(root)
  local items = {}

  -- 1. package.json scripts
  local pkg_raw = read_text(fs.join(root, "package.json"))
  if pkg_raw then
    local ok, pkg = pcall(json.decode, pkg_raw)
    if ok and type(pkg) == "table" and type(pkg.scripts) == "table" then
      local names = {}
      for k in pairs(pkg.scripts) do names[#names + 1] = k end
      table.sort(names)
      for _, k in ipairs(names) do
        items[#items + 1] = {
          label = "npm: " .. k,
          detail = tostring(pkg.scripts[k]),
          value = "npm run " .. k,
        }
      end
    end
  end

  -- 2. Makefile targets
  local mk_raw = read_text(fs.join(root, "Makefile")) or read_text(fs.join(root, "makefile"))
  if mk_raw then
    local seen = {}
    for line in (mk_raw .. "\n"):gmatch("(.-)\n") do
      local target = line:match("^([%a%d_%-%./]+)%s*:")
      if target and not target:match("^%.") and not seen[target] then
        seen[target] = true
        items[#items + 1] = {
          label = "make: " .. target,
          detail = "make " .. target,
          value = "make " .. target,
        }
      end
    end
  end

  -- 3. Justfile recipes
  local just_raw = read_text(fs.join(root, "justfile")) or read_text(fs.join(root, "Justfile"))
  if just_raw then
    local seen = {}
    for line in (just_raw .. "\n"):gmatch("(.-)\n") do
      local recipe = line:match("^([%a_][%w_%-]*)%s*:")
      if recipe and not seen[recipe] then
        seen[recipe] = true
        items[#items + 1] = {
          label = "just: " .. recipe,
          detail = "just " .. recipe,
          value = "just " .. recipe,
        }
      end
    end
  end

  -- 4. Cargo.toml presets
  if read_text(fs.join(root, "Cargo.toml")) then
    for _, sub in ipairs({ "check", "build", "test", "clippy", "run" }) do
      items[#items + 1] = {
        label = "cargo: " .. sub,
        detail = "cargo " .. sub,
        value = "cargo " .. sub,
      }
    end
  end

  return items
end

local function open_scripts()
  local root = resolve_root()
  local items = discover_scripts(root)
  if #items == 0 then
    jot.notify("RunScript: no package.json, Makefile, Justfile, or Cargo.toml scripts found")
    return false
  end
  jot.show_picker("Project Scripts", function() return items end, function(cmd)
    if type(cmd) == "string" and cmd ~= "" then
      if jot.quick_test and type(jot.quick_test.run) == "function" then
        jot.quick_test.run(cmd)
      else
        jot.job.run(cmd, root, cmd)
      end
    end
  end)
  return true
end

jot.command("RunScript", open_scripts, "Pick and run a project script from package.json/Makefile/Justfile/Cargo")
jot.keymap.set("n", "Space r p", open_scripts, "Project scripts")

jot.pkg_scripts = {
  open = open_scripts,
  discover = discover_scripts,
}

return jot.pkg_scripts
