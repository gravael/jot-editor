-- Colorizer (features/colorizer.lua): highlights #RRGGBB, #RGB, and rgb(r,g,b)
-- literals in the visible viewport using exact 24-bit background decorations
-- with WCAG-contrasting foreground text.

local PRIORITY = 55
local DEBOUNCE_MS = 150

local enabled = true
local owned = {}
local last_vp_key = ""
local pending_timer = false

local function is_enabled()
  if not enabled then
    return false
  end
  local ok, v = pcall(jot.config.get_bool, "colorizer", true)
  if ok and v == false then
    return false
  end
  return true
end

local function contrast_fg(r, g, b)
  local lum = (0.299 * r + 0.587 * g + 0.114 * b)
  return lum >= 145 and "#000000" or "#ffffff"
end

local function release(buf)
  local ids = owned[buf]
  if not ids then
    return
  end
  for i = 1, #ids do
    pcall(jot.decoration.delete, buf, ids[i])
  end
  owned[buf] = nil
end

local function release_all()
  for buf, _ in pairs(owned) do
    release(buf)
  end
  last_vp_key = ""
end

local function scan_line(line)
  local matches = nil
  local has_hash = line:find("#", 1, true) ~= nil
  local has_rgb = line:find("rgb(", 1, true) ~= nil
  if not has_hash and not has_rgb then
    return nil
  end

  if has_hash then
    local pos = 1
    while true do
      local s, e, hex = line:find("#(%x%x%x%x%x%x)", pos)
      if not s then
        break
      end
      local after = line:sub(e + 1, e + 1)
      if not after:match("[%w_]") then
        local r = tonumber(hex:sub(1, 2), 16)
        local g = tonumber(hex:sub(3, 4), 16)
        local b = tonumber(hex:sub(5, 6), 16)
        matches = matches or {}
        matches[#matches + 1] = {
          col = s,
          width = e - s + 1,
          bg = "#" .. hex:lower(),
          fg = contrast_fg(r, g, b),
        }
      end
      pos = e + 1
    end

    pos = 1
    while true do
      local s, e, hex = line:find("#(%x%x%x)", pos)
      if not s then
        break
      end
      local after = line:sub(e + 1, e + 1)
      if not after:match("[%w_]") then
        local r1, g1, b1 = hex:sub(1, 1), hex:sub(2, 2), hex:sub(3, 3)
        local full = (r1 .. r1 .. g1 .. g1 .. b1 .. b1):lower()
        local r = tonumber(r1 .. r1, 16)
        local g = tonumber(g1 .. g1, 16)
        local b = tonumber(b1 .. b1, 16)
        matches = matches or {}
        matches[#matches + 1] = {
          col = s,
          width = e - s + 1,
          bg = "#" .. full,
          fg = contrast_fg(r, g, b),
        }
      end
      pos = e + 1
    end
  end

  if has_rgb then
    local pos = 1
    while true do
      local s, e, rs, gs, bs = line:find("rgb%(%s*(%d+)%s*,%s*(%d+)%s*,%s*(%d+)%s*%)", pos)
      if not s then
        break
      end
      local r, g, b = tonumber(rs), tonumber(gs), tonumber(bs)
      if r and g and b and r <= 255 and g <= 255 and b <= 255 then
        matches = matches or {}
        matches[#matches + 1] = {
          col = s,
          width = e - s + 1,
          bg = string.format("#%02x%02x%02x", r, g, b),
          fg = contrast_fg(r, g, b),
        }
      end
      pos = e + 1
    end
  end

  return matches
end

local function refresh(force)
  local vp = jot.viewport.info()
  if not vp or not vp.pane or not vp.buffer then
    return
  end
  local buf = vp.pane.buffer
  if not buf or buf < 1 then
    return
  end
  if not is_enabled() then
    release(buf)
    last_vp_key = ""
    return
  end
  local first_line = vp.buffer.first_line or 1
  local last_line = vp.buffer.last_line or first_line
  local key = tostring(buf) .. ":" .. tostring(first_line) .. ":" .. tostring(last_line)
  if not force and key == last_vp_key then
    return
  end
  last_vp_key = key

  release(buf)
  local ids = {}
  for row = first_line, last_line do
    local line = jot.buffer.get_line(row)
    if line and #line >= 4 then
      local hits = scan_line(line)
      if hits then
        for i = 1, #hits do
          local h = hits[i]
          local id = jot.decoration.set(buf, {
            row = row,
            col = h.col,
            width = h.width,
            bg = h.bg,
            fg = h.fg,
            priority = PRIORITY,
          })
          if id and id ~= false then
            ids[#ids + 1] = id
          end
        end
      end
    end
  end
  if #ids > 0 then
    owned[buf] = ids
  end
end

local function schedule_refresh(force)
  if force then
    last_vp_key = ""
  end
  if jot.timer and type(jot.timer.set_timeout) == "function" then
    if pending_timer then
      return
    end
    pending_timer = true
    pcall(jot.timer.set_timeout, DEBOUNCE_MS, function()
      pending_timer = false
      refresh(force)
    end)
    return
  end
  refresh(force)
end

local function toggle()
  enabled = not enabled
  if enabled then
    refresh(true)
    jot.notify("Colorizer enabled")
  else
    release_all()
    jot.notify("Colorizer disabled")
  end
end

jot.autocmd("BufOpen", function()
  schedule_refresh(true)
end)
jot.autocmd("BufChange", function()
  schedule_refresh(true)
end)
jot.autocmd("CursorMoved", function()
  refresh(false)
end)

jot.command("ColorizerToggle", toggle, "Toggle inline hex/rgb color highlighting")
jot.keymap.set("n", "Space u c", toggle, "Toggle colorizer")

jot.colorizer = {
  toggle = toggle,
  refresh = function() refresh(true) end,
  scan_line = scan_line,
}

return jot.colorizer
