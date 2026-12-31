local M = {}
local path = (os.getenv("FINPUT_DATA") or "data") .. "/finput_zh_prediction.tsv"
local index_off, index_sz, body_offset, fh
-- Segmentation and correction share a bounded cache of ranked buckets (pure-Lua fallback).
local buckets, parsed, order = {}, {}, {}
local max_buckets = 16
local native, native_attempted

local function get_native()
  if native_attempted then return native end
  native_attempted = true
  local host = os.getenv("FINPUT_ZH_LM_HOST")
  local loader = host and package.loadlib(host, "luaopen_finput_zh_lm")
  if loader then
    local ok, mod = pcall(loader)
    if ok and type(mod) == "table" and mod.index_has and mod.index_exact then
      native = mod
    end
  end
  return native
end

local function ensure_index()
  if index_off ~= nil then return index_off ~= false end
  fh = io.open(path, "rb")
  if not fh then
    index_off = false
    return false
  end
  local offset = 0
  index_off, index_sz = {}, {}
  for line in fh:lines() do
    local key, size = line:match("^([a-z]+)\t(%d+)$")
    if not key then break end
    size = tonumber(size)
    index_off[key] = offset
    index_sz[key] = size
    offset = offset + size
  end
  body_offset = fh:seek()
  return true
end

function M.has_prefix(prefix)
  local mod = get_native()
  if mod then return mod.index_has(prefix) end
  if not ensure_index() then return false end
  return index_off[prefix] ~= nil
end

function M.bucket(prefix)
  if buckets[prefix] ~= nil then return buckets[prefix] end
  if not ensure_index() then return "" end
  local off = index_off[prefix]
  if not off then return "" end
  local body = ""
  if body_offset and fh and fh:seek("set", body_offset + off) then
    body = fh:read(index_sz[prefix]) or ""
  end
  if #order >= max_buckets then
    local evicted = table.remove(order, 1)
    buckets[evicted] = nil
    parsed[evicted] = nil
  end
  buckets[prefix] = body
  order[#order + 1] = prefix
  return body
end

local function ensure_parsed(prefix)
  local map = parsed[prefix]
  if map ~= nil then return map end
  local body = M.bucket(prefix)
  if body == "" then return nil end
  map = {}
  for flat, syllables, text in body:gmatch("([a-z]+)\t([a-z ]+)\t([^\n]+)\n") do
    local rows = map[flat]
    if not rows then
      rows = {syllables, text}
      map[flat] = rows
    else
      rows[#rows + 1] = syllables
      rows[#rows + 1] = text
    end
  end
  parsed[prefix] = map
  return map
end

function M.find_exact(flat, syllables, limit)
  limit = limit or 3
  local mod = get_native()
  if mod then return mod.index_exact(flat, syllables, limit) end
  local map = ensure_parsed(flat:sub(1, 4))
  local entries = map and map[flat]
  if not entries then return nil end
  if not syllables then
    local cap = math.min(#entries, limit * 2)
    if cap == #entries then return entries end
    local out = {}
    for k = 1, cap do out[k] = entries[k] end
    return out
  end
  local out = {}
  for k = 1, #entries, 2 do
    if entries[k] == syllables then
      out[#out + 1] = entries[k]
      out[#out + 1] = entries[k + 1]
      if #out >= limit * 2 then break end
    end
  end
  return #out > 0 and out or nil
end

function M.completions(input, text, emit)
  local head_length = utf8.len(text)
  if not head_length or head_length < 2 then return end
  local mod = get_native()
  if mod and mod.index_completions then
    local rows = mod.index_completions(input, text, head_length)
    if rows then
      for i = 1, #rows, 4 do
        emit(rows[i], rows[i + 1], rows[i + 2], rows[i + 3])
      end
    end
    return
  end
  local flat = input:gsub("'", "")
  local prefix_pattern = "^" .. string.rep("[a-z]+ ", head_length)
  local body = M.bucket("next" .. flat:sub(1, 4))
  local row_pattern = "\n(" .. flat .. "[a-z]*)\t([a-z ]+)\t([^\t\n]+)\t([01])\t([^\n]+)"
  for full, code, weight, category, candidate in ("\n" .. body):gmatch(row_pattern) do
    if #candidate > #text and candidate:sub(1, #text) == text then
      local prefix = code:match(prefix_pattern)
      if prefix and input:match("^" .. prefix:sub(1, -2):gsub(" ", "'?") .. "$") then
        emit(candidate, tonumber(weight), #full - #flat, category == "1")
      end
    end
  end
end

return M
