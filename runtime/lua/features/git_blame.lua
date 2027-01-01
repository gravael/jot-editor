-- Inline git blame (features/git_blame.lua): renders muted EOL virtual text
-- for the cursor line via async `git blame --porcelain`, debounced and cached.

local DEBOUNCE_MS = 320
local PRIORITY = 20
local MAX_CACHE = 256

local enabled = true
local cache = {}
local cache_size = 0
local active_dec = { buf = nil, id = nil, key = "" }
local req_seq = 0
local pending_timer = false
local safe_mode = os.getenv("JOT_SAFE_MODE")
local default_off = safe_mode and safe_mode ~= "" and safe_mode ~= "0"
if default_off then
  enabled = false
end

local function shell_quote(s)
  return "'" .. tostring(s):gsub("'", "'\\''") .. "'"
end

local function dirname(path)
  local d = path:match("^(.*)[/\\][^/\\]*$")
  return d or "."
end

local function rel_age(ts)
  local t = tonumber(ts)
  if not t then
    return ""
  end
  local diff = math.max(0, os.time() - t)
  if diff < 60 then return "just now" end
  if diff < 3600 then return math.floor(diff / 60) .. "m ago" end
  if diff < 86400 then return math.floor(diff / 3600) .. "h ago" end
  if diff < 86400 * 30 then return math.floor(diff / 86400) .. "d ago" end
  if diff < 86400 * 365 then return math.floor(diff / (86400 * 30)) .. "mo ago" end
  return math.floor(diff / (86400 * 365)) .. "y ago"
end

local function parse_porcelain(output)
  if type(output) ~= "string" or #output == 0 then
    return nil
  end
  local sha = output:match("^([0-9a-f]+)")
  local author = output:match("\nauthor ([^\n]+)")
  local author_time = output:match("\nauthor%-time (%d+)")
  local summary = output:match("\nsummary ([^\n]+)")
  if sha and sha:match("^0+$") then
    return "  \xee\x82\xa0 Not Committed Yet", true
  end
  if not author then
    return nil, false
  end
  local age = rel_age(author_time)
  local text = "  \xee\x82\xa0 " .. author
  if age ~= "" then
    text = text .. ", " .. age
  end
  if summary and summary ~= "" then
    text = text .. " - " .. summary
  end
  if #text > 78 then
    text = text:sub(1, 75) .. "..."
  end
  return text, false
end

local function parse_hex(s)
  if type(s) ~= "string" then
    return nil
  end
  local r, g, b = s:match("^#(%x%x)(%x%x)(%x%x)")
  if not r then
    return nil
  end
  return { tonumber(r, 16), tonumber(g, 16), tonumber(b, 16) }
end

local function to_hex(c)
  local function clamp(v)
    return math.max(0, math.min(255, math.floor(v + 0.5)))
  end
  return string.format("#%02x%02x%02x", clamp(c[1]), clamp(c[2]), clamp(c[3]))
end

local function blend(a, b, t)
  return {
    a[1] * t + b[1] * (1 - t),
    a[2] * t + b[2] * (1 - t),
    a[3] * t + b[3] * (1 - t),
  }
end

local function rgb_dist(a, b)
  local dr, dg, db = a[1] - b[1], a[2] - b[2], a[3] - b[3]
  return math.sqrt(dr * dr + dg * dg + db * db)
end

-- Derive a hue-separated git blame foreground (and subtle pill background when
-- the theme sets an opaque background) so blame text never blends into comments.
local function blame_colors(uncommitted)
  local normal, comment, info, warn = {}, {}, {}, {}
  pcall(function() normal = jot.theme.get("normal") or {} end)
  pcall(function() comment = jot.theme.get("comment") or {} end)
  pcall(function() info = jot.theme.get("diagnostic_info") or {} end)
  pcall(function() warn = jot.theme.get("diagnostic_warning") or {} end)

  local bg = parse_hex(normal.bg) or { 24, 24, 28 }
  local luma = 0.299 * bg[1] + 0.587 * bg[2] + 0.114 * bg[3]
  local light = luma > 140
  local comment_fg = parse_hex(comment.fg) or (light and { 120, 120, 120 } or { 127, 127, 127 })

  local accent
  if uncommitted then
    accent = parse_hex(warn.fg) or (light and { 180, 115, 20 } or { 229, 181, 103 })
  else
    accent = parse_hex(info.fg) or (light and { 25, 120, 145 } or { 86, 182, 194 })
  end

  local fg = blend(accent, bg, light and 0.78 or 0.72)
  if rgb_dist(fg, comment_fg) < 85 then
    local alt = uncommitted
      and (light and { 184, 74, 74 } or { 224, 122, 122 })
      or (light and { 107, 83, 168 } or { 165, 148, 232 })
    fg = blend(alt, bg, 0.80)
  end

  local virt_bg = nil
  local raw_palette = {}
  pcall(function() raw_palette = jot.theme.palette() or {} end)
  if type(raw_palette.normal) == "table" and type(raw_palette.normal.bg) == "number"
      and raw_palette.normal.bg >= 0 then
    virt_bg = to_hex(blend(accent, bg, 0.13))
  end

  return to_hex(fg), virt_bg
