-- Text & JSON tools (features/text_tools.lua): pretty-print/minify JSON and
-- sort/dedupe lines on a visual selection or whole buffer.

local json = require("jot.lib.json")

local function escape_json_str(s)
  local map = {
    ['"'] = '\\"',
    ['\\'] = '\\\\',
    ['\b'] = '\\b',
    ['\f'] = '\\f',
    ['\n'] = '\\n',
    ['\r'] = '\\r',
    ['\t'] = '\\t',
  }
  return '"' .. s:gsub('[%z\1-\31\\"]', function(c)
    return map[c] or string.format("\\u%04x", c:byte())
  end) .. '"'
end

local function is_array(t)
  local count = 0
  local max_k = 0
  for k in pairs(t) do
    if type(k) ~= "number" or k < 1 or math.floor(k) ~= k then
      return false
    end
    count = count + 1
    if k > max_k then max_k = k end
  end
  return count > 0 and max_k == count
end

local function pretty_json(val, indent, depth)
  local tv = type(val)
  if val == nil then return "null" end
  if tv == "boolean" then return val and "true" or "false" end
  if tv == "number" then return tostring(val) end
  if tv == "string" then return escape_json_str(val) end
  if tv ~= "table" then return "null" end

  local pad = string.rep(" ", indent * depth)
  local inner_pad = string.rep(" ", indent * (depth + 1))

  if is_array(val) then
    local parts = {}
    for i = 1, #val do
      parts[i] = inner_pad .. pretty_json(val[i], indent, depth + 1)
    end
    return "[\n" .. table.concat(parts, ",\n") .. "\n" .. pad .. "]"
  end

  local keys = {}
  for k in pairs(val) do
    if type(k) == "string" then
      keys[#keys + 1] = k
    end
  end
  if #keys == 0 then
    return "{}"
  end
  table.sort(keys)
  local parts = {}
  for i, k in ipairs(keys) do
    parts[i] = inner_pad .. escape_json_str(k) .. ": " .. pretty_json(val[k], indent, depth + 1)
  end
  return "{\n" .. table.concat(parts, ",\n") .. "\n" .. pad .. "}"
end

local function target_line_range(buf)
  local sel = jot.buffer.selection(buf)
  if type(sel) == "table" and sel.active then
    local s = math.min(sel.start_line or 1, sel.end_line or 1)
    local e = math.max(sel.start_line or 1, sel.end_line or 1)
    if e >= s then return s, e end
  end
  local total = jot.buffer.line_count(buf)
  if total < 1 then return nil, nil end
  return 1, total
end

local function split_lines(text)
  local out = {}
  for line in (text .. "\n"):gmatch("(.-)\n") do
    out[#out + 1] = line
  end
  return out
end

local function format_json(minify)
  local buf = jot.buffer.current()
  if not buf then return false end
  local s, e = target_line_range(buf)
  if not s then return false end

  local src = {}
  for r = s, e do
    src[#src + 1] = jot.buffer.get_line(r, buf) or ""
  end
  local raw = table.concat(src, "\n")
  local ok, parsed = pcall(json.decode, raw)
  if not ok then
    jot.notify("JsonFormat: invalid JSON")
    return false
  end

  local formatted
  if minify then
    local enc_ok, compact = pcall(json.encode, parsed)
    if not enc_ok or type(compact) ~= "string" then
      jot.notify("JsonMinify: encode failed")
      return false
    end
    formatted = compact
  else
    formatted = pretty_json(parsed, 2, 0)
  end

  jot.buffer.set_lines(s, e, split_lines(formatted), buf)
  pcall(jot.buffer.clear_selection, buf)
  jot.notify(minify and "JSON minified" or "JSON formatted")
  return true
end

local function sort_lines(reverse)
  local buf = jot.buffer.current()
  if not buf then return false end
  local s, e = target_line_range(buf)
  if not s or e <= s then
    jot.notify("SortLines: need at least 2 lines")
    return false
  end
  local lines = {}
  for r = s, e do
    lines[#lines + 1] = jot.buffer.get_line(r, buf) or ""
  end
  table.sort(lines, function(a, b)
    if reverse then return a > b end
    return a < b
  end)
  jot.buffer.set_lines(s, e, lines, buf)
  pcall(jot.buffer.clear_selection, buf)
  jot.notify(string.format("Sorted %d lines%s", #lines, reverse and " (desc)" or ""))
  return true
end

local function unique_lines()
  local buf = jot.buffer.current()
  if not buf then return false end
  local s, e = target_line_range(buf)
  if not s or e <= s then return false end
  local seen = {}
  local out = {}
  local removed = 0
  for r = s, e do
    local l = jot.buffer.get_line(r, buf) or ""
    if not seen[l] then
      seen[l] = true
      out[#out + 1] = l
    else
      removed = removed + 1
    end
  end
  if removed == 0 then
    jot.notify("UniqueLines: no duplicates")
    return true
  end
  jot.buffer.set_lines(s, e, out, buf)
  pcall(jot.buffer.clear_selection, buf)
  jot.notify(string.format("Removed %d duplicate line%s", removed, removed == 1 and "" or "s"))
  return true
end

jot.command("JsonFormat", function() format_json(false) end, "Pretty-print JSON in buffer or selection")
jot.command("JsonMinify", function() format_json(true) end, "Minify JSON in buffer or selection")
jot.command("SortLines", function(arg)
  sort_lines(type(arg) == "string" and arg:lower():find("desc") ~= nil)
end, "Sort lines in selection or buffer")
jot.command("UniqueLines", unique_lines, "Remove duplicate lines in selection or buffer")

jot.keymap.set({ "n", "v" }, "Space s o", function() sort_lines(false) end, "Sort lines")

jot.text_tools = {
  json_format = function() return format_json(false) end,
  json_minify = function() return format_json(true) end,
  sort_lines = sort_lines,
  unique_lines = unique_lines,
}

return jot.text_tools
