-- Shared QWERTY physical-distance typo generator for Chinese and Japanese.
local M = {}

local keyboard_rows = {
  {keys = "qwertyuiop", offset = 0.0},
  {keys = "asdfghjkl", offset = 0.25},
  {keys = "zxcvbnm", offset = 0.75},
}

local coords, alphabet_parts = {}, {}
for row, spec in ipairs(keyboard_rows) do
  alphabet_parts[#alphabet_parts + 1] = spec.keys
  for col = 1, #spec.keys do
    local ch = spec.keys:sub(col, col)
    coords[ch] = {x = col - 1 + spec.offset, y = row - 1}
  end
end

M.alphabet = table.concat(alphabet_parts)
M.neighbors = {}
M.neighbor_keys = {}

for ch, pos in pairs(coords) do
  local list = {}
  for other, opos in pairs(coords) do
    if other ~= ch then
      local dx, dy = opos.x - pos.x, opos.y - pos.y
      local dist = math.sqrt(dx * dx + dy * dy)
      if dist <= 1.35 then
        local cost = dist <= 1.01 and 0.48 or (dist <= 1.15 and 0.52 or 0.56)
        list[#list + 1] = {key = other, dist = dist, cost = cost}
      end
    end
  end
  table.sort(list, function(a, b)
    if a.dist ~= b.dist then return a.dist < b.dist end
    return a.key < b.key
  end)
  M.neighbors[ch] = list
  local keys = {}
  for i, item in ipairs(list) do keys[i] = item.key end
  M.neighbor_keys[ch] = keys
end

-- Generate single-edit variants of a raw Latin typing string, ranked by
-- physical keyboard likelihood: key-bounce dedup, adjacent transposition,
-- single deletion, QWERTY neighbor substitution, and optional constrained
-- internal insertion (never appending at the end unless explicitly allowed).
function M.raw_variants(raw, opts)
  opts = opts or {}
  local len = #raw
  local min_len = opts.min_len or 4
  local dedup_cost = opts.dedup_cost or 0.15
  local swap_cost = opts.swap_cost or 0.20
  local delete_cost = opts.delete_cost or 0.35
  local insert_cost = opts.insert_cost or 0.58
  local insert_chars = opts.insert_chars
  local allow_tail_insert = opts.allow_tail_insert == true
  local accept = opts.accept
  local max_results = opts.max_results

  local w_start = math.max(1, opts.window_start or 1)
  local w_end = math.min(len, opts.window_end or len)
  if w_start > w_end then return {} end

  local edits, seen = {}, {[raw] = true}
  local function add(flat, cost, kind)
    if #flat < min_len or seen[flat] then return end
    seen[flat] = true
    if accept and not accept(flat) then return end
    edits[#edits + 1] = {flat = flat, cost = cost, kind = kind, order = #edits + 1}
  end

  -- 1. Key-bounce deduplication (e.g. niihao -> nihao, niihongo -> nihongo).
  for pos = math.min(w_end, len), math.max(w_start, 2), -1 do
    local ch = raw:sub(pos, pos)
    if ch == raw:sub(pos - 1, pos - 1) and ch:match("^[a-z]$") then
      add(raw:sub(1, pos - 1) .. raw:sub(pos + 1), dedup_cost, "dedup")
    end
  end

  -- 2. Adjacent transposition (e.g. wenit -> wenti, nihogno -> nihongo).
  for pos = math.min(w_end, len - 1), w_start, -1 do
    local a, b = raw:sub(pos, pos), raw:sub(pos + 1, pos + 1)
    if a ~= b and a:match("^[a-z]$") and b:match("^[a-z]$") then
      add(raw:sub(1, pos - 1) .. b .. a .. raw:sub(pos + 2), swap_cost, "swap")
    end
  end

  -- 3. Single deletion (e.g. ziranuyuyan -> ziranyuyan).
  for pos = w_end, w_start, -1 do
    local ch = raw:sub(pos, pos)
    if ch:match("^[a-z]$") then
      add(raw:sub(1, pos - 1) .. raw:sub(pos + 1), delete_cost, "delete")
    end
  end

  -- 4. QWERTY physical-neighbor substitution (e.g. nihonho -> nihongo).
  for pos = w_end, w_start, -1 do
    local ch = raw:sub(pos, pos)
    local nearby = M.neighbors[ch]
    if nearby then
      local before, after = raw:sub(1, pos - 1), raw:sub(pos + 1)
      for _, item in ipairs(nearby) do
        add(before .. item.key .. after, item.cost, "sub")
      end
    end
  end

  -- 5. Constrained missing-key insertion strictly inside the string (avoiding
  --    tail append so unfinished typing prefixes are not treated as typos).
  if insert_chars and insert_chars ~= "" then
    local ins_end = allow_tail_insert and w_end or math.min(w_end, len - 1)
    for pos = ins_end, w_start, -1 do
      local before, after = raw:sub(1, pos), raw:sub(pos + 1)
      for j = 1, #insert_chars do
        local ch = insert_chars:sub(j, j)
        add(before .. ch .. after, insert_cost, "insert")
      end
    end
  end

  table.sort(edits, function(a, b)
    if a.cost ~= b.cost then return a.cost < b.cost end
    return a.order < b.order
  end)

  if max_results and #edits > max_results then
    for i = #edits, max_results + 1, -1 do edits[i] = nil end
  end
  return edits
end

return M
