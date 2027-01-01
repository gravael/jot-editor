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
    return "  Not Committed Yet"
  end
  if not author then
    return nil
  end
  local age = rel_age(author_time)
  local text = "  " .. author
  if age ~= "" then
    text = text .. ", " .. age
  end
  if summary and summary ~= "" then
    text = text .. " - " .. summary
  end
  if #text > 76 then
    text = text:sub(1, 73) .. "..."
  end
  return text
end

local function clear_active()
  if active_dec.buf and active_dec.id then
    pcall(jot.decoration.delete, active_dec.buf, active_dec.id)
  end
  active_dec.buf = nil
  active_dec.id = nil
  active_dec.key = ""
end

local function paint_label(buf, row, key, label)
  clear_active()
  if not label or label == "" then
    return
  end
  local line = jot.buffer.get_line(row)
  if line == nil then
    return
  end
  local id = jot.decoration.set(buf, {
    row = row,
    col = #line + 1,
    width = 0,
    virt_text = label,
    virt_hl = "comment",
    priority = PRIORITY,
  })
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
    local label = (res and res.ok) and parse_porcelain(res.output) or ""
    if cache_size >= MAX_CACHE then
      cache = {}
      cache_size = 0
    end
    cache[key] = label or ""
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
