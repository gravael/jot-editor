-- Live btop/htop-inspired performance and resource monitor (features/perf_monitor.lua).
-- Keymap: Space u b. Commands: :PerfMonitor, :Top, :Htop.

local fs = require("jot.lib.fs")

local HISTORY_MAX = 160
local RATES_MS = { 250, 500, 1000, 2000 }
local SORT_MODES = { "size", "lines", "name", "id" }
local SPARK_CHARS = { "▁", "▂", "▃", "▄", "▅", "▆", "▇", "█" }

-- Braille dot masks per cell (2 sub-cols x 4 sub-rows, y = 0 bottom .. 3 top).
local BRAILLE_LEFT = { 0x40, 0x04, 0x02, 0x01 }
local BRAILLE_RIGHT = { 0x80, 0x20, 0x10, 0x08 }

local state = {
  win = nil,
  buf = nil,
  timer = nil,
  paused = false,
  rate_idx = 3, -- default 1000ms
  view = 1,     -- 1 = Overview, 2 = Buffers, 3 = Cores
  sort_idx = 1, -- size, lines, name, id
  selected = 1,
  core_scroll = 0,
  last_click_row = -1,
  last_click_time = 0,

  -- Previous tick snapshots for CPU delta calculation.
  prev_wall_ms = nil,
  prev_jot_cpu_ms = nil,
  prev_sys_total = nil,
  prev_sys_idle = nil,
  prev_cores = nil,

  -- Current real telemetry snapshot.
  sample_count = 0,
  proc = nil,
  sys_cpu_pct = nil,
  jot_cpu_pct = nil,
  core_pcts = {},
  cpu_model = nil,
  mem = nil,
  loadavg = nil,
  lua_kb = 0,
  last_gc_note = nil,
  buffers = {},
  buf_byte_cache = {},
  lsp_clients = {},
  terminals = {},
  read_err = nil,

  -- Rolling histories for Braille graphs & sparklines.
  hist_cpu = {},
  hist_jot_cpu = {},
  hist_rss_mb = {},
  hist_frame_ms = {},
  hist_lua_kb = {},

  -- Layout hitboxes updated on each paint for mouse clicks.
  tab_hits = {},
  table_first_row = -1,
  table_row_count = 0,
  table_scroll = 0,
}

local function utf8_braille(mask)
  local cp = 0x2800 + (mask % 256)
  local b1 = 0xE0 + math.floor(cp / 4096)
  local b2 = 0x80 + (math.floor(cp / 64) % 64)
  local b3 = 0x80 + (cp % 64)
  return string.char(b1, b2, b3)
end

local function cell_len(s)
  if type(s) ~= "string" then return 0 end
  local n = 0
  local i = 1
  local len = #s
  while i <= len do
    local b = s:byte(i)
    if b < 0x80 then
      i = i + 1
    elseif b < 0xE0 then
      i = i + 2
    elseif b < 0xF0 then
      i = i + 3
    else
      i = i + 4
    end
    n = n + 1
  end
  return n
end

local function take_cells(s, max_cells)
  if max_cells <= 0 or type(s) ~= "string" then return "" end
  local n = 0
  local i = 1
  local len = #s
  while i <= len and n < max_cells do
    local b = s:byte(i)
    if b < 0x80 then
      i = i + 1
    elseif b < 0xE0 then
      i = i + 2
    elseif b < 0xF0 then
      i = i + 3
    else
      i = i + 4
    end
    n = n + 1
  end
  return s:sub(1, i - 1)
end

local function fit_cells(s, width, align_right)
  if width <= 0 then return "" end
  local text = tostring(s or "")
  local n = cell_len(text)
  if n > width then
    if width <= 3 then
      return take_cells(text, width)
    end
    return take_cells(text, width - 3) .. "..."
  end
  if n == width then return text end
  local pad = string.rep(" ", width - n)
  return align_right and (pad .. text) or (text .. pad)
end

local function palette()
  local theme = {}
  pcall(function() theme = jot.theme.palette() or {} end)
  local function pick(slot, field, fallback)
    local v = type(theme[slot]) == "table" and theme[slot][field]
    return type(v) == "number" and v or fallback
  end
  local fg = pick("default", "fg", -1)
  local bg = pick("default", "bg", -1)
  return {
    fg = fg,
    bg = bg,
    muted = pick("comment", "fg", 8),
    border = pick("panel_border", "fg", 8),
    accent = pick("keyword", "fg", 6),
    accent2 = pick("function", "fg", 4),
    ok = pick("git_added", "fg", pick("string", "fg", 2)),
    warn = pick("diagnostic_warning", "fg", pick("number", "fg", 3)),
    high = pick("diagnostic_error", "fg", pick("status_error", "fg", 1)),
    info = pick("diagnostic_info", "fg", pick("type", "fg", 6)),
    sel_fg = pick("telescope_selected", "fg", fg),
    sel_bg = pick("telescope_selected", "bg", pick("selection", "bg", pick("cursor_line", "bg", bg))),
  }
end

local function level_color(c, pct)
  if type(pct) ~= "number" then return c.muted end
  if pct >= 85 then return c.high end
  if pct >= 60 then return c.warn end
  return c.ok
end

local function fmt_bytes(b)
  if type(b) ~= "number" or b < 0 then return "n/a" end
  if b < 1024 then return string.format("%d B", math.floor(b)) end
  if b < 1024 * 1024 then return string.format("%.1f KB", b / 1024) end
  if b < 1024 * 1024 * 1024 then return string.format("%.1f MB", b / (1024 * 1024)) end
  return string.format("%.2f GB", b / (1024 * 1024 * 1024))
end

local function fmt_bytes_short(b)
  if type(b) ~= "number" or b < 0 then return "n/a" end
  if b < 1024 then return string.format("%dB", math.floor(b)) end
  if b < 1024 * 1024 then return string.format("%.0fK", b / 1024) end
  if b < 1024 * 1024 * 1024 then return string.format("%.1fM", b / (1024 * 1024)) end
  return string.format("%.1fG", b / (1024 * 1024 * 1024))
end

local function fmt_uptime(ms)
  if type(ms) ~= "number" or ms < 0 then return "n/a" end
  local secs = math.floor(ms / 1000)
  local h = math.floor(secs / 3600)
  local m = math.floor((secs % 3600) / 60)
  local s = secs % 60
  if h > 0 then
    return string.format("%02d:%02d:%02d", h, m, s)
  end
  return string.format("%02d:%02d", m, s)
end

local function fmt_rate(ms)
  if ms >= 1000 then
    return string.format("%.1fs", ms / 1000)
  end
  return string.format("%dms", ms)
end

