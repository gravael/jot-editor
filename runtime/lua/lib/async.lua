local M = {}
local managed = setmetatable({}, { __mode = "k" })
local request = {}

local function pack(...)
  return { n = select("#", ...), ... }
end

function M.await(start)
  assert(type(start) == "function", "async.await expects a registration function")
  assert(managed[coroutine.running()], "async.await must run inside async.run")
  local values = pack(coroutine.yield(request, start))
  if not values[1] then error(values[2], 2) end
  return unpack(values, 2, values.n)
end

function M.run(fn, done)
  assert(type(fn) == "function", "async.run expects a function")
  assert(done == nil or type(done) == "function", "async.run expects a completion function")
  local thread = coroutine.create(fn)
  managed[thread] = true
  local state, pending = "running", nil
  local task = {}

  local function finish(ok, ...)
    state = ok and "done" or "failed"
    managed[thread] = nil
    thread = nil
    local callback = done
    done = nil
    if callback then
      callback(ok, ...)
    elseif not ok then
      error((...), 0)
    end
  end

  function task:status()
    return state
  end

  function task:cancel()
    if state ~= "waiting" then return false end
    local wait = pending
    wait.resume = nil
    managed[thread] = nil
    thread, done, pending = nil, nil, nil
    state = "cancelled"
    local cancel = wait.cancel
    wait.cancel = nil
    if cancel then cancel() end
    return true
  end

  local resume
  resume = function(values)
    while true do
      state = "running"
      local result = pack(coroutine.resume(thread, unpack(values, 1, values.n)))
      if not result[1] or coroutine.status(thread) == "dead" then
        return finish(unpack(result, 1, result.n))
      end
      if result[2] ~= request then
        return finish(false, "use async.await instead of yielding directly")
      end

      local wait = {}
      state, pending = "waiting", wait
      -- A synchronous callback must wait until registration returns.
      wait.resume = function(reply)
        values = reply
      end
      values = nil
      local ok, cancel = pcall(result[3], function(...)
        local deliver = wait.resume
        wait.resume, wait.cancel = nil, nil
        if deliver then deliver(pack(true, ...)) end
      end)
      if state == "cancelled" then
        if ok and type(cancel) == "function" then cancel() end
        return
      end
      if not ok then
        values = pack(false, cancel)
      elseif cancel ~= nil and type(cancel) ~= "function" then
        values = pack(false, "async.await registration must return a cancellation function or nil")
      end
      if not values then
        wait.cancel = cancel
        wait.resume = function(reply)
          pending = nil
          resume(reply)
        end
        return
      end
      wait.resume, pending = nil, nil
    end
  end

  resume(pack())
  return task
end

function M.sleep(ms)
  assert(type(ms) == "number" and ms >= 0 and ms <= 2147483647 and ms % 1 == 0,
    "async.sleep expects a non-negative integer delay in milliseconds")
  M.await(function(resolve)
    local id = jot.timer.set_timeout(ms, resolve)
    if id == 0 then error("could not schedule timer", 0) end
    return function() jot.timer.clear(id) end
  end)
end

function M.capture(command, cwd)
  return M.await(function(resolve)
    if not jot.job.capture(command, cwd, resolve) then
      error("could not queue job", 0)
    end
  end)
end

return M
