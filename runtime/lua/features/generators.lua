-- Quick inline generators (features/generators.lua): insert RFC 4122 v4 UUID,
-- YYYY-MM-DD date, ISO-8601 UTC timestamp, or Unix epoch at cursor.

local seeded = false
local function ensure_seed()
  if seeded then return end
  seeded = true
  local s = os.time() + math.floor(os.clock() * 1e6)
  math.randomseed(s)
  math.random(); math.random()
end

local function make_uuid_v4()
  ensure_seed()
  local template = "xxxxxxxx-xxxx-4xxx-yxxx-xxxxxxxxxxxx"
  return (template:gsub("[xy]", function(c)
    local v = (c == "x") and math.random(0, 15) or math.random(8, 11)
    return string.format("%x", v)
  end))
end

local function insert_at_cursor(text)
  local buf = jot.buffer.current()
  if not buf then return false end
  local row, col = jot.buffer.cursor()
  row = row or 1
  col = col or 1
  local line = jot.buffer.get_line(row, buf) or ""
  local pos = math.max(1, math.min(#line + 1, col))
  local updated = line:sub(1, pos - 1) .. text .. line:sub(pos)
  jot.buffer.set_line(row, updated, buf)
  jot.cursor.set(row, pos + #text)
  return true
end

local function insert_uuid()
  local u = make_uuid_v4()
  insert_at_cursor(u)
  jot.notify("Inserted UUID " .. u)
  return u
end

local function insert_date()
  local d = os.date("%Y-%m-%d")
  insert_at_cursor(d)
  return d
end

local function insert_iso_time()
  local t = os.date("!%Y-%m-%dT%H:%M:%SZ")
  insert_at_cursor(t)
  return t
end

local function insert_epoch()
  local e = tostring(os.time())
  insert_at_cursor(e)
  return e
end

jot.command("InsertUuid", insert_uuid, "Insert a random v4 UUID at cursor")
jot.command("InsertDate", insert_date, "Insert YYYY-MM-DD date at cursor")
jot.command("InsertIsoTime", insert_iso_time, "Insert UTC ISO-8601 timestamp at cursor")
jot.command("InsertEpoch", insert_epoch, "Insert current Unix epoch seconds at cursor")

jot.keymap.set("n", "Space r u", insert_uuid, "Insert UUID v4")
jot.keymap.set("n", "Space r n", insert_date, "Insert date (YYYY-MM-DD)")

jot.generators = {
  uuid = insert_uuid,
  date = insert_date,
  iso_time = insert_iso_time,
  epoch = insert_epoch,
}

return jot.generators
