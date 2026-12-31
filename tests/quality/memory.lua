-- Executed only as the disposable learning regression profile's rime.lua.
-- Use explicit times and real LevelDB rows, without changing the system clock.
local memory = require("finput_memory")
local context = require("finput_context")
local day = 86400
local now = os.time()
local function close(a, b) assert(math.abs(a - b) < 0.00001) end

local burst
for i = 1, 100 do burst = memory.observe(burst, 2, now) end
assert(burst.stable == 0 and burst.recent == 24)
close(memory.score(burst, now + 4 * day), 12)
close(memory.score(burst, now - day), 24)
assert(memory.faded(burst, now + 40 * day))

local habit
for days = 7, 0, -1 do
  local t = now - days * day
  habit = memory.observe(habit, 0.2, t)
  local repeated = memory.observe(habit, 2, t)
  assert(repeated.stable == habit.stable)
  habit = memory.decode(memory.encode(habit))
end
assert(habit.stable > 6 and habit.stable <= 7)
assert(memory.priority(burst, now) > memory.priority(habit, now))
assert(memory.priority(burst, now + 30 * day) < memory.priority(habit, now + 30 * day))
close(memory.score(habit, now + 60 * day), habit.stable / 2 + habit.recent / 32768)
assert(memory.score(habit, now + 30 * day) > memory.score(burst, now + 30 * day))
assert(memory.score(memory.decode("3"), now) == 3)
close(memory.score(memory.decode("2.5\t" .. (now - 30 * day)), now), 1.25)
assert(memory.decode("broken") == nil)

local state = {recent={["核查"]=now, ["見直す"]=now}}
local ctx = {get_property=function() return "" end}
for _, word in ipairs({"核查", "見直す"}) do
  assert(context.preference(state, ctx, word, habit, 0) > context.preference(state, ctx, word, nil, 0))
  assert(context.preference(state, ctx, word, habit, 1) == 0)
end

