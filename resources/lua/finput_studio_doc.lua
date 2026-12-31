-- Clause Studio document model, unified clause state, history, caret indexing,
-- atomic splice primitives, and wire layout encoding.
local M = {}

-- Shared sentinel action codes matching native/common.hpp (StudioAction).
M.ACTION = {
  FOCUS_BASE = -1000,
  FOCUS_MIN = -1999,
  FOCUS_MAX = -1001,
  SHRINK = -2001,
  EXPAND = -2002,
  TOGGLE_LOCK = -2003,
  COMMIT_ALL = -2004,
  ACCEPT_PICK = -2005,
}

-- Unified clause selection status:
--   "auto"    : freshly decoded; may track LM/dictionary rank #1
--   "surface" : aligned from pre-Tab candidate; highlight in place without reordering LM
--   "chosen"  : explicitly selected by user (#2+ before Tab, ↑/↓, paging, or Ctrl+K)
--   "locked"  : confirmed by user (Tab/Space/digit/click)
M.STATUS = {
  AUTO = "auto",
  SURFACE = "surface",
  CHOSEN = "chosen",
  LOCKED = "locked",
}

function M.new_clause(fields)
  local cl = {
    first = fields.first,
    last = fields.last,
    text = fields.text or "",
    status = fields.status or M.STATUS.AUTO,
    uncertain = fields.uncertain == true,
    literal = fields.literal == true,
    punct = fields.punct == true,
    code = fields.code,
    fuzzy = fields.fuzzy,
    override = fields.override, -- nil or {mode = "ctrl_k"|"script", text = "...", restore = "..."}
  }
  return cl
end

function M.is_locked(cl)
  return cl ~= nil and cl.status == M.STATUS.LOCKED
end

function M.is_preserved(cl)
  return cl ~= nil and (cl.status == M.STATUS.CHOSEN or cl.status == M.STATUS.LOCKED)
end

function M.has_surface(cl)
  return cl ~= nil and cl.status ~= M.STATUS.AUTO
end

function M.is_user_modified(cl)
  return cl ~= nil and (cl.status == M.STATUS.CHOSEN or cl.status == M.STATUS.LOCKED)
end

function M.set_status(cl, status)
  cl.status = status
  if status == M.STATUS.LOCKED then
    cl.uncertain = false
  end
end

function M.reset_selection(cl)
  cl.status = M.STATUS.AUTO
  cl.uncertain = false
  cl.override = nil
  cl.code = nil
  cl.fuzzy = nil
end

function M.override_text(cl)
  return cl and cl.override and cl.override.text or ""
end

function M.raw(s, a, b)
  local parts, offset = {}, 0
  for i = 1, a - 1 do offset = offset + #s.units[i].raw end
  for i = a, b do
    local piece = s.units[i].raw
    parts[#parts + 1] = piece
    offset = offset + #piece
    if s.pending_split and offset == s.pending_split and i < b and
        (s.units[i].label == "ん" or s.units[i].label == "n") and piece == "n" and
        s.units[i + 1].raw:sub(1, 1):match("[aiueoyn]") then
      parts[#parts + 1] = "'"
    end
  end
  return table.concat(parts):gsub("^'+", ""):gsub("'+$", "")
end

-- A non-literal clause showing exactly the letters the user typed (Ctrl+K in Chinese).
function M.is_raw_letters(s, cl)
  if not cl or cl.literal or cl.punct then return false end
  local code = M.raw(s, cl.first, cl.last)
  return code ~= "" and cl.text == code and not cl.text:find("[\128-\255]")
end

function M.reading_joined(s, a, b, japanese)
  local parts = {}
  for i = a, b do
    parts[#parts + 1] = s.units[i].label
  end
  return table.concat(parts, japanese and "・" or "·")
end

function M.clone_units(unit_list)
  local copy = {}
  for i, u in ipairs(unit_list) do
    copy[i] = {raw = u.raw, label = u.label, literal = u.literal, punct = u.punct}
  end
  return copy
end

function M.clone_clauses(clauses)
  local copy = {}
  for i, c in ipairs(clauses) do
    local ov = c.override and {
      mode = c.override.mode,
      text = c.override.text,
      restore = c.override.restore,
    } or nil
    copy[i] = {
      first = c.first,
      last = c.last,
      text = c.text,
      status = c.status,
      uncertain = c.uncertain,
      literal = c.literal,
      punct = c.punct,
      code = c.code,
      fuzzy = c.fuzzy,
      override = ov,
    }
  end
  return copy
end

function M.push_history(s)
  s.history = s.history or {}
  s.history[#s.history + 1] = {
    input = s.input,
    units = M.clone_units(s.units),
    clauses = M.clone_clauses(s.clauses),
    active = s.active,
    pending_split = s.pending_split,
  }
  if #s.history > 32 then table.remove(s.history, 1) end
end

function M.pop_history(s)
  if not s or not s.history or #s.history == 0 then return nil end
  return table.remove(s.history)
end

function M.find_editable_clause(clauses, start, dir)
  local n = #clauses
  local i = start
  while i >= 1 and i <= n do
    if not clauses[i].punct then return i end
    i = i + dir
  end
  return nil
end

function M.first_editable(clauses)
  return M.find_editable_clause(clauses, 1, 1) or 1
end

function M.offsets(unit_list)
  local at = {0}
  for i, unit in ipairs(unit_list) do at[i + 1] = at[i] + #unit.raw end
  return at
end

-- Atomically replace s.units[first_u..last_u] with new_units and replace
-- s.clauses[first_c..last_c] with fresh_clauses (or shift following clauses by delta_u).
-- When last_u < first_u, new_units are inserted before first_u.
-- When last_c < first_c, fresh_clauses are inserted before first_c.
function M.splice(s, first_u, last_u, new_units, first_c, last_c, build_fresh)
  local old_u_count = math.max(0, last_u - first_u + 1)
  local rebuilt = {}
  for i = 1, first_u - 1 do rebuilt[#rebuilt + 1] = s.units[i] end
  for _, u in ipairs(new_units) do rebuilt[#rebuilt + 1] = u end
  for i = last_u + 1, #s.units do rebuilt[#rebuilt + 1] = s.units[i] end
  s.units = rebuilt

  local delta_u = #new_units - old_u_count
  local old_c_count = math.max(0, last_c - first_c + 1)
  for _ = 1, old_c_count do
    table.remove(s.clauses, first_c)
  end
  for idx = first_c, #s.clauses do
    s.clauses[idx].first = s.clauses[idx].first + delta_u
    s.clauses[idx].last = s.clauses[idx].last + delta_u
  end
  if build_fresh and #new_units > 0 then
    local fresh = build_fresh(first_u, first_u + #new_units - 1)
    for k, cl in ipairs(fresh) do
      table.insert(s.clauses, first_c + k - 1, cl)
    end
  end
  return delta_u
end

function M.index_caret(ctx, s, japanese, caret_prop)
  local stops, pos = {{raw = 0, pos = 0}}, 0
  s.at = M.offsets(s.units)
  local min_stop, max_stop = 1, 1
  for idx, cl in ipairs(s.clauses) do
    if idx == s.active then min_stop = #stops end
    if idx == s.active and cl.literal and not cl.punct and not M.is_locked(cl) then
      local lit_raw = s.input:sub(s.at[cl.first] + 1, s.at[cl.last + 1])
      local char_count = utf8.len(cl.text)
      if char_count and char_count == #lit_raw and #lit_raw > 0 then
        local j = 0
        for _, cp in utf8.codes(cl.text) do
          j = j + 1
          pos = pos + (cp > 0xffff and 2 or 1)
          stops[#stops + 1] = {raw = s.at[cl.first] + j, pos = pos, clause = idx}
        end
      else
        for _, cp in utf8.codes(cl.text) do pos = pos + (cp > 0xffff and 2 or 1) end
        stops[#stops + 1] = {raw = s.at[cl.last + 1], pos = pos, fixed = cl.first, clause = idx}
      end
    elseif M.is_locked(cl) or cl.literal or cl.punct then
      for _, cp in utf8.codes(cl.text) do pos = pos + (cp > 0xffff and 2 or 1) end
      stops[#stops + 1] = {raw = s.at[cl.last + 1], pos = pos, fixed = cl.first, clause = idx}
    else
      for i = cl.first, cl.last do
        local label = s.units[i].label
        if japanese then
          for _, cp in utf8.codes(label) do pos = pos + (cp > 0xffff and 2 or 1) end
          stops[#stops + 1] = {raw = s.at[i + 1], pos = pos, clause = idx}
        else
          for j = 1, #label do
            pos = pos + 1
            stops[#stops + 1] = {raw = s.at[i + 1] - #label + j, pos = pos, clause = idx}
          end
        end
      end
    end
    if idx == s.active then max_stop = #stops end
  end
  s.stops = stops
  s.clause_min_stop = min_stop
  s.clause_max_stop = max_stop
  if s.cursor then
    local idx = max_stop
    while idx > min_stop and stops[idx].raw > s.cursor do idx = idx - 1 end
    s.index = idx
    s.cursor = stops[idx].raw
  else
    s.index = max_stop
  end
  ctx:set_property(caret_prop, tostring(stops[s.index].pos))
end

local function sanitize_wire(text)
  return (text or ""):gsub("[\r\n\t]", " ")
end

function M.encode_layout(env, s)
  local parts = {}
  for idx, cl in ipairs(s.clauses) do
    if M.is_locked(cl) or cl.literal or cl.punct then
      parts[#parts + 1] = "=" .. cl.first .. ":" .. sanitize_wire(cl.text)
    else
      local prefix = (idx == s.active) and "*" or "-"
      for i = cl.first, cl.last do
        parts[#parts + 1] = prefix .. i .. ":" .. sanitize_wire(s.units[i].label)
      end
    end
  end
  parts[#parts + 1] = "---"
  parts[#parts + 1] = string.format("S:%d:%d:%s", s.active, s.cursor and 1 or 0, env.japanese and "ja" or "zh")
  for idx, cl in ipairs(s.clauses) do
    local flags = {}
    if idx == s.active then flags[#flags + 1] = "A" end
    if M.is_locked(cl) then flags[#flags + 1] = "L" end
    if cl.uncertain and not M.is_locked(cl) then flags[#flags + 1] = "U" end
    if cl.literal and not cl.punct then flags[#flags + 1] = "T" end
    if cl.punct then flags[#flags + 1] = "P" end
    local r = cl.punct and cl.text
        or (cl.literal and M.raw(s, cl.first, cl.last) or M.reading_joined(s, cl.first, cl.last, env.japanese))
    parts[#parts + 1] = string.format("C:%d:%d:%d:%s:%s\t%s",
      idx, cl.first, cl.last, table.concat(flags), sanitize_wire(cl.text), sanitize_wire(r))
  end
  return table.concat(parts, "\n")
end

return M
