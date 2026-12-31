-- Bounded N-best decoding over readings, with Mozc word and connection costs.
-- The compact immutable tables are shared by translators in the same Lua state.
local digits = require("finput_digits")
local model
local native, native_attempted = nil, false
local unpack = string.unpack

local function get_native()
  if native_attempted then return native end
  native_attempted = true
  local host = os.getenv("FINPUT_JA_LM_HOST")
  local loader = host and package.loadlib(host, "luaopen_finput_ja_lm")
  if loader then
    local ok, mod = pcall(loader)
    if ok and type(mod) == "table" and mod.lattice_ready and mod.sentence then
      native = mod
    end
  end
  return native
end

local function load_model()
  local file = io.open((os.getenv("FINPUT_DATA") or "data") .. "/finput-ja-v1.bin", "rb")
  if not file then return false end
  local header = file:read(20)
  if not header or #header ~= 20 or header:sub(1, 4) ~= "FJA1" then
    file:close()
    return false
  end
  local dim, groups, words, bytes = unpack("<I4I4I4I4", header, 5)
  local size = 20 + 2 * dim * dim + 8 * (groups + 1) + 10 * words + bytes
  if size ~= file:seek("end") then file:close(); return false end
  file:seek("set", 20)
  local data = {dim=dim, count=groups}
  data.cost = file:read(2 * dim * dim)
  data.groups = file:read(8 * (groups + 1))
  data.words = file:read(10 * words)
  data.pool = file:read(bytes)
  file:close()
  return data
end

local function pooled(m, index)
  return m.pool:sub(index, m.pool:find("\0", index, true) - 1)
end

-- Find the first reading >= prefix. A prefix miss rules out every longer span.
local function find_group(m, prefix)
  local lo, hi = 0, m.count
  while lo < hi do
    local mid = (lo + hi) // 2
    local key = pooled(m, (unpack("<I4", m.groups, mid * 8 + 1)))
    if key < prefix then lo = mid + 1 else hi = mid end
  end
  if lo == m.count then return lo end
  return lo, pooled(m, (unpack("<I4", m.groups, lo * 8 + 1)))
end