local a, b = "0123456789abcdef", "fedcba9876543210"
local api = require("finput_user").api
assert(api.app_hash("Code.exe") == api.app_hash("/usr/bin/code"))
assert(api.app_hash("编辑器😀.desktop") == api.app_hash("编辑器😀.exe"))
local ids = {finput_application=a, finput_application_legacy=b}
local app = memory.application({get_property=function(_, k) return ids[k] end})
local old = memory.observe(nil, 2, now, b)
assert(memory.priority(old, now, app) == memory.priority(old, now, b))
local both = memory.observe(old, 1, now, a)
local migrated = memory.decode(memory.encode(memory.observe(both, 1, now, app)))
assert(#migrated.apps == 1 and migrated.apps[1].id == a and migrated.apps[1].score == 4)
assert(memory.observe(migrated, 1, now, app).apps[1].score == 5)
local x, y = memory.observe(nil, 2, now, a), memory.observe(nil, 2, now, b)
assert(memory.priority(x, now) == memory.priority(y, now))
assert(memory.priority(x, now, a) > memory.priority(y, now, a))
assert(memory.priority(x, now, b) < memory.priority(y, now, b))
assert(memory.priority(x, now + 180 * day, a) == memory.priority(y, now + 180 * day, a))
local many = x
for i = 1, 5 do many = memory.observe(many, 1, now, ("%016x"):format(i)) end
many = memory.decode(memory.encode(many))
assert(#many.apps == 4 and memory.priority(many, now, a) == memory.priority(many, now))
assert(not memory.encode(memory.observe(x, 1, now, "editor.exe")):find("editor"))
assert(memory.decode("v2:1.000000:2.000000\t123").recent == 2)
assert(context.following_text("を修理。続き", true, 6) == "を修理")
assert(context.following_text("，账目", false, 6) == "")

local old = now - 40 * day
burst.time, habit.time = old, old
do
  local db = LevelDb("finput_words")
  assert(db:open())
  local function write(key, value) assert(db:update(key, value)) end
  for _, key in ipairs({"finput_zh/gongshi", "finput_zh_usage/gongshi/gongshi/公式",
      "finput_zh_usage/gongshi/gongshi/共识", "finput_ja/hashi", "finput_ja_usage/hashi"}) do
    db:erase(key)
  end
  write("finput_zh/shijian", "事件")
  write("finput_zh_usage/shijian/shijian/事件", memory.encode(burst))
  write("finput_zh/hecha", "核查\n喝茶")
  write("finput_zh_usage/hecha/hecha/核查", memory.encode(burst))
  write("finput_zh_usage/hecha/hecha/喝茶", memory.encode(habit))
  write("finput_ja/kikai", "機械\n機会")
  write("finput_ja_usage/kikai", memory.encode(burst) .. "\t機械\n" .. memory.encode(habit) .. "\t機会")
  write("finput_zh/panlulu", "\t潘露露")
  write("finput_zh_usage/panlulu/panlulu/潘露露", memory.encode(burst))
  write("finput_zh/dayanzo", "\t大岩总")
end
collectgarbage("collect")
-- Querying an unrelated prefix must not expand imported words. The first
-- fuzzy l/n query must visit both initials once, even across later lookups.
do
  local seen, keys = {}, {"nihao", "lihao", "banben"}
  local config = {}
  function config:get_map(path)
    assert(path == "finput_words")
    return {keys=function() return keys end}
  end
  function config:get_list(path)
    if path == "speller/algebra" then
      return {size=1, get_value_at=function() return {value="derive/^n/l/"} end}
    end
    local reading = path:match("^finput_words/(.+)$")
    if reading then seen[reading] = (seen[reading] or 0) + 1 end
  end
  local schema = {schema_id="lazy_fixture_zh", config=config}
  local lookup = require("finput_words").lookup_flexible
  local function ignore() end
  lookup(schema, "zg", ignore)
  assert(not next(seen))
  lookup(schema, "lh", ignore)
  lookup(schema, "nh", ignore)
  assert(seen.nihao == 1 and seen.lihao == 1 and not seen.banben)
  lookup(schema, "bb", ignore)
  assert(seen.banben == 1)
end

-- Exercise compact postings with distinct equivalent spellings of the
-- same two syllables. Both abbreviated and full lookup must deduplicate.
do
  local config, keys = {}, {}
  for i = 1, 260 do keys[i] = "ni" .. ("'"):rep(i) .. "hao" end
  function config:get_map() return {keys=function() return keys end} end
  function config:get_list(path)
    if path:match("^finput_words/") then
      return {size=1, get_value_at=function() return {value="你好"} end}
    end
  end
  local schema = {schema_id="compact_fixture_zh", config=config}
  local matches = require("finput_words").collect_configured_matches
  for _, input in ipairs({"nh", "nihao"}) do
    local result = matches(schema, input)
    assert(#result == 1 and result[1].text == "你好")
  end
end

-- Loading and unavailable are distinct. A deferred native loader must not
-- synchronously open the large fallback file on the first two-kana input.
do
  local pending, ready, opens = true, false, 0
  local mod = {
    lattice_pending=function() return pending end,
    lattice_ready=function() return ready end,
    sentence=function() return {"日本"} end,
  }
  local env = setmetatable({
    package={loadlib=function() return function() return mod end end},
    io={open=function() opens = opens + 1 end},
  }, {__index=_G})
  local decode = assert(loadfile(os.getenv("FINPUT_DATA") .. "/lua/finput_sentence.lua", "t", env))()
  local state = {probes={}}
  assert(not decode("にほ", state) and opens == 0)
  pending = false
  assert(not decode("にほ", state) and opens == 1)
  ready = true
  assert(decode("にほ", state)[1] == "日本" and not state.probes and opens == 1)
end

assert(io.open(os.getenv("FINPUT_PROFILE") .. "/memory-test.ok", "w")):close()
