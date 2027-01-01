-- Fast buffer switching & batch ops (features/quick_buf.lua):
-- Space Tab / Space b p flips to the previous MRU buffer in 1 chord,
-- Space b Shift+S saves all dirty buffers, Space b Shift+O closes other tabs.

local prev_buf = nil
local cur_buf = nil

local function track_buf()
  local cur = nil
  pcall(function() cur = jot.buffer.current() end)
  if cur and cur ~= cur_buf then
    if cur_buf then
      prev_buf = cur_buf
    end
    cur_buf = cur
  end
end

local function flip_previous()
  track_buf()
  local list = jot.buffer.list() or {}
  if prev_buf then
    for _, b in ipairs(list) do
      if b.index == prev_buf and not b.active then
        jot.buffer.switch(prev_buf)
        return true
      end
    end
  end
  -- Fallback: switch to any other named or modified buffer.
  for _, b in ipairs(list) do
    if not b.active and ((b.path and b.path ~= "") or b.modified) then
      jot.buffer.switch(b.index)
      return true
    end
  end
  jot.notify("No previous buffer")
  return false
end

local function save_all()
  local list = jot.buffer.list() or {}
  local saved = 0
  for _, b in ipairs(list) do
    if b.modified and type(b.path) == "string" and b.path ~= "" then
      local ok = pcall(jot.file.save_buffer, b.index)
      if ok then saved = saved + 1 end
    end
  end
  if saved == 0 then
    jot.notify("SaveAll: no modified buffers")
  else
    jot.notify(string.format("Saved %d buffer%s", saved, saved == 1 and "" or "s"))
  end
  return saved
end

local function close_others()
  local cur = jot.buffer.current()
  local list = jot.buffer.list() or {}
  local targets = {}
  for _, b in ipairs(list) do
    if b.index ~= cur and not b.modified then
      targets[#targets + 1] = b.index
    end
  end
  -- Close from highest index down so earlier buffer indices stay valid.
  table.sort(targets, function(a, b) return a > b end)
  local closed = 0
  for _, idx in ipairs(targets) do
    local ok = pcall(jot.file.close, idx)
    if ok then closed = closed + 1 end
  end
  jot.notify(string.format("Closed %d other buffer%s", closed, closed == 1 and "" or "s"))
  return closed
end

jot.autocmd("BufEnter", track_buf)
jot.autocmd("BufOpen", track_buf)

jot.command("SaveAll", save_all, "Save all modified named buffers")
jot.command("CloseOtherBuffers", close_others, "Close all unmodified buffers except current")
jot.command("BufferFlip", flip_previous, "Switch to the previously active buffer")

jot.keymap.set("n", "Space Tab", flip_previous, "Flip previous buffer")
jot.keymap.set("n", "Space b p", flip_previous, "Previous MRU buffer")
jot.keymap.set("n", "Space b Shift+S", save_all, "Save all buffers")
jot.keymap.set("n", "Space b Shift+O", close_others, "Close other buffers")

jot.quick_buf = {
  flip = flip_previous,
  save_all = save_all,
  close_others = close_others,
}

return jot.quick_buf
