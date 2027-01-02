-- Docstring / comment stub generator (features/docgen.lua): parses the
-- function signature on the cursor line and inserts a formatted JSDoc,
-- Python docstring, Doxygen, Rustdoc, Go doc, or EmmyLua block above it.

local langs = require("jot.lib.langs")

local function trim(s)
  return (s:gsub("^%s+", ""):gsub("%s+$", ""))
end

local function parse_params(raw)
  local params = {}
  if not raw or trim(raw) == "" then return params end
  local depth = 0
  local start = 1
  for i = 1, #raw do
    local ch = raw:sub(i, i)
    if ch == "(" or ch == "[" or ch == "{" or ch == "<" then
      depth = depth + 1
    elseif ch == ")" or ch == "]" or ch == "}" or ch == ">" then
      depth = math.max(0, depth - 1)
    elseif ch == "," and depth == 0 then
      local seg = trim(raw:sub(start, i - 1))
      if seg ~= "" then params[#params + 1] = seg end
      start = i + 1
    end
  end
  local tail = trim(raw:sub(start))
  if tail ~= "" then params[#params + 1] = tail end

  local names = {}
  for _, p in ipairs(params) do
    -- Strip default values (`= ...`) and TS/Python/Rust type annotations (`: ...`).
    local clean = p:gsub("%s*=.*$", "")
    if clean:find(":", 1, true) then
      clean = trim(clean:match("^([^:]+)"))
    else
      -- C/C++/Go style `const std::string &name` -> take last identifier.
      clean = clean:match("([%a_][%w_]*)%s*$") or clean
    end
    clean = clean:gsub("^[%*&%.]+", "")
    if clean ~= "" and clean ~= "self" and clean ~= "cls" and clean ~= "void" then
      names[#names + 1] = clean
    end
  end
  return names
end

local function extract_signature(line)
  local name, args = line:match("([%a_][%w_]*)%s*%(([^%)]*)%)")
  if not name then return nil, {} end
  return name, parse_params(args)
end

local function build_doc(ft, indent, name, params)
  local style = langs.doc_style(ft)
  local out = {}
  if style == "python" then
    local inner = indent .. "    "
    out[#out + 1] = inner .. '"""' .. name .. "."
    if #params > 0 then
      out[#out + 1] = ""
      out[#out + 1] = inner .. "Args:"
      for _, p in ipairs(params) do
        out[#out + 1] = inner .. "    " .. p .. ": "
      end
    end
    out[#out + 1] = inner .. '"""'
    return out, "below"
  elseif style == "lua" then
    out[#out + 1] = indent .. "--- " .. name
    for _, p in ipairs(params) do
      out[#out + 1] = indent .. "---@param " .. p .. " any"
    end
    out[#out + 1] = indent .. "---@return any"
    return out, "above"
  elseif style == "rust" or style == "triple_slash" then
    out[#out + 1] = indent .. "/// " .. name
    if #params > 0 then
      out[#out + 1] = indent .. "///"
      for _, p in ipairs(params) do
        out[#out + 1] = indent .. "/// * `" .. p .. "` - "
      end
    end
    return out, "above"
  elseif style == "csharp" then
    out[#out + 1] = indent .. "/// <summary>" .. name .. "</summary>"
    for _, p in ipairs(params) do
      out[#out + 1] = indent .. '/// <param name="' .. p .. '"></param>'
    end
    out[#out + 1] = indent .. "/// <returns></returns>"
    return out, "above"
  elseif style == "elixir" then
    out[#out + 1] = indent .. '@doc """'
    out[#out + 1] = indent .. name .. "."
    out[#out + 1] = indent .. '"""'
    return out, "above"
  elseif style == "ruby" then
    out[#out + 1] = indent .. "# " .. name
    for _, p in ipairs(params) do
      out[#out + 1] = indent .. "# @param " .. p .. " [Object]"
    end
    out[#out + 1] = indent .. "# @return [Object]"
    return out, "above"
  elseif style == "haskell" then
    out[#out + 1] = indent .. "-- | " .. name
    return out, "above"
  elseif style == "go" then
    out[#out + 1] = indent .. "// " .. name .. " "
    return out, "above"
  else
    -- JS / TS / C / C++ / Java / Kotlin / PHP / Scala / D: JSDoc / Doxygen style.
    out[#out + 1] = indent .. "/**"
    out[#out + 1] = indent .. " * " .. name
    for _, p in ipairs(params) do
      out[#out + 1] = indent .. " * @param " .. p .. " "
    end
    out[#out + 1] = indent .. " * @returns "
    out[#out + 1] = indent .. " */"
    return out, "above"
  end
end

local function generate_doc_stub()
  local buf = jot.buffer.current()
  if not buf then return false end
  local row = select(1, jot.buffer.cursor()) or 1
  local line = jot.buffer.get_line(row, buf) or ""
  local name, params = extract_signature(line)
  if not name then
    jot.notify("DocStub: no function signature on cursor line")
    return false
  end
  local indent = line:match("^(%s*)") or ""
  local ft = jot.buffer.filetype(buf) or ""
  local doc_lines, placement = build_doc(ft, indent, name, params)
  if placement == "below" then
    jot.buffer.set_lines(row + 1, row, doc_lines, buf)
    jot.cursor.set(row + 1, #doc_lines[1] + 1)
  else
    jot.buffer.set_lines(row, row - 1, doc_lines, buf)
    jot.cursor.set(row, #indent + 1)
  end
  return true
end

jot.command("DocStub", generate_doc_stub, "Generate doc comment stub for function on cursor line")
jot.keymap.set("n", "Space c Shift+D", generate_doc_stub, "Generate doc comment")

jot.docgen = {
  generate = generate_doc_stub,
}

return jot.docgen