local function push_history(list, value)
  if type(value) ~= "number" then return end
  list[#list + 1] = value
  if #list > HISTORY_MAX then
    table.remove(list, 1)
  end
end

-- Read Linux /proc files directly (no subprocesses, zero external deps).
local function read_file_text(path)
  local f = io.open(path, "r")
  if not f then return nil end
  local data = f:read("*a")
  f:close()
  return data
end

local function read_cpu_model()
  if state.cpu_model ~= nil then return state.cpu_model end
  local text = read_file_text("/proc/cpuinfo")
  if not text then
    state.cpu_model = false
    return false
  end
  local model = text:match("model name%s*:%s*([^\n]+)")
    or text:match("Model%s*:%s*([^\n]+)")
    or text:match("Hardware%s*:%s*([^\n]+)")
  if model then
    model = model:gsub("%s+", " "):gsub("^%s+", ""):gsub("%s+$", "")
    state.cpu_model = model
  else
    state.cpu_model = false
  end
  return state.cpu_model
end

local function read_proc_stat()
  local text = read_file_text("/proc/stat")
  if not text then return nil end
  local total_row = nil
  local cores = {}
  for line in (text .. "\n"):gmatch("(.-)\n") do
    local tag, rest = line:match("^(cpu%d*)%s+(.+)$")
    if tag and rest then
      local nums = {}
      for v in rest:gmatch("%d+") do
        nums[#nums + 1] = tonumber(v) or 0
      end
      if #nums >= 4 then
        local idle = (nums[4] or 0) + (nums[5] or 0)
        local total = 0
        for i = 1, #nums do total = total + nums[i] end
        if tag == "cpu" then
          total_row = { total = total, idle = idle }
        else
          local idx = tonumber(tag:sub(4))
          if idx ~= nil then
            cores[idx + 1] = { id = idx, total = total, idle = idle }
          end
        end
      end
    end
  end
  if not total_row then return nil end
  return total_row, cores
end

local function read_proc_meminfo()
  local text = read_file_text("/proc/meminfo")
  if not text then return nil end
  local kv = {}
  for line in (text .. "\n"):gmatch("(.-)\n") do
    local k, v = line:match("^([%w_]+):%s*(%d+)")
    if k and v then
      kv[k] = (tonumber(v) or 0) * 1024
    end
  end
  local total = kv.MemTotal
  if not total or total <= 0 then return nil end
  local free = kv.MemFree or 0
  local avail = kv.MemAvailable or (free + (kv.Buffers or 0) + (kv.Cached or 0))
  local cache = (kv.Buffers or 0) + (kv.Cached or 0) + (kv.SReclaimable or 0)
  local used = math.max(0, total - avail)
  local cache_vis = math.max(0, math.min(cache, total - used))
  local swap_total = kv.SwapTotal or 0
  local swap_free = kv.SwapFree or 0
  local swap_used = math.max(0, swap_total - swap_free)
  return {
    total = total,
    used = used,
    cache = cache_vis,
    avail = avail,
    used_pct = (used / total) * 100.0,
    cache_pct = (cache_vis / total) * 100.0,
    swap_total = swap_total,
    swap_used = swap_used,
    swap_pct = swap_total > 0 and ((swap_used / swap_total) * 100.0) or 0,
  }
end

local function read_proc_loadavg()
  local text = read_file_text("/proc/loadavg")
  if not text then return nil end
  local a, b, c = text:match("^([%d%.]+)%s+([%d%.]+)%s+([%d%.]+)")
  if not a then return nil end
  return string.format("%s %s %s", a, b, c)
end

local function collect_buffers()
  local ok_list, raw = pcall(jot.buffer.list)
  if not ok_list or type(raw) ~= "table" then return {} end
  local cur_idx = nil
  pcall(function() cur_idx = jot.buffer.current() end)
  local out = {}
  local seen = {}
  for _, b in ipairs(raw) do
    local idx = b.index or 0
    seen[idx] = true
    local path = type(b.path) == "string" and b.path or ""
    local name = path ~= "" and fs.name(path) or "[No Name]"
    local line_n = 0
    pcall(function() line_n = jot.buffer.line_count(idx) or 0 end)
    local ft = ""
    pcall(function() ft = jot.buffer.filetype(idx) or "" end)
    if ft == "" then ft = "plain" end

    local ckey = string.format("%d:%d:%s:%s", idx, line_n, tostring(b.modified), path)
    local bytes = state.buf_byte_cache[idx]
    if not bytes or bytes.key ~= ckey then
      local sz = -1
      if line_n <= 20000 then
        local ok_t, txt = pcall(jot.buffer.text, idx)
        if ok_t and type(txt) == "string" then
          sz = #txt
        end
      end
      bytes = { key = ckey, size = sz }
      state.buf_byte_cache[idx] = bytes
    end

    out[#out + 1] = {
      index = idx,
      name = name,
      path = path,
      filetype = ft,
      lines = line_n,
      bytes = bytes.size,
      modified = b.modified == true,
      active = (b.active == true) or (cur_idx ~= nil and idx == cur_idx),
      preview = b.preview == true,
    }
  end
  for k in pairs(state.buf_byte_cache) do
    if not seen[k] then state.buf_byte_cache[k] = nil end
  end

  local mode = SORT_MODES[state.sort_idx] or "size"
  table.sort(out, function(a, b)
    if mode == "size" then
      if a.bytes ~= b.bytes then return a.bytes > b.bytes end
      if a.lines ~= b.lines then return a.lines > b.lines end
    elseif mode == "lines" then
      if a.lines ~= b.lines then return a.lines > b.lines end
      if a.bytes ~= b.bytes then return a.bytes > b.bytes end
    elseif mode == "name" then
      if a.name:lower() ~= b.name:lower() then return a.name:lower() < b.name:lower() end
    end
    return a.index < b.index
  end)
  return out
end

local function sample_now()
  state.read_err = nil
  local ok_proc, p = pcall(jot.process.stats)
  if ok_proc and type(p) == "table" then
    state.proc = p
  else
    state.proc = nil
    state.read_err = "Could not query jot.process.stats()"
  end

  local wall_ms = (state.proc and state.proc.uptime_ms) or (os.clock() * 1000)

  if state.proc and type(state.proc.cpu_user_ms) == "number" and type(state.proc.cpu_sys_ms) == "number" then
    local total_cpu_ms = state.proc.cpu_user_ms + state.proc.cpu_sys_ms
    if state.prev_jot_cpu_ms ~= nil and state.prev_wall_ms ~= nil then
      local dt = wall_ms - state.prev_wall_ms
      if dt > 20 then
        local dc = total_cpu_ms - state.prev_jot_cpu_ms
        state.jot_cpu_pct = math.max(0, math.min(400, (dc / dt) * 100.0))
      end
    end
    state.prev_jot_cpu_ms = total_cpu_ms
    state.prev_wall_ms = wall_ms
  end

  local total_row, cores = read_proc_stat()
  if total_row then
    if state.prev_sys_total ~= nil then
      local dt = total_row.total - state.prev_sys_total
      local di = total_row.idle - state.prev_sys_idle
      if dt > 0 then
        state.sys_cpu_pct = math.max(0, math.min(100, ((dt - di) / dt) * 100.0))
      end
    end
    state.prev_sys_total = total_row.total
    state.prev_sys_idle = total_row.idle

    local pcts = {}
    for i = 1, #cores do
      local cnow = cores[i]
      local cprev = state.prev_cores and state.prev_cores[i]
      local pct = nil
      if cnow and cprev then
        local dt = cnow.total - cprev.total
        local di = cnow.idle - cprev.idle
        if dt > 0 then
          pct = math.max(0, math.min(100, ((dt - di) / dt) * 100.0))
        end
      end
      pcts[i] = { id = cnow and cnow.id or (i - 1), pct = pct }
    end
    state.prev_cores = cores
    state.core_pcts = pcts
  else
    state.sys_cpu_pct = nil
    state.core_pcts = {}
  end

  state.mem = read_proc_meminfo()
  state.loadavg = read_proc_loadavg()
  state.lua_kb = collectgarbage("count") or 0
  state.buffers = collect_buffers()
  if #state.buffers == 0 then
    state.selected = 1
  else
    state.selected = math.max(1, math.min(state.selected, #state.buffers))
  end

  local ok_lsp, clients = pcall(jot.lsp.clients)
  state.lsp_clients = (ok_lsp and type(clients) == "table") and clients or {}
  local ok_term, terms = pcall(jot.terminal.list)
  state.terminals = (ok_term and type(terms) == "table") and terms or {}

  state.sample_count = state.sample_count + 1

  local cpu_plot = state.sys_cpu_pct ~= nil and state.sys_cpu_pct or state.jot_cpu_pct
  if cpu_plot ~= nil then push_history(state.hist_cpu, cpu_plot) end
  if state.jot_cpu_pct ~= nil then push_history(state.hist_jot_cpu, state.jot_cpu_pct) end
  if state.proc and type(state.proc.rss_bytes) == "number" then
    push_history(state.hist_rss_mb, state.proc.rss_bytes / (1024 * 1024))
  end
  if state.proc and type(state.proc.frame_last_ms) == "number" then
    push_history(state.hist_frame_ms, state.proc.frame_last_ms)
  end
  push_history(state.hist_lua_kb, state.lua_kb)
end

-- Line builder keeping exact display-cell counts and UTF-8 byte span offsets.
local function new_row(bg)
  return { parts = {}, spans = {}, bytes = 0, cells = 0, bg = bg }
end

local function push_seg(r, text, fg, bg, bold)
  if not text or text == "" then return end
  local len = #text
  local start = r.bytes
  r.parts[#r.parts + 1] = text
  r.bytes = start + len
  r.cells = r.cells + cell_len(text)
  r.spans[#r.spans + 1] = {
    start = start,
    len = len,
    fg = fg,
    bg = bg or r.bg,
    bold = bold or false,
  }
end

local function pad_row_to(r, target_cells, fg, bg)
  if r.cells < target_cells then
    push_seg(r, string.rep(" ", target_cells - r.cells), fg, bg)
  end
end

local function hrule_row(width, c, split_col, junction)
  local r = new_row(c.bg)
  if split_col and split_col > 0 and split_col < width - 1 then
    push_seg(r, string.rep("─", split_col), c.border, c.bg)
    push_seg(r, junction or "┼", c.border, c.bg)
    push_seg(r, string.rep("─", width - split_col - 1), c.border, c.bg)
  else
    push_seg(r, string.rep("─", width), c.border, c.bg)
  end
  return r
end

local function section_header_row(width, title, right_label, right_fg, c)
  local r = new_row(c.bg)
  local left = " " .. title
  local right = (right_label and right_label ~= "") and (right_label .. " ") or ""
  local rw = cell_len(right)
  local lw = cell_len(left)
  if lw + rw + 2 > width then
    right = ""
    rw = 0
    left = take_cells(left, math.max(1, width - 1))
    lw = cell_len(left)
  end
  push_seg(r, left, c.accent, c.bg, true)
  local gap = math.max(0, width - lw - rw)
  if gap > 0 then push_seg(r, string.rep(" ", gap), c.fg, c.bg) end
  if rw > 0 then push_seg(r, right, right_fg or c.muted, c.bg, true) end
  pad_row_to(r, width, c.fg, c.bg)
  return r
end

-- Render a filled btop-style Braille area graph (rows tall, cols wide).
local function render_braille_graph(series, cols, rows, max_val, c)
  local out = {}
  local sub_cols = cols * 2
  local sub_rows = rows * 4
  local n = #series
  local peak = max_val
  if not peak or peak <= 0 then
    peak = 1
    for i = math.max(1, n - sub_cols + 1), n do
      if series[i] > peak then peak = series[i] end
    end
  end

  local function sample_at(sc)
    local idx = n - (sub_cols - 1 - sc)
    if idx < 1 or idx > n then return nil end
    return series[idx]
  end

  for row_idx = 1, rows do
    local y_base = (rows - row_idx) * 4
    local chars = {}
    for col_idx = 0, cols - 1 do
      local v_l = sample_at(col_idx * 2)
      local v_r = sample_at(col_idx * 2 + 1)
      local mask = 0
      if v_l ~= nil then
        local h_l = math.floor(math.max(0, math.min(1, v_l / peak)) * sub_rows + 0.5)
        if v_l > 0 and h_l == 0 then h_l = 1 end
        for dy = 0, 3 do
          if (y_base + dy) < h_l then mask = mask + BRAILLE_LEFT[dy + 1] end
        end
      end
      if v_r ~= nil then
        local h_r = math.floor(math.max(0, math.min(1, v_r / peak)) * sub_rows + 0.5)
        if v_r > 0 and h_r == 0 then h_r = 1 end
        for dy = 0, 3 do
          if (y_base + dy) < h_r then mask = mask + BRAILLE_RIGHT[dy + 1] end
        end
      end
      chars[#chars + 1] = utf8_braille(mask)
    end
    local fg
    if rows == 1 then
      fg = c.accent
    elseif row_idx == 1 then
      fg = c.high
    elseif row_idx == 2 and rows >= 4 then
      fg = c.warn
    elseif row_idx == rows then
      fg = c.ok
    else
      fg = c.accent
    end
    out[row_idx] = { text = table.concat(chars), fg = fg }
  end
  return out, peak
end

local function render_sparkline(series, width)
  if width <= 0 then return "" end
  local n = #series
  if n == 0 then return string.rep("▁", width) end
  local start_i = math.max(1, n - width + 1)
  local lo, hi = series[start_i], series[start_i]
  for i = start_i, n do
    if series[i] < lo then lo = series[i] end
    if series[i] > hi then hi = series[i] end
  end
  local span = hi - lo
  local out = {}
  local pad = width - (n - start_i + 1)
  for _ = 1, pad do out[#out + 1] = " " end
  for i = start_i, n do
    local t = span > 0.0001 and ((series[i] - lo) / span) or 0.35
    local idx = math.max(1, math.min(#SPARK_CHARS, math.floor(t * (#SPARK_CHARS - 1) + 1.5)))
    out[#out + 1] = SPARK_CHARS[idx]
  end
  return table.concat(out)
end

-- Push a segmented horizontal meter bar into a LineBuilder row.
local function push_meter_bar(r, bar_w, pct, c, seg2_pct, seg2_fg)
  if bar_w <= 0 then return end
  local p1 = math.max(0, math.min(100, tonumber(pct) or 0))
  local f1 = math.floor((p1 / 100.0) * bar_w + 0.5)
  local f2 = 0
  if type(seg2_pct) == "number" and seg2_pct > 0 then
    f2 = math.floor((math.max(0, math.min(100, seg2_pct)) / 100.0) * bar_w + 0.5)
    if f1 + f2 > bar_w then f2 = math.max(0, bar_w - f1) end
  end
  local rem = math.max(0, bar_w - f1 - f2)
  if f1 > 0 then push_seg(r, string.rep("█", f1), level_color(c, p1), c.bg) end
  if f2 > 0 then push_seg(r, string.rep("▓", f2), seg2_fg or c.info, c.bg) end
  if rem > 0 then push_seg(r, string.rep("░", rem), c.border, c.bg) end
end

-- Merge two columns with a single crisp vertical divider `│` (zero double walls).
local function merge_columns(left_rows, left_w, right_rows, right_w, c)
  local out = {}
  local count = math.max(#left_rows, #right_rows)
  for i = 1, count do
    local lr = left_rows[i]
    local rr = right_rows[i]
    local r = new_row(c.bg)
    if lr then
      local ltxt = table.concat(lr.parts)
      for _, sp in ipairs(lr.spans) do
        push_seg(r, ltxt:sub(sp.start + 1, sp.start + sp.len), sp.fg, sp.bg, sp.bold)
      end
    end
    pad_row_to(r, left_w, c.fg, c.bg)
    push_seg(r, "│", c.border, c.bg)
    if rr then
      local rtxt = table.concat(rr.parts)
      for _, sp in ipairs(rr.spans) do
        push_seg(r, rtxt:sub(sp.start + 1, sp.start + sp.len), sp.fg, sp.bg, sp.bold)
      end
    end
    pad_row_to(r, left_w + 1 + right_w, c.fg, c.bg)
    out[i] = r
  end
  return out
end

-- Build borderless CPU & Render column (exact `panel_h` rows, `panel_w` cells wide).
local function build_cpu_pane(panel_w, panel_h, c)
  local rows = {}
  local p = state.proc or {}

  local cpu_badge
  local cpu_fg = c.muted
  if state.sys_cpu_pct ~= nil then
    cpu_badge = string.format("SYS %5.1f%%", state.sys_cpu_pct)
    cpu_fg = level_color(c, state.sys_cpu_pct)
  elseif state.jot_cpu_pct ~= nil then
    cpu_badge = string.format("JOT %5.1f%%", state.jot_cpu_pct)
    cpu_fg = level_color(c, state.jot_cpu_pct)
  else
    cpu_badge = "sampling..."
  end
  rows[1] = section_header_row(panel_w, "CPU & RENDER", cpu_badge, cpu_fg, c)

  local body_h = math.max(1, panel_h - 1)
  local footer_lines = math.min(3, body_h)
  local graph_h = math.max(0, body_h - footer_lines)

  if graph_h > 0 then
    local axis_w = 5 -- "100% "
    local gw = math.max(4, panel_w - 2 - axis_w)
    local graph_rows = render_braille_graph(state.hist_cpu, gw, graph_h, 100, c)
    for i = 1, graph_h do
      local r = new_row(c.bg)
      push_seg(r, " ", c.fg, c.bg)
      local axis = "     "
      if i == 1 then
        axis = "100% "
      elseif i == graph_h then
        axis = "  0% "
      elseif i == math.ceil(graph_h / 2) then
        axis = " 50% "
      end
      push_seg(r, axis, c.muted, c.bg)
      if #state.hist_cpu < 1 and i == math.ceil(graph_h / 2) then
        push_seg(r, fit_cells("Collecting CPU samples...", gw), c.muted, c.bg)
      else
        push_seg(r, graph_rows[i].text, graph_rows[i].fg, c.bg)
      end
      pad_row_to(r, panel_w, c.fg, c.bg)
      rows[#rows + 1] = r
    end
  end

  if footer_lines >= 1 then
    local r = new_row(c.bg)
    push_seg(r, " ", c.fg, c.bg)
    push_seg(r, "SYS ", c.accent2, c.bg, true)
    local val_str = state.sys_cpu_pct ~= nil and string.format(" %5.1f%%", state.sys_cpu_pct) or "   n/a "
    local tag_str = #state.core_pcts > 0 and string.format(" %3dc ", #state.core_pcts) or "      "
    local bar_w = math.max(4, panel_w - 1 - 4 - cell_len(val_str) - cell_len(tag_str))
    push_meter_bar(r, bar_w, state.sys_cpu_pct or 0, c)
    push_seg(r, val_str, level_color(c, state.sys_cpu_pct), c.bg, true)
    push_seg(r, tag_str, c.muted, c.bg)
    pad_row_to(r, panel_w, c.fg, c.bg)
    rows[#rows + 1] = r
  end

  if footer_lines >= 2 then
    local r = new_row(c.bg)
    push_seg(r, " ", c.fg, c.bg)
    push_seg(r, "JOT ", c.accent, c.bg, true)
    local val_str = state.jot_cpu_pct ~= nil and string.format(" %5.1f%%", state.jot_cpu_pct) or "   n/a "
    local tag_str = p.threads and string.format(" %3dt ", p.threads) or "      "
    local bar_w = math.max(4, panel_w - 1 - 4 - cell_len(val_str) - cell_len(tag_str))
    push_meter_bar(r, bar_w, math.min(100, state.jot_cpu_pct or 0), c)
    push_seg(r, val_str, level_color(c, state.jot_cpu_pct), c.bg, true)
    push_seg(r, tag_str, c.muted, c.bg)
    pad_row_to(r, panel_w, c.fg, c.bg)
    rows[#rows + 1] = r
  end

  if footer_lines >= 3 then
    local r = new_row(c.bg)
    push_seg(r, " ", c.fg, c.bg)
    local avg_ms = p.frame_avg_ms or 0
    local p95_ms = p.frame_p95_ms or 0
    local max_ms = p.frame_max_ms or 0
    local fps = p.fps or 0
    local frames = p.frame_count or 0
    local frame_fg = avg_ms >= 16.0 and c.high or (avg_ms >= 8.0 and c.warn or c.ok)
    local text = string.format("avg %.1fms  p95 %.1fms  max %.1fms  %.0f fps", avg_ms, p95_ms, max_ms, fps)
    if cell_len(text) + 12 < panel_w - 6 then
      text = text .. string.format("  #%d", frames)
    end
    push_seg(r, "FRM ", c.info, c.bg, true)
    push_seg(r, fit_cells(text, math.max(1, panel_w - 6)), frame_fg, c.bg)
    pad_row_to(r, panel_w, c.fg, c.bg)
    rows[#rows + 1] = r
  end

  return rows
end

-- Build borderless Memory & Runtime column (exact `panel_h` rows, `panel_w` cells wide).
local function build_mem_pane(panel_w, panel_h, c)
  local rows = {}
  local p = state.proc or {}
  local m = state.mem

  local mem_badge = p.rss_bytes and ("JOT " .. fmt_bytes(p.rss_bytes)) or "JOT n/a"
  rows[1] = section_header_row(panel_w, "MEMORY & RUNTIME", mem_badge, c.accent2, c)

  local body_h = math.max(1, panel_h - 1)
  local body = {}

  -- Row 1: System RAM stacked bar (used + cache)
  do
    local r = new_row(c.bg)
    push_seg(r, " ", c.fg, c.bg)
    push_seg(r, "RAM  ", c.accent2, c.bg, true)
    if m then
      local tail = string.format(" %4.1f%% %s/%s ", m.used_pct, fmt_bytes_short(m.used), fmt_bytes_short(m.total))
      local bar_w = math.max(4, panel_w - 1 - 5 - cell_len(tail))
      push_meter_bar(r, bar_w, m.used_pct, c, m.cache_pct, c.info)
      push_seg(r, tail, level_color(c, m.used_pct), c.bg, true)
    else
      push_seg(r, fit_cells("n/a (/proc/meminfo unavailable)", math.max(1, panel_w - 7)), c.muted, c.bg)
    end
    pad_row_to(r, panel_w, c.fg, c.bg)
    body[#body + 1] = r
  end

  -- Row 2: Swap bar
  do
    local r = new_row(c.bg)
    push_seg(r, " ", c.fg, c.bg)
    push_seg(r, "SWAP ", c.muted, c.bg, true)
    if m and m.swap_total > 0 then
      local tail = string.format(" %4.1f%% %s/%s ", m.swap_pct, fmt_bytes_short(m.swap_used), fmt_bytes_short(m.swap_total))
      local bar_w = math.max(4, panel_w - 1 - 5 - cell_len(tail))
      push_meter_bar(r, bar_w, m.swap_pct, c)
      push_seg(r, tail, level_color(c, m.swap_pct), c.bg)
    elseif m then
      local info = string.format("off   cache %s   avail %s", fmt_bytes_short(m.cache), fmt_bytes_short(m.avail))
      push_seg(r, fit_cells(info, math.max(1, panel_w - 7)), c.muted, c.bg)
    else
      push_seg(r, fit_cells("n/a", math.max(1, panel_w - 7)), c.muted, c.bg)
    end
    pad_row_to(r, panel_w, c.fg, c.bg)
    body[#body + 1] = r
  end

  -- Row 3: Jot RSS + Virt + live sparkline
  do
    local r = new_row(c.bg)
    push_seg(r, " ", c.fg, c.bg)
    push_seg(r, "RSS  ", c.accent, c.bg, true)
    local rss_s = fmt_bytes(p.rss_bytes)
    local virt_s = p.vsize_bytes and ("  VIRT " .. fmt_bytes_short(p.vsize_bytes)) or ""
    local meta = rss_s .. virt_s .. "  "
    local spark_w = math.max(0, panel_w - 2 - 5 - cell_len(meta))
    push_seg(r, fit_cells(meta, math.min(cell_len(meta), math.max(1, panel_w - 7))), c.fg, c.bg, true)
    if spark_w >= 4 then
      push_seg(r, render_sparkline(state.hist_rss_mb, spark_w), c.accent2, c.bg)
    end
    pad_row_to(r, panel_w, c.fg, c.bg)
    body[#body + 1] = r
  end

  -- Row 4: LuaJIT Heap + live sparkline + GC feedback
  do
    local r = new_row(c.bg)
    push_seg(r, " ", c.fg, c.bg)
    push_seg(r, "LUA  ", c.info, c.bg, true)
    local lua_str = fmt_bytes(state.lua_kb * 1024)
    local gc_hint = state.last_gc_note or "(g: GC)"
    local meta_len = cell_len(lua_str) + 1 + cell_len(gc_hint) + 2
    local spark_w = math.max(0, panel_w - 2 - 5 - meta_len)
    push_seg(r, lua_str, c.fg, c.bg, true)
    local rest_w = math.max(0, panel_w - 2 - 5 - cell_len(lua_str) - (spark_w >= 4 and (spark_w + 2) or 0))
    if rest_w > 1 then
      push_seg(r, fit_cells(" " .. gc_hint, rest_w), state.last_gc_note and c.ok or c.muted, c.bg)
    end
    if spark_w >= 4 then
      push_seg(r, "  ", c.fg, c.bg)
      push_seg(r, render_sparkline(state.hist_lua_kb, spark_w), c.info, c.bg)
    end
    pad_row_to(r, panel_w, c.fg, c.bg)
    body[#body + 1] = r
  end

  -- Row 5: Editor Subsystems summary
  do
    local r = new_row(c.bg)
    push_seg(r, " ", c.fg, c.bg)
    push_seg(r, "PROC ", c.muted, c.bg, true)
    local summary = string.format(
      "Buf %d  Pane %d  Term %d  LSP %d  TS %d",
      p.buffers or #state.buffers,
      p.panes or 0,
      p.terminals or #state.terminals,
      p.lsp_clients or #state.lsp_clients,
      p.ts_trees or 0
    )
    push_seg(r, fit_cells(summary, math.max(1, panel_w - 7)), c.fg, c.bg)
    pad_row_to(r, panel_w, c.fg, c.bg)
    body[#body + 1] = r
  end

  -- Row 6: OS descriptors + timers/watchers
  do
    local r = new_row(c.bg)
    push_seg(r, " ", c.fg, c.bg)
    push_seg(r, "IO   ", c.muted, c.bg, true)
    local fd_s = p.open_fds and tostring(p.open_fds) or "n/a"
    local thr_s = p.threads and tostring(p.threads) or "n/a"
    local detail = string.format("Thr %s  FD %s  Timers %d  Watches %d", thr_s, fd_s, p.timers or 0, p.watches or 0)
    push_seg(r, fit_cells(detail, math.max(1, panel_w - 7)), c.muted, c.bg)
    pad_row_to(r, panel_w, c.fg, c.bg)
    body[#body + 1] = r
  end

  -- Row 7: System memory breakdown + legend
  if m then
    local r = new_row(c.bg)
    push_seg(r, " ", c.fg, c.bg)
    push_seg(r, "MEM  ", c.muted, c.bg, true)
    local mem_line = string.format(
      "█ used %s  ▓ cache %s  ░ avail %s",
      fmt_bytes_short(m.used), fmt_bytes_short(m.cache), fmt_bytes_short(m.avail)
    )
    push_seg(r, fit_cells(mem_line, math.max(1, panel_w - 7)), c.muted, c.bg)
    pad_row_to(r, panel_w, c.fg, c.bg)
    body[#body + 1] = r
  end

  -- Row 8: Cumulative CPU time & load avg
  if type(p.cpu_user_ms) == "number" and type(p.cpu_sys_ms) == "number" then
    local r = new_row(c.bg)
    push_seg(r, " ", c.fg, c.bg)
    push_seg(r, "TIME ", c.muted, c.bg, true)
    local cpu_line = string.format("user %.0fms  sys %.0fms", p.cpu_user_ms, p.cpu_sys_ms)
    if state.loadavg then
      cpu_line = cpu_line .. "  load " .. state.loadavg
    end
    push_seg(r, fit_cells(cpu_line, math.max(1, panel_w - 7)), c.muted, c.bg)
    pad_row_to(r, panel_w, c.fg, c.bg)
    body[#body + 1] = r
  end

  for i = 1, body_h do
    if body[i] then
      rows[#rows + 1] = body[i]
    else
      local r = new_row(c.bg)
      push_seg(r, string.rep(" ", panel_w), c.fg, c.bg)
      rows[#rows + 1] = r
    end
  end

  return rows
end

-- Build borderless htop-style interactive sortable buffers table.
local function build_buffers_pane(panel_w, panel_h, start_line_idx, show_paths, c)
  local rows = {}
  local sort_mode = SORT_MODES[state.sort_idx] or "size"

  local right = string.format("%d open  sort:%s", #state.buffers, sort_mode)
  rows[1] = section_header_row(panel_w, "BUFFERS", right, c.muted, c)

  local show_type = panel_w >= 60
  local col_id = 4
  local col_lines = 7
  local col_size = 9
  local col_state = 6
  local col_type = show_type and 11 or 0
  local gaps = show_type and 6 or 5
  local col_name = math.max(10, panel_w - 3 - col_id - col_lines - col_size - col_state - col_type - gaps)

  local function mark(col_key, label)
    return sort_mode == col_key and (label .. "▼") or label
  end

  -- Column header row
  do
    local r = new_row(c.bg)
    push_seg(r, "  ", c.fg, c.bg)
    push_seg(r, fit_cells(mark("id", "ID"), col_id), c.muted, c.bg, true)
    push_seg(r, " ", c.fg, c.bg)
    push_seg(r, fit_cells(mark("name", show_paths and "BUFFER / PATH" or "BUFFER"), col_name), c.muted, c.bg, true)
    if show_type then
      push_seg(r, " ", c.fg, c.bg)
      push_seg(r, fit_cells("TYPE", col_type), c.muted, c.bg, true)
    end
    push_seg(r, " ", c.fg, c.bg)
    push_seg(r, fit_cells(mark("lines", "LINES"), col_lines, true), c.muted, c.bg, true)
    push_seg(r, " ", c.fg, c.bg)
    push_seg(r, fit_cells(mark("size", "SIZE"), col_size, true), c.muted, c.bg, true)
    push_seg(r, " ", c.fg, c.bg)
    push_seg(r, fit_cells("STATE", col_state, true), c.muted, c.bg, true)
    pad_row_to(r, panel_w, c.fg, c.bg)
    rows[#rows + 1] = r
  end

  local list_h = math.max(1, panel_h - 2)
  local scroll = state.table_scroll
  if state.selected - 1 < scroll then
    scroll = state.selected - 1
  elseif state.selected > scroll + list_h then
    scroll = state.selected - list_h
  end
  scroll = math.max(0, math.min(scroll, math.max(0, #state.buffers - list_h)))
  state.table_scroll = scroll
  state.table_first_row = start_line_idx + 3 -- 1-based line inside float body
  state.table_row_count = list_h

  if #state.buffers == 0 then
    local r = new_row(c.bg)
    push_seg(r, "  " .. fit_cells("No open buffers. Open a file with Space f f to inspect it here.", panel_w - 3), c.muted, c.bg)
    pad_row_to(r, panel_w, c.fg, c.bg)
    rows[#rows + 1] = r
    for _ = 2, list_h do
      local er = new_row(c.bg)
      push_seg(er, string.rep(" ", panel_w), c.fg, c.bg)
      rows[#rows + 1] = er
    end
  else
    for i = 1, list_h do
      local idx = scroll + i
      local item = state.buffers[idx]
      local r = new_row(c.bg)
      if item then
        local is_sel = idx == state.selected
        local row_bg = is_sel and c.sel_bg or c.bg
        local fg_main = is_sel and c.sel_fg or c.fg
        local fg_dim = is_sel and c.sel_fg or c.muted
        local marker = is_sel and "▸ " or "  "

        local label = item.name
        if show_paths and item.path ~= "" and item.path ~= item.name then
          label = item.name .. "  " .. item.path
        end
        local state_str = (item.active and "*" or "") .. (item.modified and "MOD" or "OK")
        local state_fg = is_sel and c.sel_fg or (item.modified and c.warn or (item.active and c.ok or c.muted))
        local sz_str = item.bytes >= 0 and fmt_bytes(item.bytes) or "large"

        push_seg(r, marker, is_sel and c.accent or c.muted, row_bg, is_sel)
        push_seg(r, fit_cells(string.format("#%d", item.index), col_id), fg_dim, row_bg, is_sel)
        push_seg(r, " ", fg_main, row_bg)
        push_seg(r, fit_cells(label, col_name), fg_main, row_bg, is_sel or item.active)
        if show_type then
          push_seg(r, " ", fg_main, row_bg)
          push_seg(r, fit_cells(item.filetype, col_type), fg_dim, row_bg)
        end
        push_seg(r, " ", fg_main, row_bg)
        push_seg(r, fit_cells(tostring(item.lines), col_lines, true), fg_main, row_bg)
        push_seg(r, " ", fg_main, row_bg)
        push_seg(r, fit_cells(sz_str, col_size, true), fg_main, row_bg, is_sel)
        push_seg(r, " ", fg_main, row_bg)
        push_seg(r, fit_cells(state_str, col_state, true), state_fg, row_bg, item.modified or is_sel)
        pad_row_to(r, panel_w, fg_main, row_bg)
      else
        push_seg(r, string.rep(" ", panel_w), c.fg, c.bg)
      end
      rows[#rows + 1] = r
    end
  end

  return rows
end

-- Build borderless Subsystems pane for View 2.
local function build_subsystems_pane(panel_w, panel_h, c)
  local rows = {}
  local p = state.proc or {}
  local badge = string.format("LSP %d  TERM %d  TIMERS %d", #state.lsp_clients, #state.terminals, p.timers or 0)
  rows[1] = section_header_row(panel_w, "SUBSYSTEMS", badge, c.info, c)

  local lines = {}
  if #state.lsp_clients == 0 then
    lines[#lines + 1] = { tag = "LSP ", fg = c.muted, text = "No active LSP servers attached. Open a source file with an installed server to start one." }
  else
    for _, cli in ipairs(state.lsp_clients) do
      local lang = cli.language or cli.name or "lsp"
      local status = cli.status or (cli.running and "running" or "idle")
      local root = cli.root or ""
      lines[#lines + 1] = { tag = "LSP ", fg = c.ok, text = string.format("%-14s %-10s %s", lang, status, root) }
    end
  end

  if #state.terminals == 0 then
    lines[#lines + 1] = { tag = "TRM ", fg = c.muted, text = "No active terminals. Press Space t t to open an integrated shell." }
  else
    for _, t in ipairs(state.terminals) do
      local id = t.index or t.id or 0
      local title = t.title or t.name or ("term " .. tostring(id))
      local active = t.active and " [active]" or ""
      lines[#lines + 1] = { tag = "TRM ", fg = c.accent2, text = string.format("#%-2d %s%s", id, title, active) }
    end
  end

  lines[#lines + 1] = {
    tag = "ENG ",
    fg = c.info,
    text = string.format(
      "Panes: %d   Tree-sitter trees: %d   Lua timers: %d   File watches: %d   Open FDs: %s",
      p.panes or 0,
      p.ts_trees or 0,
      p.timers or 0,
      p.watches or 0,
      p.open_fds and tostring(p.open_fds) or "n/a"
    ),
  }

  local body_h = math.max(1, panel_h - 1)
  for i = 1, body_h do
    local r = new_row(c.bg)
    local item = lines[i]
    if item then
      push_seg(r, " ", c.fg, c.bg)
      push_seg(r, item.tag, item.fg, c.bg, true)
      push_seg(r, fit_cells(item.text, math.max(1, panel_w - 6)), item.fg == c.muted and c.muted or c.fg, c.bg)
    end
    pad_row_to(r, panel_w, c.fg, c.bg)
    rows[#rows + 1] = r
  end
  return rows
end

-- Build View 3: borderless htop per-core meter wall + dual Braille history graphs.
local function build_cores_view(inner_w, body_h, c)
  local rows = {}
  local cores = state.core_pcts
  local model = read_cpu_model()

  local graph_h = math.max(5, math.min(8, math.floor((body_h - 1) * 0.44)))
  local wall_h = math.max(3, body_h - 1 - graph_h)

  -- Top section: per-core htop meter grid
  local title = model and ("CPU CORES  " .. take_cells(model, math.max(12, math.floor(inner_w * 0.48)))) or "CPU CORES"
  local badge = #cores > 0 and string.format("%d logical cores", #cores) or "unavailable"
  rows[#rows + 1] = section_header_row(inner_w, title, badge, c.accent2, c)

  local grid_rows = math.max(1, wall_h - 1)
  if #cores == 0 then
    local r = new_row(c.bg)
    push_seg(r, " " .. fit_cells("Per-core CPU telemetry requires /proc/stat on Linux. Showing Jot CPU and frame graphs below.", inner_w - 2), c.muted, c.bg)
    pad_row_to(r, inner_w, c.fg, c.bg)
    rows[#rows + 1] = r
    for _ = 2, grid_rows do
      local er = new_row(c.bg)
      push_seg(er, string.rep(" ", inner_w), c.fg, c.bg)
      rows[#rows + 1] = er
    end
  else
    local cols_n = 1
    if inner_w >= 96 and #cores >= 4 then
      cols_n = 4
    elseif inner_w >= 68 and #cores >= 3 then
      cols_n = 3
    elseif inner_w >= 44 and #cores >= 2 then
      cols_n = 2
    end
    local total_grid_rows = math.ceil(#cores / cols_n)
    local max_scroll = math.max(0, total_grid_rows - grid_rows)
    state.core_scroll = math.max(0, math.min(state.core_scroll, max_scroll))
    local gap = 2
    local col_w = math.floor((inner_w - 2 - (cols_n - 1) * gap) / cols_n)

    for row_i = 1, grid_rows do
      local r = new_row(c.bg)
      push_seg(r, " ", c.fg, c.bg)
      for col_i = 1, cols_n do
        local core_idx = (state.core_scroll + row_i - 1) * cols_n + col_i
        local entry = cores[core_idx]
        if col_i > 1 then push_seg(r, string.rep(" ", gap), c.fg, c.bg) end
        if entry then
          local lbl = string.format("C%02d ", entry.id)
          local pct_str = entry.pct ~= nil and string.format(" %4.0f%%", entry.pct) or "  n/a"
          local bw = math.max(3, col_w - cell_len(lbl) - cell_len(pct_str))
          push_seg(r, lbl, c.muted, c.bg, true)
          push_meter_bar(r, bw, entry.pct or 0, c)
          push_seg(r, pct_str, level_color(c, entry.pct), c.bg, true)
          local used = cell_len(lbl) + bw + cell_len(pct_str)
          if used < col_w then push_seg(r, string.rep(" ", col_w - used), c.fg, c.bg) end
        else
          push_seg(r, string.rep(" ", col_w), c.fg, c.bg)
        end
      end
      pad_row_to(r, inner_w, c.fg, c.bg)
      rows[#rows + 1] = r
    end
  end

  local left_w = math.floor((inner_w - 1) / 2)
  local right_w = inner_w - 1 - left_w
  rows[#rows + 1] = hrule_row(inner_w, c, left_w, "┬")

  local gh = math.max(1, graph_h - 1)
  local p = state.proc or {}

  local function build_graph_pane(w, gtitle, right_lbl, right_fg, series, fixed_max, unit)
    local out = {}
    out[1] = section_header_row(w, gtitle, right_lbl, right_fg, c)
    local axis_w = 6
    local gw = math.max(4, w - 2 - axis_w)
    local grows, peak = render_braille_graph(series, gw, gh, fixed_max, c)
    for i = 1, gh do
      local r = new_row(c.bg)
      push_seg(r, " ", c.fg, c.bg)
      local ax = string.rep(" ", axis_w)
      if i == 1 then
        ax = fit_cells(string.format("%.0f%s", peak, unit), axis_w - 1, true) .. " "
      elseif i == gh then
        ax = fit_cells("0" .. unit, axis_w - 1, true) .. " "
      end
      push_seg(r, ax, c.muted, c.bg)
      if #series == 0 and i == math.ceil(gh / 2) then
        push_seg(r, fit_cells("Collecting samples...", gw), c.muted, c.bg)
      else
        push_seg(r, grows[i].text, grows[i].fg, c.bg)
      end
      pad_row_to(r, w, c.fg, c.bg)
      out[#out + 1] = r
    end
    return out
  end

  local cpu_lbl = state.sys_cpu_pct and string.format("%.1f%%", state.sys_cpu_pct) or "n/a"
  local frm_lbl = string.format("avg %.1fms  p95 %.1fms", p.frame_avg_ms or 0, p.frame_p95_ms or 0)
  local left_box = build_graph_pane(left_w, "CPU HISTORY", cpu_lbl, level_color(c, state.sys_cpu_pct), state.hist_cpu, 100, "%")
  local right_box = build_graph_pane(right_w, "FRAME TIME", frm_lbl, c.accent2, state.hist_frame_ms, nil, "ms")
  for _, r in ipairs(merge_columns(left_box, left_w, right_box, right_w, c)) do
    rows[#rows + 1] = r
  end
  return rows
end

local function is_open()
  return state.win ~= nil and jot.ui.float.is_valid(state.win)
end

local function stop_timer()
  if state.timer ~= nil then
    pcall(jot.timer.clear, state.timer)
    state.timer = nil
  end
end

local paint
local start_timer

local function close_monitor()
  stop_timer()
  if state.win then pcall(jot.ui.float.close, state.win, true) end
  if state.buf then pcall(jot.ui.buffer.delete, state.buf) end
  state.win = nil
  state.buf = nil
  state.tab_hits = {}
  pcall(jot.editor.request_redraw)
end

local function open_selected_buffer()
  local item = state.buffers[state.selected]
  if not item or not item.index then return end
  close_monitor()
  pcall(jot.buffer.switch, item.index)
  pcall(jot.editor.request_redraw)
end

local function run_lua_gc()
  local before = collectgarbage("count") or 0
  collectgarbage("collect")
  local after = collectgarbage("count") or 0
  local freed = math.max(0, before - after)
  state.last_gc_note = string.format("GC -%.0fKB", freed)
  sample_now()
  paint()
end

local function handle_key(ev)
  local key = ev.key or 0
  local ch = ev.char or ""

  if key == 27 or key == 3 or ch == "q" then
    close_monitor()
    return true
  end

  if ch == "1" then
    state.view = 1
    paint()
    return true
  elseif ch == "2" then
    state.view = 2
    paint()
    return true
  elseif ch == "3" then
    state.view = 3
    paint()
    return true
  elseif key == 9 then
    if ev.shift then
      state.view = ((state.view - 2) % 3) + 1
    else
      state.view = (state.view % 3) + 1
    end
    paint()
    return true
  end

  if key == 32 or ch == " " or ch == "p" then
    state.paused = not state.paused
    if state.paused then
      stop_timer()
    else
      sample_now()
      start_timer()
    end
    paint()
    return true
  end

  if ch == "+" or ch == "=" then
    if state.rate_idx > 1 then
      state.rate_idx = state.rate_idx - 1
      if not state.paused then start_timer() end
      paint()
    end
    return true
  elseif ch == "-" or ch == "_" then
    if state.rate_idx < #RATES_MS then
      state.rate_idx = state.rate_idx + 1
      if not state.paused then start_timer() end
      paint()
    end
    return true
  end

  if ch == "g" then
    run_lua_gc()
    return true
  end

  if ch == "s" then
    state.sort_idx = (state.sort_idx % #SORT_MODES) + 1
    state.buffers = collect_buffers()
    paint()
    return true
  end

  if ch == "r" then
    state.hist_cpu = {}
    state.hist_jot_cpu = {}
    state.hist_rss_mb = {}
    state.hist_frame_ms = {}
    state.hist_lua_kb = {}
    state.last_gc_note = nil
    sample_now()
    paint()
    return true
  end

  if key == 1009 or ch == "j" then
    if state.view == 3 then
      state.core_scroll = state.core_scroll + 1
    elseif #state.buffers > 0 then
      state.selected = (state.selected % #state.buffers) + 1
    end
    paint()
    return true
  elseif key == 1008 or ch == "k" then
    if state.view == 3 then
      state.core_scroll = math.max(0, state.core_scroll - 1)
    elseif #state.buffers > 0 then
      state.selected = ((state.selected - 2) % #state.buffers) + 1
    end
    paint()
    return true
  end

  if key == 13 or key == 10 then
    if state.view ~= 3 then
      open_selected_buffer()
    end
    return true
  end

  return true
end

local function handle_mouse(ev)
  if not ev then return true end
  if ev.button == 4 then
    if state.view == 3 then
      state.core_scroll = math.max(0, state.core_scroll - 1)
    elseif #state.buffers > 0 then
      state.selected = math.max(1, state.selected - 1)
    end
    paint()
    return true
  elseif ev.button == 5 then
    if state.view == 3 then
      state.core_scroll = state.core_scroll + 1
    elseif #state.buffers > 0 then
      state.selected = math.min(#state.buffers, state.selected + 1)
    end
    paint()
    return true
  end

  if not ev.pressed or ev.button ~= 0 then return true end

  local body_row = ev.row
  local body_col = ev.col - 1

  if body_row == 1 then
    for _, hit in ipairs(state.tab_hits) do
      if body_col >= hit.c0 and body_col <= hit.c1 then
        state.view = hit.view
        paint()
        return true
      end
    end
  end

  if state.view ~= 3 and state.table_first_row > 0 and body_row >= state.table_first_row
      and body_row < state.table_first_row + state.table_row_count then
    local idx = state.table_scroll + (body_row - state.table_first_row) + 1
    if idx >= 1 and idx <= #state.buffers then
      local now = os.clock()
      if state.selected == idx and state.last_click_row == body_row and (now - state.last_click_time) < 0.45 then
        open_selected_buffer()
      else
        state.selected = idx
        state.last_click_row = body_row
        state.last_click_time = now
        paint()
      end
    end
  end

  return true
end

paint = function()
  local vp = jot.viewport.info() or {}
  local win_w = (vp.window and vp.window.width) or 100
  local win_h = (vp.window and vp.window.height) or 30

  local w = math.max(58, math.min(126, math.floor(win_w * 0.90)))
  local h = math.max(18, math.min(34, math.floor(win_h * 0.86)))
  if w > win_w - 2 then w = math.max(40, win_w - 2) end
  if h > win_h - 2 then h = math.max(14, win_h - 2) end
  local col = math.max(0, math.floor((win_w - w) / 2))
  local row = math.max(0, math.floor((win_h - h) / 2))
  local inner_w = math.max(20, w - 2)
  local inner_h = math.max(10, h - 2)

  local c = palette()
  local p = state.proc or {}
  local rows = {}

  -- Row 1: Clean header strip inside the flush outer border (title + tabs + live status).
  state.tab_hits = {}
  do
    local r = new_row(c.bg)
    push_seg(r, " Perf Monitor  ", c.accent, c.bg, true)
    local tabs = {
      { id = 1, label = " 1 Overview " },
      { id = 2, label = " 2 Buffers " },
      { id = 3, label = " 3 Cores " },
    }
    for _, t in ipairs(tabs) do
      local c0 = r.cells
      local active = state.view == t.id
      push_seg(r, t.label, active and c.sel_fg or c.muted, active and c.sel_bg or c.bg, active)
      state.tab_hits[#state.tab_hits + 1] = { view = t.id, c0 = c0, c1 = r.cells - 1 }
      push_seg(r, " ", c.fg, c.bg)
    end

    local status_mark = state.paused and "■ PAUSED" or "● LIVE"
    local status_fg = state.paused and c.warn or c.ok
    local rate_s = fmt_rate(RATES_MS[state.rate_idx])
    local pid_s = p.pid and ("PID " .. tostring(p.pid)) or ""
    local up_s = "UP " .. fmt_uptime(p.uptime_ms)
    local right_meta = string.format("%s  %s  %s  ", pid_s, up_s, rate_s)
    local total_right = cell_len(right_meta) + cell_len(status_mark) + 1
    local gap = inner_w - r.cells - total_right
    if gap >= 1 then
      push_seg(r, string.rep(" ", gap), c.fg, c.bg)
      push_seg(r, right_meta, c.muted, c.bg)
      push_seg(r, status_mark .. " ", status_fg, c.bg, true)
    else
      local compact = status_mark .. " " .. rate_s .. " "
      local cgap = inner_w - r.cells - cell_len(compact)
      if cgap >= 0 then
        push_seg(r, string.rep(" ", cgap), c.fg, c.bg)
        push_seg(r, compact, status_fg, c.bg, true)
      end
    end
    pad_row_to(r, inner_w, c.fg, c.bg)
    rows[#rows + 1] = r
  end

  -- Reserve 2 rows at bottom for internal divider + clean keybind footer (never clipped).
  local body_h = math.max(6, inner_h - 4)
  state.table_first_row = -1
  state.table_row_count = 0

  if state.read_err then
    rows[#rows + 1] = hrule_row(inner_w, c)
    local er = new_row(c.bg)
    push_seg(er, " " .. fit_cells("Telemetry error: " .. state.read_err .. " (press r to retry)", inner_w - 2), c.high, c.bg, true)
    pad_row_to(er, inner_w, c.fg, c.bg)
    rows[#rows + 1] = er
  elseif state.view == 1 then
    if inner_w >= 84 then
      local left_w = math.floor((inner_w - 1) * 0.52)
      local right_w = inner_w - 1 - left_w
      local top_h = math.max(7, math.min(9, math.floor((body_h - 1) * 0.52)))
      local bot_h = math.max(4, body_h - 1 - top_h)

      rows[#rows + 1] = hrule_row(inner_w, c, left_w, "┬")
      local cpu_rows = build_cpu_pane(left_w, top_h, c)
      local mem_rows = build_mem_pane(right_w, top_h, c)
      for _, mr in ipairs(merge_columns(cpu_rows, left_w, mem_rows, right_w, c)) do
        rows[#rows + 1] = mr
      end
      rows[#rows + 1] = hrule_row(inner_w, c, left_w, "┴")
      for _, br in ipairs(build_buffers_pane(inner_w, bot_h, #rows, false, c)) do
        rows[#rows + 1] = br
      end
    else
      -- Narrow terminal fallback: single-column stacked sections separated by crisp rules.
      rows[#rows + 1] = hrule_row(inner_w, c)
      local cpu_h = math.max(4, math.floor((body_h - 2) * 0.34))
      local mem_h = math.max(4, math.floor((body_h - 2) * 0.34))
      local buf_h = math.max(3, body_h - 2 - cpu_h - mem_h)
      for _, r in ipairs(build_cpu_pane(inner_w, cpu_h, c)) do rows[#rows + 1] = r end
      rows[#rows + 1] = hrule_row(inner_w, c)
      for _, r in ipairs(build_mem_pane(inner_w, mem_h, c)) do rows[#rows + 1] = r end
      rows[#rows + 1] = hrule_row(inner_w, c)
      for _, r in ipairs(build_buffers_pane(inner_w, buf_h, #rows, false, c)) do rows[#rows + 1] = r end
    end
  elseif state.view == 2 then
    rows[#rows + 1] = hrule_row(inner_w, c)
    local sub_h = math.max(4, math.min(8, math.floor((body_h - 1) * 0.34)))
    local buf_h = math.max(4, body_h - 1 - sub_h)
    for _, r in ipairs(build_buffers_pane(inner_w, buf_h, #rows, true, c)) do rows[#rows + 1] = r end
    rows[#rows + 1] = hrule_row(inner_w, c)
    for _, r in ipairs(build_subsystems_pane(inner_w, sub_h, c)) do rows[#rows + 1] = r end
  else
    rows[#rows + 1] = hrule_row(inner_w, c)
    for _, r in ipairs(build_cores_view(inner_w, body_h, c)) do rows[#rows + 1] = r end
  end

  -- Pad body so footer always anchors cleanly to the bottom row inside the frame.
  while #rows < inner_h - 2 do
    local er = new_row(c.bg)
    push_seg(er, string.rep(" ", inner_w), c.fg, c.bg)
    rows[#rows + 1] = er
  end
  while #rows > inner_h - 2 do
    table.remove(rows)
  end

  -- Bottom divider + clean internal footer bar.
  rows[#rows + 1] = hrule_row(inner_w, c)
  do
    local r = new_row(c.bg)
    local hints = {
      { "Space", " pause  " },
      { "+/-", " rate  " },
      { "1-3/Tab", " view  " },
      { "g", " GC  " },
      { "s", " sort  " },
      { "r", " reset  " },
      { "Enter", " open  " },
      { "q/Esc", " close" },
    }
    push_seg(r, " ", c.fg, c.bg)
    for _, hpair in ipairs(hints) do
      if r.cells + cell_len(hpair[1]) + cell_len(hpair[2]) >= inner_w then break end
      push_seg(r, hpair[1], c.accent, c.bg, true)
      push_seg(r, hpair[2], c.muted, c.bg)
    end
    pad_row_to(r, inner_w, c.fg, c.bg)
    rows[#rows + 1] = r
  end

  local lines = {}
  local spans = {}
  for i = 1, math.min(inner_h, #rows) do
    lines[i] = table.concat(rows[i].parts)
    spans[i] = rows[i].spans
  end

  -- Keep outer float border pure & unbroken (no title/footer text breaking ▁/▔).
  if not is_open() then
    state.buf = jot.ui.buffer.create(false, true)
    state.win = jot.ui.float.open(state.buf, {
      relative = "editor",
      col = col,
      row = row,
      width = w,
      height = h,
      border = "single",
      focusable = true,
      mouse = true,
      zindex = 70,
      fg = c.fg,
      bg = c.bg,
      border_fg = c.border,
      on_key = handle_key,
      on_mouse = handle_mouse,
    })
  else
    jot.ui.float.configure(state.win, {
      col = col,
      row = row,
      width = w,
      height = h,
    })
  end

  if is_open() then
    jot.ui.buffer.set_lines(state.buf, 0, -1, false, lines)
    for idx, row_spans in pairs(spans) do
      jot.ui.float.set_spans(state.win, idx, row_spans)
    end
  end
  pcall(jot.editor.request_redraw)
end

start_timer = function()
  stop_timer()
  if not (jot.timer and type(jot.timer.set_interval) == "function") then return end
  local rate = RATES_MS[state.rate_idx] or 1000
  local ok, id = pcall(jot.timer.set_interval, rate, function()
    if not is_open() then
      stop_timer()
      return
    end
    if state.paused then return end
    sample_now()
    paint()
  end)
  if ok and id then
    state.timer = id
  end
end

local function open_monitor()
  if is_open() then
    close_monitor()
    return
  end
  state.paused = false
  state.last_gc_note = nil
  sample_now()
  paint()
  start_timer()
  -- Quick warmup tick so CPU delta percentages populate promptly after open.
  if jot.timer and type(jot.timer.set_timeout) == "function" then
    pcall(jot.timer.set_timeout, 180, function()
      if is_open() and not state.paused then
        sample_now()
        paint()
      end
    end)
  end
end

jot.command("PerfMonitor", open_monitor, "Open live performance and resource monitor")
jot.command("Top", open_monitor, "Open live performance and resource monitor")
jot.command("Htop", open_monitor, "Open live performance and resource monitor")
jot.keymap.set("n", "Space u b", open_monitor, "Performance monitor (btop)")

jot.perf_monitor = {
  open = open_monitor,
  close = close_monitor,
  toggle = open_monitor,
}

return jot.perf_monitor