local function lookup(m, prefix)
  local lo, key = find_group(m, prefix)
  if lo == m.count then return false end
  local offset, first = unpack("<I4I4", m.groups, lo * 8 + 1)
  if key == prefix then
    return {first, (unpack("<I4", m.groups, (lo + 1) * 8 + 5))}
  end
  return key:sub(1, #prefix) == prefix
end

local path_limit, cost_window = 8, 2400
local function insert_path(paths, node)
  for i, old in ipairs(paths) do
    if old.output == node.output then
      if old.cost <= node.cost then return end
      table.remove(paths, i)
      break
    end
  end
  local at = #paths + 1
  while at > 1 and node.cost < paths[at - 1].cost do at = at - 1 end
  if at > path_limit then return end
  table.insert(paths, at, node)
  if #paths > path_limit then paths[#paths] = nil end
end

local function predecessors(m, states, left, past_clause)
  local paths = {}
  for right, nodes in pairs(states) do
    local transition = unpack("<i2", m.cost, 1 + 2 * (right * m.dim + left))
    if transition < 30000 then
      for _, node in ipairs(nodes) do
        local total = node.cost + transition
        -- In dictionary_oss/id.def 1909..1918 are adverbial nouns. At the
        -- beginning of a clause they can modify the predicate across its subject.
        if past_clause and right >= 1909 and right <= 1918 and left >= 1851 and left <= 1929 and node.prev then
          local before = node.prev.text and pooled(m, node.prev.text)
          if not before or before == "は" or before == "も" then
            local clause_start = unpack("<i2", m.cost, 1 + 2 * left)
            total = node.cost + math.min(transition, clause_start) - 1800
          end
        end
        insert_path(paths, {node=node, cost=total, output=node.output})
      end
    end
  end
  return paths
end

-- Same-POS homophones have identical matrix costs. A particle and its noun
-- can favor a verb stem across inflections (e.g. 雪が降る and 手を振った).
local verb_stems = {
  ["が"] = {["雨"]="降", ["雪"]="降", ["霜"]="降", ["雹"]="降"},
  ["を"] = {["手"]="振", ["旗"]="振", ["写真"]="撮", ["動画"]="撮"},
}
local function verb_hint(m, node)
  if not node.prev or not node.prev.text then return end
  local nouns = verb_stems[pooled(m, node.text)]
  return nouns and nouns[pooled(m, node.prev.text)]
end

-- Dependent POS IDs in dictionary_oss/id.def (29..264 auxiliary verbs,
-- 265..433 particles, 434..578 verb suffixes, 1936..2041 noun suffixes)
-- should not open a multi-token split over an independent word (e.g.
-- はいち -> は1 / は位置 or たなかです -> た中です).
local function dependent_start(left)
  return (left >= 29 and left <= 578) or (left >= 1936 and left <= 2041)
end

-- Prefix POS IDs in dictionary_oss/id.def (2596..2644, 接頭詞) modify a
-- following word and cannot terminate a multi-token split (e.g. 嘘で初 / 嘘で諸).
local function trailing_prefix(right)
  return right >= 2596 and right <= 2644
end

-- Functional dependent endings (auxiliary verbs, particles, verb suffixes).
local function functional_end(left)
  return left >= 29 and left <= 578
end

local function extend(m, states, dest, tokens, previous, past_clause, whole_word, partial_start, partial_end, start_kana, end_kana)
  for i = tokens[1], tokens[2] - 1 do
    local text, left, right, cost = unpack("<I4I2I2i2", m.words, 1 + i * 10)
    local edges = previous[left]
    if edges == nil then
      edges = predecessors(m, states, left, past_clause)
      for _, edge in ipairs(edges) do edge.hint = verb_hint(m, edge.node) end
      previous[left] = edges
    end
    local label = pooled(m, text)
    if not whole_word then label = digits.compound_piece(label) end
    local trail_pen = partial_end and trailing_prefix(right) and 4000 or 0
    for _, edge in ipairs(edges) do
      local total = edge.cost + cost + trail_pen
      if partial_start and dependent_start(left) then
        total = total + 4000
      -- A counter symbol at the beginning has no preceding quantity (e.g. "%に換算").
      elseif not edge.node.prev and left == 2011 and label:match("^%p") then
        total = total + 2400
      end
      if edge.hint and label:sub(1, 3) == edge.hint then total = total - 1000 end
      local paths = dest[right] or {}
      dest[right] = paths
      local count = (edge.node.tokens or 0) + 1
      insert_path(paths, {cost=total, prev=edge.node, text=text, label=label,
          start=start_kana, finish=end_kana, output=edge.output .. label,
          tokens=count, last_left=left})
    end
  end
end

return function(kana, env)
  -- Reuse the native broker's read-only mmap when available so finput-ja-v1.bin
  -- is not duplicated into Lua's heap; fall back to pure Lua otherwise.
  local mod = get_native()
  -- Leave dictionary candidates available during deferred startup. Check
  -- pending first so completion in between cannot trigger a full Lua copy.
  if mod and mod.lattice_pending and mod.lattice_pending() then return end
  if mod and mod.lattice_ready() then
    model, env.probes = nil, nil
    return mod.sentence(kana)
  end
  if model == nil then model = load_model() end
  if not model then return end
  -- Cache dictionary probes while the user extends a reading, bounded to that composition.
  if not env.probes or not env.reading or kana:sub(1, #env.reading) ~= env.reading then env.probes = {} end
  local probes = env.probes
  local lattice = {[1] = {[0] = {{cost=0, output="", tokens=0, last_left=0}}}}
  local past_clause = kana:sub(-3) == "た" or kana:sub(-3) == "だ"
  -- Hiragana and the prolonged sound mark are all three bytes in UTF-8.
  for start = 1, #kana, 3 do
    local states = lattice[start]
    if states then
      local previous = {}
      for finish = start + 2, #kana, 3 do
        local prefix = kana:sub(start, finish)
        local tokens = probes[prefix]
        if tokens == nil then
          tokens = lookup(model, prefix)
          probes[prefix] = tokens
        end
        if not tokens then break end
        if tokens ~= true then
          local dest = lattice[finish + 1] or {}
          lattice[finish + 1] = dest
          extend(model, states, dest, tokens, previous, past_clause,
              start == 1 and finish == #kana, start == 1 and finish < #kana,
              start > 1 and finish == #kana, (start - 1) // 3 + 1, finish // 3)
        end
      end
    end
  end
  local final = lattice[#kana + 1]
  local paths = final and predecessors(model, final, 0) or nil
  local exact_cost = paths and paths[1] and paths[1].cost or nil
  if not exact_cost then return nil, nil, nil end
  local short_reading = #kana <= 18
  local single_leader = paths[1].node.tokens == 1
  local result = {}
  for _, path in ipairs(paths) do
    -- In the dictionary weight scale this is about 5% of the best path.
    -- Discard remote segmentations, not individual words or surnames.
    if path.cost > paths[1].cost + cost_window then break end
    local multi = (path.node.tokens or 1) > 1
    local skip = false
    if short_reading and multi then
      if single_leader then
        if not functional_end(path.node.last_left or 0) or path.cost > exact_cost + 1200 then
          skip = true
        end
      elseif path.cost > exact_cost + 1200 then
        skip = true
      end
    end
    if not skip then
      result[#result + 1] = path.output
    end
  end
  -- Exact dictionary entries can remain valid even when they fall outside the
  -- sentence beam, e.g. a rare proper name selected by the user.
  local exact = {}
  local tokens = probes[kana]
  if type(tokens) == "table" then
    for i = tokens[1], tokens[2] - 1 do
      local text = unpack("<I4", model.words, 1 + i * 10)
      exact[pooled(model, text)] = true
    end
  end
  local spans, cur = {}, paths[1].node
  while cur and cur.prev do
    spans[#spans + 1] = {start = cur.start, finish = cur.finish, text = cur.label}
    cur = cur.prev
  end
  for i = 1, #spans // 2 do
    local j = #spans - i + 1
    spans[i], spans[j] = spans[j], spans[i]
  end
  return result, exact, paths[1].cost, nil, spans
end
