-- Run with the same configuration and clock on both sides of a profile transfer.
package.path = arg[1] .. "/?.lua;" .. package.path
local linux = require("finput_memory")
local windows = assert(loadfile(arg[2]))()
local id = require("finput_user").api.app_hash("Code.exe")
local legacy = "0123456789abcdef"
local dual = id .. "~" .. legacy
local day, start = 86400, 1735732800

local function same(row, now)
  local a, b = linux.decode(row), windows.decode(row)
  assert(linux.encode(a) == windows.encode(b))
  for _, age in ipairs({0, 4, 14, 30, 60, 180}) do
    local t = now + age * day
    assert(linux.score(a, t) == windows.score(b, t))
    assert(linux.priority(a, t, dual) == windows.priority(b, t, id))
    assert(linux.faded(a, t) == windows.faded(b, t))
  end
end

local row
for i = 0, 89 do
  local now = start + i * day
  local weight = i % 3 == 0 and 2 or 0.2
  local a = linux.encode(linux.observe(linux.decode(row), weight, now, dual))
  local b = windows.encode(windows.observe(windows.decode(row), weight, now, id))
  assert(a == b)
  row = i % 2 == 0 and a or b
  same(row, now)
end

local old = linux.observe(nil, 4, start, legacy)
local merged = linux.observe(old, 1, start + 14 * day, dual)
assert(#merged.apps == 1 and merged.apps[1].id == id and merged.apps[1].score == 3)
same(linux.encode(merged), start + 14 * day)
print("PASS 90 days of Windows/Linux learning, decay, ranking and migration")