end

local function clear_active()
  if active_dec.buf and active_dec.id then
    pcall(jot.decoration.delete, active_dec.buf, active_dec.id)
  end
  active_dec.buf = nil
  active_dec.id = nil
  active_dec.key = ""
end

local function paint_label(buf, row, key, entry)
  clear_active()
  local label = type(entry) == "table" and entry.text or entry
  local uncommitted = type(entry) == "table" and entry.uncommitted or false
  if not label or label == "" then
    return
  end
  local line = jot.buffer.get_line(row)
  if line == nil then
    return
  end
  local virt_fg, virt_bg = blame_colors(uncommitted)
  local opts = {
    row = row,
    col = #line + 1,
    width = 0,
    virt_text = virt_bg and (label .. " ") or label,
    virt_fg = virt_fg,
    focused_only = true,
    priority = PRIORITY,
  }
  if virt_bg then
    opts.virt_bg = virt_bg
  end
  local id = jot.decoration.set(buf, opts)
  if id and id ~= false then
    active_dec.buf = buf
    active_dec.id = id
    active_dec.key = key
  end
end

local function is_enabled()
  if not enabled then
    return false
  end
  local ok, v = pcall(jot.config.get_bool, "git_inline_blame", true)
  if ok and v == false then
    return false
  end
  return true
end

local function query_current()
  if not is_enabled() then
    clear_active()
    return
  end
  local path = jot.buffer.current_file()
  if type(path) ~= "string" or path == "" then
    clear_active()
    return
  end
  local buf = jot.buffer.current()
  local row = select(1, jot.buffer.cursor())
  if not buf or not row or row < 1 then
    clear_active()
    return
  end
  local key = path .. ":" .. tostring(row)
  if key == active_dec.key then
    return
  end

  local cached = cache[key]
  if cached ~= nil then
    paint_label(buf, row, key, cached)
    return
  end

  clear_active()
  req_seq = req_seq + 1
  local seq = req_seq
  local cmd = string.format(
    "git blame --porcelain -L %d,%d -- %s 2>/dev/null",
    row, row, shell_quote(path)
  )
  jot.job.capture(cmd, dirname(path), function(res)
    if seq ~= req_seq or not is_enabled() then
      return
    end
    local label, uncommitted
    if res and res.ok then
      label, uncommitted = parse_porcelain(res.output)
    end
    if cache_size >= MAX_CACHE then
      cache = {}
      cache_size = 0
    end
    cache[key] = { text = label or "", uncommitted = uncommitted == true }
    cache_size = cache_size + 1
    local cur_buf = jot.buffer.current()
    local cur_row = select(1, jot.buffer.cursor())
    local cur_path = jot.buffer.current_file()
    if cur_buf == buf and cur_row == row and cur_path == path then
      paint_label(buf, row, key, cache[key])
    end
  end)
end

local function schedule_query()
  if not is_enabled() then
    return
  end
  if jot.timer and type(jot.timer.set_timeout) == "function" then
    if pending_timer then
      return
    end
    pending_timer = true
    pcall(jot.timer.set_timeout, DEBOUNCE_MS, function()
      pending_timer = false
      query_current()
    end)
    return
  end
  query_current()
end

local function toggle()
  enabled = not enabled
  if enabled then
    cache = {}
    cache_size = 0
    query_current()
    jot.notify("Inline git blame enabled")
  else
    clear_active()
    jot.notify("Inline git blame disabled")
  end
end

jot.autocmd("CursorMoved", function()
  schedule_query()
end)
jot.autocmd("BufSave", function()
  cache = {}
  cache_size = 0
  clear_active()
  schedule_query()
end)
jot.autocmd("BufOpen", function()
  clear_active()
  schedule_query()
end)

jot.command("GitBlameInline", toggle, "Toggle inline git blame virtual text")
jot.command("GitBlameToggle", toggle, "Toggle inline git blame virtual text")
jot.keymap.set("n", "Space g i", toggle, "Toggle inline git blame")

jot.git_blame = {
  toggle = toggle,
  refresh = query_current,
  parse_porcelain = parse_porcelain,
}

return jot.git_blame
