-- Encoding & line transforms (features/encode_tools.lua): Base64 encode/decode,
-- URL percent encode/decode, reverse lines, and line numbering.

local B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"

local function b64_encode(data)
  local bits = data:gsub(".", function(x)
    local r, b = "", x:byte()
    for i = 8, 1, -1 do
      r = r .. (b % 2 ^ i - b % 2 ^ (i - 1) > 0 and "1" or "0")
    end
    return r
  end) .. "0000"
  local encoded = bits:gsub("%d%d%d?%d?%d?%d?", function(x)
    if #x < 6 then return "" end
    local c = 0
    for i = 1, 6 do
      c = c + (x:sub(i, i) == "1" and 2 ^ (6 - i) or 0)
    end
    return B64:sub(c + 1, c + 1)
  end)
  local pad = ({ "", "==", "=" })[#data % 3 + 1]
  return encoded .. pad
end

local function b64_decode(data)
  local clean = data:gsub("[^" .. B64 .. "=]", "")
  local bits = clean:gsub(".", function(x)
    if x == "=" then return "" end
    local idx = B64:find(x, 1, true)
    if not idx then return "" end
    local f = idx - 1
    local r = ""
    for i = 6, 1, -1 do
      r = r .. (f % 2 ^ i - f % 2 ^ (i - 1) > 0 and "1" or "0")
    end
    return r
  end)
  return (bits:gsub("%d%d%d?%d?%d?%d?%d?%d?", function(x)
    if #x ~= 8 then return "" end
    local c = 0
    for i = 1, 8 do
      c = c + (x:sub(i, i) == "1" and 2 ^ (8 - i) or 0)
    end
    return string.char(c)
  end))
end

local function url_encode(s)
  return (s:gsub("([^%w%-_%.~])", function(c)
    return string.format("%%%02X", c:byte())
  end))
end

local function url_decode(s)
  return (s:gsub("+", " "):gsub("%%(%x%x)", function(h)
    return string.char(tonumber(h, 16))
  end))
end

local function transform_selection_or_line(fn, label)
  local sel = jot.buffer.get_selection()
  if type(sel) == "string" and sel ~= "" then
    local out = fn(sel)
    jot.buffer.replace_selection(out)
    jot.notify(label .. " applied to selection")
    return true
  end
  local buf = jot.buffer.current()
  if not buf then return false end
  local row = select(1, jot.buffer.cursor()) or 1
  local line = jot.buffer.get_line(row, buf) or ""
  if line == "" then return false end
  jot.buffer.set_line(row, fn(line), buf)
  jot.notify(label .. " applied to line")
  return true
end

local function target_range(buf)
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

local function reverse_lines()
  local buf = jot.buffer.current()
  if not buf then return false end
  local s, e = target_range(buf)
  if not s or e <= s then return false end
  local out = {}
  for r = e, s, -1 do
    out[#out + 1] = jot.buffer.get_line(r, buf) or ""
  end
  jot.buffer.set_lines(s, e, out, buf)
  pcall(jot.buffer.clear_selection, buf)
  jot.notify(string.format("Reversed %d lines", #out))
  return true
end

local function number_lines()
  local buf = jot.buffer.current()
  if not buf then return false end
  local s, e = target_range(buf)
  if not s then return false end
  local out = {}
  for r = s, e do
    local idx = r - s + 1
    out[#out + 1] = string.format("%d. %s", idx, jot.buffer.get_line(r, buf) or "")
  end
  jot.buffer.set_lines(s, e, out, buf)
  pcall(jot.buffer.clear_selection, buf)
  jot.notify(string.format("Numbered %d lines", #out))
  return true
end

jot.command("Base64Encode", function() transform_selection_or_line(b64_encode, "Base64Encode") end, "Base64-encode selection or line")
jot.command("Base64Decode", function() transform_selection_or_line(b64_decode, "Base64Decode") end, "Base64-decode selection or line")
jot.command("UrlEncode", function() transform_selection_or_line(url_encode, "UrlEncode") end, "URL-encode selection or line")
jot.command("UrlDecode", function() transform_selection_or_line(url_decode, "UrlDecode") end, "URL-decode selection or line")
jot.command("ReverseLines", reverse_lines, "Reverse line order in selection or buffer")
jot.command("NumberLines", number_lines, "Prefix selection or buffer lines with 1., 2., ...")

jot.encode_tools = {
  b64_encode = b64_encode,
  b64_decode = b64_decode,
  url_encode = url_encode,
  url_decode = url_decode,
  reverse_lines = reverse_lines,
  number_lines = number_lines,
}

return jot.encode_tools
