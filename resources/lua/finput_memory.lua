-- Usage belongs to a (language, reading, typed code, text) choice. Keep
-- both time scales in the existing row so rollback and deletion stay atomic
-- at the row level. Reading an old row never rewrites it.
local M = {}
local day = 86400
local user_ok, user_mod = pcall(require, "finput_user")

local function clamp(value, lo, hi, fallback)
  if type(value) ~= "number" or value ~= value then return fallback end
  if value < lo then return lo end
  if value > hi then return hi end
  return value
end

local function memory_cfg()
  if not user_ok or type(user_mod) ~= "table" or type(user_mod.config) ~= "function" then
    return nil
  end
  local cfg = user_mod.config()
  return cfg and type(cfg.memory) == "table" and cfg.memory or nil
end

local function fade(value, elapsed, days)
  return value * 0.5 ^ (elapsed / (day * days))
end

function M.decode(raw)
  if not raw then return end
  local stable, recent, extra, time = raw:match("^v2:([%d.]+):([%d.]+)([;:%da-f.]*)\t(%d+)$")
  if not time then
    recent, time = raw:match("^([%d.]+)\t(%d+)$")
    if not time then recent, time = raw, "0" end
  end
  recent, time = tonumber(recent), tonumber(time)
  if not recent or not time or time > 253402300799 then return end
  local apps = {}
  for id, score, stamp in (extra or ""):gmatch(";([a-f%d]+):([%d.]+):(%d+)") do
    if #id == 16 and tonumber(score) and tonumber(stamp) <= 253402300799 then
      apps[#apps+1] = {id=id, score=tonumber(score), time=tonumber(stamp)}
      if #apps == 4 then break end
    end
  end
  return {recent=recent, stable=tonumber(stable), time=time, apps=apps}
end

function M.encode(item)
  if not item.stable then return item.recent .. "\t" .. item.time end
  local extra = ""
  for _, a in ipairs(item.apps or {}) do
    extra = extra .. (";%s:%.4f:%d"):format(a.id, a.score, a.time)
  end
  return ("v2:%.6f:%.6f%s\t%d"):format(item.stable, item.recent, extra, item.time)
end

local function levels(item, now)
  if not item then return 0, 0 end
  local age = item.time > 0 and math.max(0, now - item.time) or 0
  -- Old counts have no evidence of how many different days were involved.
  if not item.stable then return fade(item.recent, age, 30), 0 end
  local cfg = memory_cfg()
  local recent_hl = cfg and clamp(cfg.recent_half_life_days, 0.5, 365, 4) or 4
  local stable_hl = cfg and clamp(cfg.stable_half_life_days, 1, 730, 60) or 60
  return fade(item.recent, age, recent_hl), fade(item.stable, age, stable_hl)
end

local function app_score(item, now, app)
  if item and app and app ~= "" then
    local cfg = memory_cfg()
    local app_hl = cfg and clamp(cfg.app_half_life_days, 0.5, 365, 14) or 14
    -- Decay each history independently before merging under the normal cap.
    local total = 0
    for _, a in ipairs(item.apps or {}) do
      if a.id == app:sub(1, 16) or a.id == app:sub(18) then
        total = total + fade(a.score, math.max(0, now - a.time), app_hl)
      end
    end
    return math.min(6, total)
  end
  return 0
end

function M.application(ctx)
  if not ctx then return "" end
  local current = ctx:get_property("finput_application") or ""
  if #current ~= 16 or not current:match("^[a-f%d]+$") then return "" end
  -- Keep existing per-app rows readable during the identity migration.
  local legacy = ctx:get_property("finput_application_legacy") or ""
  if #legacy == 16 and legacy:match("^[a-f%d]+$") and legacy ~= current then
    return current .. "~" .. legacy
  end
  return current
end

-- Keep the four most recently used applications inside the same undoable row.
function M.observe(item, weight, now, app)
  local recent, stable = levels(item, now)
  -- Local civil days, including DST changes. A burst can add at most one
  -- point of lasting evidence per day, regardless of how often it repeats.
  if item and item.time > 0 and now > item.time and
      (now - item.time <= 30 * day or stable >= 0.1) and
      os.date("%Y%j", now) ~= os.date("%Y%j", item.time) then
    stable = math.min(12, stable + 1)
  end
  local apps = {}
  local primary, legacy
  if app then
    primary, legacy = app:match("^([a-f%d]+)~([a-f%d]+)$")
    if not primary then primary = app:match("^[a-f%d]+$") end
  end
  if primary and #primary == 16 then
    apps[1] = {id=primary, score=math.min(6, app_score(item, now, app) + weight), time=now}
  end
  for _, a in ipairs(item and item.apps or {}) do
    if a.id ~= primary and a.id ~= legacy and #apps < 4 then
      apps[#apps+1] = a
    end
  end
  return {recent=math.min(24, recent + weight), stable=stable, time=now, apps=apps}
end

function M.score(item, now)
  local recent, stable = levels(item, now)
  return recent + stable
end

function M.faded(item, now)
  return item and item.stable and M.score(item, now) < 0.1
end

-- Exact readings use a bounded advantage. Ties retain the order established
-- by deliberate selection. Older habits resurface as temporary topics fade.
function M.priority(item, now, app)
  local recent, stable = levels(item, now)
  local topic = math.min(2, recent) + math.min(2, math.max(0, recent - 3) * 0.5)
  local cfg = memory_cfg()
  local scale = cfg and clamp(cfg.priority_scale, 0, 3, 1) or 1
  return math.floor(100 * scale * (topic + math.min(1.5, stable * 0.4) + app_score(item, now, app) * 0.12) + 0.5)
end

-- Only break close contextual ties. A single choice already has a short
-- session boost, so do not give it a second large bonus in the model.
function M.bias(item, now, app)
  local recent, stable = levels(item, now)
  local cfg = memory_cfg()
  local scale = cfg and clamp(cfg.bias_scale, 0, 3, 1) or 1
  return math.min(1, scale * (math.max(0, recent - 2) / 24 + stable / 5 + app_score(item, now, app) / 12))
end

return M
