-- Long-Sentence Clause Studio controller, Rime translator, and exact filter.
-- Document state & splice invariants live in finput_studio_doc.lua;
-- input parsing, decoding, and surface alignment live in finput_studio_decode.lua.
local context = require("finput_context")
local digits = require("finput_digits")
local lexicon = require("finput_en_lexicon")
local ja = require("finput_japanese")
local words = require("finput_words")
local zh_mixed = require("finput_zh_mixed")
local doc = require("finput_studio_doc")
local decode = require("finput_studio_decode")
local raw = require("finput_raw")

local layout_prop = "finput_segment_layout"
local query_prop = "finput_segment_code"
local preferred_prop = "finput_segment_preferred"
local single_unit_prop = "finput_segment_single_unit"
local caret_prop = "finput_segment_caret"
local left_prop = "finput_segment_left"
local right_prop = "finput_segment_right"
local override_prop = "finput_segment_override"

local processor, translator = {}, {}

local function update_layout_only(env)
  local ctx, s = env.engine.context, env.state
  if not s then return end
  ctx:set_property(layout_prop, doc.encode_layout(env, s))
end

local function sync_active_preview(env)
  local ctx, s = env.engine.context, env.state
  if not s then return end
  local cl = s.clauses[s.active]
  if not cl or cl.punct then return end
  local c = ctx:get_selected_candidate()
  if c and c:get_genuine().type == "finput_piece" and c.text ~= "" then
    if cl.text ~= c.text then
      cl.text = c.text
      if doc.is_locked(cl) or cl.literal then doc.index_caret(ctx, s, env.japanese, caret_prop) end
      update_layout_only(env)
    end
  end
end

local function render(env)
  local ctx, s = env.engine.context, env.state
  local active = s.clauses[s.active]
  local aligned = s.prefer
  if aligned then
    for idx = 1, s.active - 1 do
      local cl = s.clauses[idx]
      local planned = s.plan and s.plan[cl.first]
      if not planned or planned.last ~= cl.last or planned.text ~= cl.text then
        aligned = false
        break
      end
    end
  end
  local left_parts, right_parts = {}, {}
  for idx = 1, s.active - 1 do left_parts[#left_parts + 1] = s.clauses[idx].text end
  for idx = s.active + 1, #s.clauses do right_parts[#right_parts + 1] = s.clauses[idx].text end
  local labels = {}
  for j = active.first, math.min(active.last, #s.units) do labels[#labels + 1] = s.units[j].label end
  ctx:set_property("finput_segment_reading", table.concat(labels))
  ctx:set_property(left_prop, table.concat(left_parts))
  ctx:set_property(right_prop, table.concat(right_parts))
  ctx:set_property(override_prop, doc.override_text(active))
  ctx:set_property(layout_prop, doc.encode_layout(env, s))
  doc.index_caret(ctx, s, env.japanese, caret_prop)
  local part = s.plan and s.plan[active.first]
  local pref = (aligned and part and part.last == active.last and part.text)
      or (doc.is_preserved(active) and not active.punct and active.text)
      or (active.literal and doc.has_surface(active) and active.text) or ""
  ctx:set_property(preferred_prop, pref)
  ctx:set_property(single_unit_prop,
    (not env.japanese and not active.literal and not active.punct and active.first == active.last) and "1" or "")
  ctx:set_property(query_prop,
    active.punct and ("=" .. active.text)
    or active.literal and ("=" .. doc.raw(s, active.first, active.last))
    or doc.raw(s, active.first, active.last))
  ctx:refresh_non_confirmed_composition()
  if doc.has_surface(active) and active.text ~= "" and not active.punct then
    local page_size = env.engine.schema.page_size or 5
    local seg = ctx.composition:back()
    local matched = false
    if seg then
      for i = 0, page_size - 1 do
        local c = seg:get_candidate_at(i)
        if not c then break end
        if c.text == active.text then
          seg.selected_index = i
          matched = true
          break
        end
      end
    end
    if matched then
      update_layout_only(env)
      return
    elseif active.status == doc.STATUS.SURFACE and not active.literal and pref == "" then
      ctx:set_property(preferred_prop, active.text)
      ctx:refresh_non_confirmed_composition()
      local seg2 = ctx.composition:back()
      if seg2 then
        for i = 0, 59 do
          local c = seg2:get_candidate_at(i)
          if not c then break end
          if c.text == active.text then
            seg2.selected_index = i
            update_layout_only(env)
            return
          end
        end
      end
    elseif seg then
      for i = page_size, 59 do
        local c = seg:get_candidate_at(i)
        if not c then break end
        if c.text == active.text then
          seg.selected_index = i
          update_layout_only(env)
          return
        end
      end
    end
  end
  sync_active_preview(env)
end

local function clear(env)
  env.state = nil
  local ctx = env.engine.context
  ctx:set_property("finput_segment_reading", "")
  ctx:set_property(preferred_prop, "")
  ctx:set_property(single_unit_prop, "")
  ctx:set_property(caret_prop, "")
  ctx:set_property(query_prop, "")
  ctx:set_property(left_prop, "")
  ctx:set_property(right_prop, "")
  ctx:set_property(override_prop, "")
  zh_mixed.clear_alphabet(ctx)
  ctx:set_property(layout_prop, "")
end

-- Cascade re-decode unlocked non-literal clauses immediately after s.active
-- starting from unit from_unit up to the next locked/literal/punct clause.
local function cascade_redecode_after(env, s, from_unit)
  local idx = s.active + 1
  local stop_clause = idx
  while stop_clause <= #s.clauses do
    local cl = s.clauses[stop_clause]
    if doc.is_locked(cl) or cl.literal or cl.punct then break end
    stop_clause = stop_clause + 1
  end
  local stop_unit = (stop_clause <= #s.clauses) and (s.clauses[stop_clause].first - 1) or #s.units
  for _ = idx, stop_clause - 1 do
    table.remove(s.clauses, idx)
  end
  if from_unit <= stop_unit then
    local fresh = decode.build_range_clauses(env, s, from_unit, stop_unit, false)
    for k, cl in ipairs(fresh) do
      table.insert(s.clauses, idx + k - 1, cl)
    end
  end
end

-- A dictionary hit can disappear after user-word and script filters.
-- Check the actual menu, including on a manual resize or reopened piece.
local function refresh(env)
  local ctx, s = env.engine.context, env.state
  local cl = s.clauses[s.active]
  if not cl then clear(env); return end
  repeat
    render(env)
    if env.japanese or cl.literal or cl.punct then return end
    local c = ctx:get_selected_candidate()
    if c and c:get_genuine().type == "finput_piece" then return end
    if s.cursor then return end
    if cl.last <= cl.first then break end
    cl.last = cl.last - 1
    cascade_redecode_after(env, s, cl.last + 1)
  until false
  clear(env)
  ctx:refresh_non_confirmed_composition()
end

function processor.init(env)
  env.japanese = env.engine.schema.schema_id == "finput_ja"
  words.paging.init(env)
  local bindings = env.engine.schema.config:get_list("key_binder/bindings")
  if bindings then
    for i = 0, bindings.size - 1 do
      local path = "key_binder/bindings/@" .. i
      if env.engine.schema.config:get_string(path .. "/select") then
        env.switch = env.engine.schema.config:get_string(path .. "/accept")
      end
    end
  end
  local ctx = env.engine.context
  env.update = ctx.update_notifier:connect(function(c)
    if env.state and (env.state.input ~= c.input or c:get_option("ascii_mode")) then clear(env) end
    zh_mixed.sync_alphabet_on_update(c)
  end)
end

function processor.fini(env)
  env.update:disconnect()
  if env.reader then env.reader:disconnect() end
end

local function learn_and_commit(env, up_to_clause)
  local ctx, s = env.engine.context, env.state
  if not s then return end
  local limit = up_to_clause or #s.clauses
  local parts, fuzzy, repaired, has_literal, has_punct, has_number, has_raw = {}, false, false, false, false, false, false
  for i = 1, limit do
    local cl = s.clauses[i]
    parts[#parts + 1] = cl.text
    fuzzy = fuzzy or cl.fuzzy
    repaired = repaired or cl.code
    if cl.punct then
      has_punct = true
    elseif cl.literal then
      has_literal = true
      if doc.raw(s, cl.first, cl.last):match("^[0-9.]+$") then has_number = true end
    elseif not env.japanese and doc.is_raw_letters(s, cl) then
      has_raw = true
    end
  end
  local text = table.concat(parts)
  local schema = env.engine.schema.schema_id
  local total_units = s.clauses[limit].last
  local is_whole = (limit == #s.clauses)
  local max_whole_units = env.japanese and 16 or 12
  local allow_whole = is_whole and not has_punct and not has_number and total_units <= max_whole_units

  if allow_whole then
    local input = (env.japanese and not has_literal) and s.input:lower() or s.input
    if env.japanese and s.pending_split then
      local a, b, insert = ja.finalize_pending_edit(input, s.pending_split)
      if a then input = input:sub(1, a) .. insert .. input:sub(b + 1) end
    end
    if repaired then
      local codes = {}
      for _, cl in ipairs(s.clauses) do
        local code = cl.code or doc.raw(s, cl.first, cl.last)
        if cl.first > 1 and s.units[cl.first].raw:sub(1, 1) == "'" then code = "'" .. code end
        codes[#codes + 1] = code
      end
      input = table.concat(codes)
    elseif fuzzy then
      local pieces = {}
      for _, cl in ipairs(s.clauses) do
        if cl.literal then
          pieces[#pieces + 1] = doc.raw(s, cl.first, cl.last)
        else
          local kana_code = ja.kana_code(ja.reading(cl.fuzzy or doc.raw(s, cl.first, cl.last)))
          if not kana_code then pieces = nil; break end
          pieces[#pieces + 1] = kana_code
        end
      end
      input = pieces and table.concat(pieces) or nil
    end
    if input and not has_raw then
      words.learn(schema, input, text, ctx, #parts > 1)
    else
      words.interrupt(ctx)
    end
  else
    -- Long sentence or punctuated content: selectively learn user-modified/locked clauses
    -- without polluting the dictionary with giant one-off sentences.
    for i = 1, limit do
      local cl = s.clauses[i]
      if doc.is_user_modified(cl) and not cl.literal and not cl.punct and (cl.last - cl.first + 1) <= 6 and
          not (not env.japanese and doc.is_raw_letters(s, cl)) then
        local code = cl.code or doc.raw(s, cl.first, cl.last)
        if env.japanese and cl.fuzzy then code = ja.kana_code(ja.reading(cl.fuzzy)) end
        if code and code ~= "" and cl.text ~= "" then
          words.learn(schema, env.japanese and code:lower() or code, cl.text, ctx, false)
        end
      end
    end
    words.interrupt(ctx)
  end

  if env.japanese and ctx:get_option("finput_learning") then
    for i = 1, limit do
      local cl = s.clauses[i]
      if cl.literal and not cl.punct and doc.is_user_modified(cl) then
        words.record_digit_width(env, doc.raw(s, cl.first, cl.last), cl.text)
      end
    end
  end

  if is_whole then
    clear(env)
    ctx:clear()
    env.engine:commit_text(text)
    context.note_commit(ctx, text)
    return
  end

  -- Half-sentence commit (Ctrl+Enter): commit 1..limit, keep remaining input in Clause Studio.
  local next_first = s.clauses[limit].last + 1
  local rest_raw = {}
  for u = next_first, #s.units do rest_raw[#rest_raw + 1] = s.units[u].raw end
  local remainder = table.concat(rest_raw):gsub("^'+", "")
  clear(env)
  ctx:clear()
  env.engine:commit_text(text)
  context.note_commit(ctx, text)
  if remainder ~= "" then
    ctx.input = remainder
    local u, stock = decode.units(ctx, env)
    if u and ctx:has_menu() then
      local ns = {input = remainder, units = u, clauses = {}, active = 1}
      if not env.japanese then ns.plan, ns.prefer = decode.sentence_plan(env, ns, stock) end
      ns.clauses = decode.build_range_clauses(env, ns, 1, #u, true)
      ns.active = doc.first_editable(ns.clauses)
      decode.mark_uncertain(env, ns)
      env.state = ns
      refresh(env)
    end
  end
end

local function accept_current_and_advance(env, commit_if_all_locked)
  local ctx, s = env.engine.context, env.state
  local cl = s.clauses[s.active]
  if not cl then return end
  if not cl.punct then
    local c = ctx:get_selected_candidate()
    if not c or c:get_genuine().type ~= "finput_piece" then return end
    doc.push_history(s)
    cl.text = c.text
    if not cl.literal then
      cl.fuzzy = env.japanese and words.japanese_fuzzy_code(c) or nil
      local part = s.plan and s.plan[cl.first]
      if part and part.last == cl.last and part.text == c.text then
        cl.code = part.code
      else
        cl.code = nil
      end
    end
    cl.override = nil
    doc.set_status(cl, doc.STATUS.LOCKED)
  else
    doc.push_history(s)
    doc.set_status(cl, doc.STATUS.LOCKED)
  end

  local next_after = doc.find_editable_clause(s.clauses, s.active + 1, 1)
  local any_unlocked = false
  for _, item in ipairs(s.clauses) do
    if not item.punct and not item.literal and not doc.is_locked(item) then
      any_unlocked = true
      break
    end
  end

  if (not next_after and not any_unlocked) or (commit_if_all_locked and not any_unlocked) then
    learn_and_commit(env)
    return
  end
  if not next_after then
    if not commit_if_all_locked then
      learn_and_commit(env)
      return
    end
    for idx, item in ipairs(s.clauses) do
      if not item.punct and not item.literal and not doc.is_locked(item) then
        s.active = idx
        s.cursor = nil
        refresh(env)
        return
      end
    end
    learn_and_commit(env)
    return
  end
  s.active = next_after
  s.cursor = nil
  refresh(env)
end

local function resize_literal_active(env, delta)
  local s = env.state
  if not s then return end
  local cl = s.clauses[s.active]
  if not cl or not cl.literal or cl.punct or cl.first ~= cl.last then return end
  local lit_raw = doc.raw(s, cl.first, cl.last)
  if lit_raw == "" then return end

  local nxt = s.clauses[s.active + 1]
  if delta > 0 then
    if not nxt or doc.is_locked(nxt) or nxt.punct then return end
    if nxt.literal then
      if nxt.first ~= nxt.last then return end
      local nxt_raw = doc.raw(s, nxt.first, nxt.last)
      local ch = nxt_raw:sub(1, 1)
      if ch == "" or not ch:match("[A-Za-z0-9'_%-]") then return end
      doc.push_history(s)
      local new_lit_raw = lit_raw .. ch
      local new_lbl = decode.literal_label(new_lit_raw, env.japanese, nil, env)
      local rest_raw = nxt_raw:sub(2)
      local new_units = {{raw = new_lit_raw, label = new_lbl, literal = true, punct = false}}
      if rest_raw ~= "" then
        local rest_lbl = decode.literal_label(rest_raw, env.japanese, nil, env)
        new_units[2] = {raw = rest_raw, label = rest_lbl, literal = true, punct = false}
      end
      doc.splice(s, cl.first, nxt.last, new_units, s.active, s.active + 1, function(a, b)
        local out = {doc.new_clause({first = a, last = a, text = new_lbl, literal = true})}
        if b > a then
          out[2] = doc.new_clause({first = b, last = b, text = new_units[2].label, literal = true})
        end
        return out
      end)
      s.cursor = nil
      s.plan = nil
      s.prefer = nil
      refresh(env)
      return
    end
  else
    if #lit_raw < 2 or not lit_raw:sub(-1):match("[A-Za-z0-9'_%-]") then return end
  end

  local tail_start_c = s.active + 1
  local tail_end_c = tail_start_c
  while tail_end_c <= #s.clauses do
    local item = s.clauses[tail_end_c]
    if doc.is_locked(item) or item.literal or item.punct then break end
    tail_end_c = tail_end_c + 1
  end
  local last_tail_c = tail_end_c - 1
  local u_start = cl.last + 1
  local u_end = (last_tail_c >= tail_start_c) and s.clauses[last_tail_c].last or cl.last
  local tail_parts = {}
  for i = u_start, u_end do tail_parts[#tail_parts + 1] = s.units[i].raw end
  local old_tail_raw = table.concat(tail_parts)

  local new_lit_raw, new_tail_raw
  if delta > 0 then
    local ch = old_tail_raw:sub(1, 1)
    if ch == "" or not ch:match("[A-Za-z0-9'_%-]") then return end
    new_lit_raw = lit_raw .. ch
    new_tail_raw = old_tail_raw:sub(2)
  else
    new_lit_raw = lit_raw:sub(1, -2)
    new_tail_raw = lit_raw:sub(-1) .. old_tail_raw
  end

  doc.push_history(s)
  local new_lbl = decode.literal_label(new_lit_raw, env.japanese, nil, env)
  local new_tail_units = decode.parse_native_tail_units(env, new_tail_raw)
  local combined_units = {{raw = new_lit_raw, label = new_lbl, literal = true, punct = false}}
  for _, u in ipairs(new_tail_units) do combined_units[#combined_units + 1] = u end

  doc.splice(s, cl.first, math.max(cl.last, u_end), combined_units, s.active, math.max(s.active, last_tail_c), function(a, b)
    local out = {doc.new_clause({first = a, last = a, text = new_lbl, literal = true})}
    if b > a then
      local tail_clauses = decode.build_range_clauses(env, s, a + 1, b, false)
      for _, item in ipairs(tail_clauses) do out[#out + 1] = item end
    end
    return out
  end)

  s.cursor = nil
  s.plan = nil
  s.prefer = nil
  refresh(env)
end

local function resize_active(env, delta)
  local s = env.state
  if not s then return end
  local cl = s.clauses[s.active]
  if not cl or cl.punct then return end
  if cl.literal then
    resize_literal_active(env, delta)
    return
  end
  local target = cl.last + delta
  if target < cl.first or target > #s.units then return end
  if delta > 0 then
    local nxt = s.clauses[s.active + 1]
    if not nxt or doc.is_locked(nxt) or nxt.literal or nxt.punct then return end
  end
  local snapshot = doc.clone_clauses(s.clauses)
  local old_active = s.active
  doc.push_history(s)
  doc.reset_selection(cl)
  cl.last = target
  if delta > 0 then
    while s.clauses[s.active + 1] and s.clauses[s.active + 1].last <= target do
      table.remove(s.clauses, s.active + 1)
    end
    if s.clauses[s.active + 1] and s.clauses[s.active + 1].first <= target then
      s.clauses[s.active + 1].first = target + 1
    end
  end
  cascade_redecode_after(env, s, target + 1)
  s.cursor = nil
  render(env)
  if not env.japanese then
    local c = env.engine.context:get_selected_candidate()
    if not c or c:get_genuine().type ~= "finput_piece" then
      s.clauses = snapshot
      s.active = old_active
      doc.pop_history(s)
      render(env)
    end
  end
end

local function focus_clause(env, idx)
  local s = env.state
  if not s or idx < 1 or idx > #s.clauses then return end
  if s.clauses[idx].punct then return end
  s.active = idx
  s.cursor = nil
  refresh(env)
end

-- Edit the raw reading strictly inside the active clause [la..lb] (0-based
-- byte offsets relative to the active clause), preserving every other clause
-- untouched and keeping focus on this clause.
local function replace_in_active_clause(env, la, lb, insert, local_pending_split)
  local ctx, s = env.engine.context, env.state
  if not s then return 1 end
  local cl = s.clauses[s.active]
  if not cl or cl.punct then return 1 end
  local base = s.input
  local c_start = s.at[cl.first]
  local c_end = s.at[cl.last + 1]
  local local_raw = base:sub(c_start + 1, c_end)
  if env.japanese and not cl.literal then local_raw = local_raw:lower() end
  local new_local = local_raw:sub(1, la) .. insert .. local_raw:sub(lb + 1)
  local new_input = base:sub(1, c_start) .. new_local .. base:sub(c_end + 1)
  if #new_input > decode.MAX_INPUT_BYTES then return 1 end
  doc.push_history(s)
  if new_input == "" then
    clear(env)
    ctx.input = ""
    return 1
  end

  if new_local == "" then
    doc.splice(s, cl.first, cl.last, {}, s.active, s.active, nil)
    s.input = new_input
    s.pending_split = nil
    s.cursor = nil
    s.plan = nil
    s.prefer = nil
    ctx.input = new_input
    local target = doc.find_editable_clause(s.clauses, math.min(s.active, #s.clauses), -1)
        or doc.find_editable_clause(s.clauses, 1, 1)
    if not target then
      clear(env)
      ctx:refresh_non_confirmed_composition()
      return 1
    end
    local all_locked = true
    for _, item in ipairs(s.clauses) do
      if not item.punct and not item.literal and not doc.is_locked(item) then all_locked = false; break end
    end
    if all_locked and doc.is_locked(s.clauses[target]) then
      doc.set_status(s.clauses[target], doc.STATUS.AUTO)
    end
    s.active = target
    refresh(env)
    return 1
  end

  local new_u
  if cl.literal then
    local lbl = decode.literal_label(new_local, env.japanese, nil, env)
    new_u = {{raw = new_local, label = lbl, literal = true, punct = false}}
  elseif env.japanese then
    new_u = ja.reading_units(new_local:lower(), local_pending_split, false, false)
    if not new_u or #new_u == 0 then
      new_u = {{raw = new_local, label = new_local}}
    end
  else
    new_u = decode.pinyin_units(env, new_local, nil)
    if not new_u or #new_u == 0 then
      new_u = {{raw = new_local, label = new_local}}
    end
  end

  local was_literal = cl.literal
  doc.splice(s, cl.first, cl.last, new_u, s.active, s.active, function(a, b)
    return {doc.new_clause({
      first = a, last = b,
      text = was_literal and new_u[1].label or "",
      literal = was_literal,
    })}
  end)

  s.input = new_input
  s.pending_split = (not was_literal and local_pending_split) and (c_start + local_pending_split) or nil
  s.cursor = c_start + la + #insert
  s.plan = nil
  s.prefer = nil
  ctx:set_property(query_prop, "")
  ctx.input = new_input
  refresh(env)
  return 1
end

local function finalize_segment_pending(env)
  local s = env.state
  if not (env.japanese and s and s.pending_split) then return false end
  local cl = s.clauses[s.active]
  if not cl then return false end
  local c_start = s.at[cl.first]
  local c_end = s.at[cl.last + 1]
  local local_split = s.pending_split - c_start
  local local_raw = s.input:lower():sub(c_start + 1, c_end)
  if local_split > 0 and local_split <= #local_raw then
    local a, b, insert = ja.finalize_pending_edit(local_raw, local_split)
    if a then
      replace_in_active_clause(env, a, b, insert, nil)
    else
      replace_in_active_clause(env, local_split, local_split, "", nil)
    end
  else
    s.pending_split = nil
  end
  return true
end

local function accept_preserving_choice(env, chosen_text, commit_if_all_locked)
  if finalize_segment_pending(env) and chosen_text and env.state then
    local seg = env.engine.context.composition:back()
    if seg then
      for i = 0, 19 do
        local c = seg:get_candidate_at(i)
        if not c then break end
        if c.text == chosen_text then
          seg.selected_index = i
          break
        end
      end
    end
  end
  if env.state then accept_current_and_advance(env, commit_if_all_locked) end
end

local function edit_unit_hit(env, target)
  local s = env.state
  if not s then return end
  s.cursor = nil
  local A = doc.ACTION
  if target <= A.FOCUS_MAX and target >= A.FOCUS_MIN then
    focus_clause(env, -(target - A.FOCUS_BASE))
    return
  elseif target == A.SHRINK then
    resize_active(env, -1)
    return
  elseif target == A.EXPAND then
    resize_active(env, 1)
    return
  elseif target == A.TOGGLE_LOCK then
    local cl = s.clauses[s.active]
    if cl and not cl.literal and not cl.punct then
      doc.push_history(s)
      doc.set_status(cl, doc.is_locked(cl) and doc.STATUS.CHOSEN or doc.STATUS.LOCKED)
      refresh(env)
    end
    return
  elseif target == A.COMMIT_ALL then
    learn_and_commit(env)
    return
  elseif target == A.ACCEPT_PICK then
    local chosen = env.engine.context:get_selected_candidate()
    accept_preserving_choice(env, chosen and chosen.text, true)
    return
  end

  -- Classic unit-level click (positive unit index >= 1):
  for idx, cl in ipairs(s.clauses) do
    if (doc.is_locked(cl) or cl.literal) and not cl.punct and target >= cl.first and target <= cl.last then
      if doc.is_locked(cl) then
        doc.push_history(s)
        doc.set_status(cl, doc.STATUS.CHOSEN)
        cl.override = nil
      end
      s.active = idx
      refresh(env)
      return
    end
  end
  local active = s.clauses[s.active]
  if active and not active.literal and not active.punct and target >= active.first and target <= #s.units then
    for idx = s.active + 1, #s.clauses do
      local cl = s.clauses[idx]
      if cl.first > target then break end
      if doc.is_locked(cl) or cl.literal or cl.punct then return end
    end
    local delta = target - active.last
    if delta ~= 0 then
      resize_active(env, delta)
    else
      refresh(env)
    end
  end
end

local function move_cursor(env, direction, click)
  finalize_segment_pending(env)
  local s = env.state
  if not s then return 1 end
  local stops = s.stops
  local min_stop = s.clause_min_stop or 1
  local max_stop = s.clause_max_stop or #stops
  local index = math.max(min_stop, math.min(max_stop, s.index + direction))
  if click then
    if click < 0 or click > stops[#stops].pos then return 2 end
    index = 1
    while stops[index].pos < click do index = index + 1 end
    if stops[index].fixed and click < stops[index].pos then
      edit_unit_hit(env, stops[index].fixed)
      return 1
    end
    if env.japanese and index > 1 and not stops[index].fixed and
        (stops[index].pos - click) > (click - stops[index - 1].pos) then
      index = index - 1
    end
    local target_clause = stops[index].clause
    if target_clause and target_clause ~= s.active and s.clauses[target_clause] and
        not s.clauses[target_clause].punct then
      local target_raw = stops[index].raw
      s.active = target_clause
      s.cursor = target_raw
      refresh(env)
      return 1
    end
  end
  s.index, s.cursor = index, stops[index].raw
  env.engine.context:set_property(caret_prop, tostring(stops[index].pos))
  update_layout_only(env)
  return 1
end

local function edit_spelling(key, k, env, s)
  if k == "Control+Left" or k == "Control+Right" then
    return move_cursor(env, k == "Control+Left" and -1 or 1)
  end
  if k == "F23" then
    local click = tonumber(env.engine.context:get_property("finput_segment_click"))
    if click then return move_cursor(env, 0, click) end
  end
  local cl = s.clauses[s.active]
  if not cl or cl.punct then return end
  if doc.is_locked(cl) and k == "BackSpace" then return nil end
  local c_start = s.at[cl.first]
  local c_end = s.at[cl.last + 1]
  local pos = s.cursor or c_end
  local local_pos = math.max(0, math.min(c_end - c_start, pos - c_start))
  local local_raw = (env.japanese and not cl.literal and s.input:lower() or s.input):sub(c_start + 1, c_end)

  if cl.literal then
    if k == "BackSpace" then
      if local_pos == 0 then return 1 end
      return replace_in_active_clause(env, local_pos - 1, local_pos, "")
    elseif k == "Delete" then
      if local_pos >= #local_raw then return 1 end
      return replace_in_active_clause(env, local_pos, local_pos + 1, "")
    elseif not key:ctrl() and not key:alt() and not key:super() and
        key.keycode >= 0x21 and key.keycode <= 0x7e then
      local ch = string.char(key.keycode)
      -- Keep bare digit keys as candidate slot selectors unless inline cursor is active.
      if ch:match("[A-Za-z'_%-]") or (s.cursor and ch:match("[0-9%.]")) then
        return replace_in_active_clause(env, local_pos, local_pos, ch)
      end
    end
    return
  end

  local local_pending = env.japanese and s.pending_split ~= nil
  if env.japanese then
    if k:match("^[a-z]$") or k == "apostrophe" or k == "minus" or k == "underscore" then
      local a, b, insert, pending = ja.edit_insert(local_raw, local_pos, local_pending, string.char(key.keycode))
      return replace_in_active_clause(env, a, b, insert, pending and (a + #insert) or nil)
    elseif k == "BackSpace" then
      if local_pos == 0 then return 1 end
      local a, b, insert, pending = ja.edit_backspace(local_raw, local_pos, local_pending)
      if not a then return 1 end
      return replace_in_active_clause(env, a, b, insert, pending and (a + #insert) or nil)
    elseif k == "Delete" then
      if local_pos >= #local_raw then return 1 end
      local a, b, insert, pending = ja.edit_delete(local_raw, local_pos, local_pending)
      if not a then return 1 end
      return replace_in_active_clause(env, a, b, insert, pending and (a + #insert) or nil)
    end
    return
  end
  if k:match("^[a-z]$") or k == "apostrophe" then
    return replace_in_active_clause(env, local_pos, local_pos, string.char(key.keycode))
  elseif k == "BackSpace" or (k == "Control+BackSpace" and s.cursor) then
    if local_pos == 0 then return 1 end
    local start = local_pos - 1
    if k == "Control+BackSpace" then
      start = 0
      for u = cl.first, cl.last do
        local uoff = s.at[u] - c_start
        if uoff >= local_pos then break end
        start = uoff
      end
    end
    return replace_in_active_clause(env, start, local_pos, "")
  elseif k == "Delete" then
    if local_pos >= #local_raw then return 1 end
    return replace_in_active_clause(env, local_pos, local_pos + 1, "")
  end
end

local function apply_japanese_ctrl_k(env)
  local s = env.state
  if not (env.japanese and s) then return false end
  local cl = s.clauses[s.active]
  if not cl or cl.literal or cl.punct then return false end
  local code = doc.raw(s, cl.first, cl.last)
  local labels = {}
  for i = cl.first, cl.last do labels[#labels + 1] = s.units[i].label end
  local hira = decode.to_hiragana(table.concat(labels))
  local kata = ja.katakana(hira)
  local target
  if cl.text == kata then
    target = code
  elseif cl.text == code then
    target = hira
  else
    target = (kata ~= hira) and kata or code
  end
  if not target or target == "" then return false end
  doc.push_history(s)
  cl.override = {mode = "script", text = target}
  cl.text = target
  cl.uncertain = false
  s.cursor = nil
  refresh(env)
  return true
end

local function apply_chinese_ctrl_k(env)
  local s = env.state
  if not s or env.japanese then return false end
  local cl = s.clauses[s.active]
  if not cl or cl.literal or cl.punct then return false end
  local code = doc.raw(s, cl.first, cl.last)
  if code == "" then return false end
  doc.push_history(s)
  if cl.override and cl.override.mode == "ctrl_k" then
    local restored = cl.override.restore or ""
    cl.override = nil
    cl.text = restored
  else
    cl.override = {mode = "ctrl_k", text = code, restore = cl.text}
    cl.text = code
  end
  doc.set_status(cl, doc.STATUS.CHOSEN)
  cl.uncertain = false
  s.cursor = nil
  refresh(env)
  return true
end

local function step_candidate(env, delta)
  local ctx = env.engine.context
  if not ctx:has_menu() then return end
  local seg = ctx.composition:back()
  if not seg then return end
  local target = seg.selected_index + delta
  if target >= 0 and seg:get_candidate_at(target) then
    seg.selected_index = target
  elseif delta > 0 then
    seg.selected_index = 0
  end
  if env.state and env.state.clauses[env.state.active] then
    local cl = env.state.clauses[env.state.active]
    if not doc.is_locked(cl) then doc.set_status(cl, doc.STATUS.CHOSEN) end
  end
  sync_active_preview(env)
end

function processor.func(key, env)
  local ctx, s = env.engine.context, env.state
  -- ascii_composer commits the input code when an empty segment has no
  -- candidate. Cancel the empty span before it handles a Shift tap.
  if not s and ctx.input == raw.open and key:release() and
      (key.keycode == 0xffe1 or key.keycode == 0xffe2) and not key:ctrl() then
    ctx:clear()
  end
  if (s or ctx.input:match("^[A-Za-z'_-]+$") or
      (env.japanese and ctx.input:match("^[A-Za-z0-9'_-]+$") and ctx.input:match("[A-Za-z]"))) and
      (key.keycode == 0xffe1 or key.keycode == 0xffe2) then
    if key:ctrl() or key:alt() or key:super() then
      env.shift_alone = false
      return 2
    elseif not key:release() then
      env.shift_alone = true
    elseif env.shift_alone then
      local input = s and s.input or ctx.input
      if s then clear(env) end
      ctx:clear()
      env.engine:commit_text(raw.plain(input))
      ctx:set_option("ascii_mode", true)
    end
    return 1
  end
  if key:release() or ctx:get_option("ascii_mode") then return 2 end
  env.shift_alone = false
  local k = key:repr()
  if k == "Control+k" and not env.japanese and k ~= env.prev and k ~= env.next then
    if s then
      apply_chinese_ctrl_k(env)
      return 1
    end
    if zh_mixed.toggle_alphabet(env) then return 1 end
    return 2
  end
  if s then
    local result = edit_spelling(key, k, env, s)
    if result then return result end
  end
  if k == "Control+BackSpace" and not env.japanese then
    local inline = not s and raw.has_raw(ctx.input)
    local caret = inline and raw.cursor(ctx) or ctx.caret_pos
    if inline and raw.is_active(ctx.input:sub(1, caret)) then return 2 end
    local head = ctx.input:sub(1, caret):match("[a-z']+$")
    if not head then return 2 end
    local code = head:gsub("'+$", "")
    local u
    if s and code == s.input then
      u = s.units
    elseif code ~= "" then
      u = decode.pinyin_units(env, code, code == ctx.input and ctx:get_preedit().text or nil)
    end
    local count = u and (#u[#u].raw + #head - #code) or 1
    if inline and caret < #ctx.input then
      raw.erase_before(ctx, caret, count)
      return 1
    end
    if s then clear(env) end
    return ctx:pop_input(count) and 1 or 2
  end
  if words.delete_selected(k, env) then
    if s and not env.japanese and not ctx:get_selected_candidate() then refresh(env) end
    return 1
  end
  local slot = s and (words.candidate_slot(k) or (env.japanese and words.candidate_slot(k, true)))
  if not s then
    if k ~= "Tab" or not ctx:has_menu() or not decode.is_segmentable(ctx, env) then return 2 end
    local pre_seg = ctx.composition:back()
    local pre_selected = ctx:get_selected_candidate()
    local pre_genuine = pre_selected and (pre_selected:get_genuine() or pre_selected)
    local pre_full = pre_selected and pre_selected.start == 0 and pre_selected._end == #ctx.input
    local pre_zh_alphabet = not env.japanese and zh_mixed.is_alphabet_active(ctx)
    local pre_text = (pre_full and not pre_zh_alphabet and
        (not pre_genuine or pre_genuine.type ~= "finput_completion")) and pre_selected.text or nil
    local pre_explicit = pre_seg and pre_seg.selected_index > 0 or false
    local u, stock = decode.units(ctx, env)
    if not u then return 2 end
    if ctx.composition:back().start ~= 0 then
      local input = ctx.input
      ctx:clear()
      ctx.input = input
    end
    s = {input = ctx.input, units = u, clauses = {}, active = 1}
    zh_mixed.clear_alphabet(ctx)
    if not env.japanese then s.plan, s.prefer = decode.sentence_plan(env, s, stock) end
    s.clauses = decode.build_range_clauses(env, s, 1, #u, true)
    if pre_text then
      decode.apply_selected_surface(env, s, pre_text, pre_explicit)
    end
    s.active = doc.first_editable(s.clauses)
    decode.mark_uncertain(env, s)
    env.state = s
    refresh(env)
    return 1
  elseif k == "Escape" then
    clear(env)
    ctx:refresh_non_confirmed_composition()
    return 1
  elseif k == "Control+z" then
    local prev = doc.pop_history(s)
    if prev then
      s.clauses = prev.clauses
      s.active = math.max(1, math.min(#s.clauses, prev.active))
      s.pending_split = prev.pending_split
      if prev.units then s.units = prev.units end
      if prev.input and prev.input ~= s.input then
        s.input = prev.input
        ctx:set_property(query_prop, "")
        ctx.input = prev.input
      end
      s.cursor = nil
      refresh(env)
    end
    return 1
  elseif k == "Control+Return" or k == "Control+KP_Enter" then
    finalize_segment_pending(env)
    if env.state then
      sync_active_preview(env)
      learn_and_commit(env, env.state.active)
    end
    return 1
  elseif k == "Return" or k == "KP_Enter" then
    if s.cursor then finalize_segment_pending(env) end
    if env.state then
      sync_active_preview(env)
      learn_and_commit(env)
    end
    return 1
  elseif k == "Shift+Left" or k == "Shift+Right" then
    finalize_segment_pending(env)
    if env.state then resize_active(env, k == "Shift+Left" and -1 or 1) end
    return 1
  elseif k == "Left" or k == "ISO_Left_Tab" or k == "Shift+Tab" then
    finalize_segment_pending(env)
    s = env.state
    if s then
      local prev = doc.find_editable_clause(s.clauses, s.active - 1, -1)
      if prev then focus_clause(env, prev) end
    end
    return 1
  elseif k == "Right" then
    finalize_segment_pending(env)
    s = env.state
    if s then
      local nxt = doc.find_editable_clause(s.clauses, s.active + 1, 1)
      if nxt then focus_clause(env, nxt) end
    end
    return 1
  elseif k == "Home" then
    finalize_segment_pending(env)
    if env.state then focus_clause(env, doc.first_editable(env.state.clauses)) end
    return 1
  elseif k == "End" then
    finalize_segment_pending(env)
    s = env.state
    if s then
      local last_e = doc.find_editable_clause(s.clauses, #s.clauses, -1)
      if last_e then focus_clause(env, last_e) end
    end
    return 1
  elseif k == "Up" or k == "Down" then
    step_candidate(env, k == "Down" and 1 or -1)
    return 1
  elseif k == "BackSpace" then
    local cl = s.clauses[s.active]
    if cl and doc.is_locked(cl) then
      doc.push_history(s)
      doc.set_status(cl, doc.STATUS.CHOSEN)
      cl.override = nil
      refresh(env)
      return 1
    end
    return 1
  elseif k == "F24" and ctx:get_property("finput_segment_hit") ~= "" then
    finalize_segment_pending(env)
    s = env.state
    if not s then return 1 end
    local target = tonumber(ctx:get_property("finput_segment_hit"))
    if target then edit_unit_hit(env, target) end
    return 1
  elseif k == "Tab" or
      (k == "space" and (not env.japanese or ctx:get_option("finput_ja_direct_select"))) then
    local chosen = ctx:get_selected_candidate()
    accept_preserving_choice(env, chosen and chosen.text, false)
    return 1
  elseif k == "space" then
    step_candidate(env, 1)
    return 1
  elseif env.japanese and k == "Control+k" then
    finalize_segment_pending(env)
    apply_japanese_ctrl_k(env)
    return 1
  elseif slot and ctx:has_menu() then
    local seg = ctx.composition:back()
    local size = tonumber(ctx:get_property(words.grid_page)) or env.engine.schema.page_size
    local index = seg.selected_index - seg.selected_index % size + slot
    local target = slot < size and seg:get_candidate_at(index) or nil
    if target then
      seg.selected_index = index
      accept_preserving_choice(env, target.text, true)
    end
    return 1
  elseif k == env.prev or k == env.next or k == "Page_Up" or k == "Page_Down" then
    if k == "Page_Up" or k == "Page_Down" then
      local seg = ctx.composition:back()
      if seg then
        local grid_size = tonumber(ctx:get_property(words.grid_page))
        local size = grid_size or env.engine.schema.page_size or 5
        local start = seg.selected_index - seg.selected_index % size
        local target = math.max(0, start + (k == "Page_Down" and size or -size))
        if seg:get_candidate_at(target) then
          seg.selected_index = target
          if grid_size then ctx:set_property(words.grid_page, "paged") end
        end
      end
    else
      words.paging.func(key, env)
    end
    if s.clauses[s.active] and not doc.is_locked(s.clauses[s.active]) then
      doc.set_status(s.clauses[s.active], doc.STATUS.CHOSEN)
    end
    sync_active_preview(env)
    return 1
  elseif k == env.switch then
    return 2
  else
    return (key:ctrl() or key:alt() or key:super()) and 0 or 1
  end
end

function translator.init(env)
end

function translator.fini(env)
  if env.ja_init and ja.translator.fini then ja.translator.fini(env) end
end

function translator.func(input, seg, env)
  local ctx = env.engine.context
  local code = ctx:get_property(query_prop)
  if code == "" or seg.start ~= 0 or seg._end ~= #ctx.input then return end
  local seen = {}
  local function emit(text, kind, _, _, comment)
    if not text or text == "" or seen[text] then return end
    seen[text] = true
    local custom = kind == "finput_word" or kind == "user_phrase"
    local label = custom and words.marker or (kind == words.japanese_fuzzy and comment) or ""
    local c = Candidate("finput_piece", seg.start, seg._end, text, label)
    c.quality = 20000
    yield(c)
  end
  local forced = ctx:get_property(override_prop)
  if forced ~= "" then emit(forced, "sentence") end
  if code:sub(1, 1) == "=" then
    local lit = code:sub(2)
    local schema = env.engine.schema
    if lit:match("^%d+$") then
      local full = digits.fullwidth(lit)
      local grouped = digits.with_commas(lit)
      if schema.schema_id == "finput_ja" then
        local prefer_full = words.prefer_fullwidth_digits(env)
        if prefer_full then
          emit(full, "sentence")
          emit(lit, "sentence")
        else
          emit(lit, "sentence")
          emit(full, "sentence")
        end
        if grouped then
          if prefer_full then
            emit(digits.fullwidth(grouped), "sentence")
            emit(grouped, "sentence")
          else
            emit(grouped, "sentence")
            emit(digits.fullwidth(grouped), "sentence")
          end
        end
        local circled = digits.circled(lit)
        if circled then emit(circled, "sentence") end
        local kanji = digits.kanji(lit)
        if kanji then emit(kanji, "sentence") end
        local daiji = digits.daiji(lit)
        if daiji then emit(daiji, "sentence") end
        emit(digits.each(lit), "sentence")
      else
        if ctx:get_option("full_shape") then
          emit(full, "sentence")
          if grouped then emit(digits.fullwidth(grouped), "sentence") end
          emit(lit, "sentence")
          if grouped then emit(grouped, "sentence") end
        else
          emit(lit, "sentence")
          if grouped then emit(grouped, "sentence") end
          emit(full, "sentence")
          if grouped then emit(digits.fullwidth(grouped), "sentence") end
        end
        local circled = digits.circled(lit)
        if circled then emit(circled, "sentence") end
      end
      return
    end
    local lower = lit:lower()
    local canon = lexicon.lookup(lower)
    if canon and lit == lower then emit(canon, "sentence") end
    emit(lit, "sentence")
    if lower ~= lit then emit(lower, "sentence") end
    if canon and lit ~= lower then emit(canon, "sentence") end
    if lit:upper() ~= lit then emit(lit:upper(), "sentence") end
    local fw = decode.to_fullwidth_ascii(lit)
    if fw ~= lit then emit(fw, "sentence") end
    if #lower >= 2 then
      local cap = lower:sub(1, 1):upper() .. lower:sub(2)
      if cap ~= lit then emit(cap, "sentence") end
    end
    if lower ~= lit then
      local fw_lower = decode.to_fullwidth_ascii(lower)
      if fw_lower ~= fw and fw_lower ~= lower then emit(fw_lower, "sentence") end
    end
    local target = ctx:get_property(preferred_prop)
    if target ~= "" then emit(target, "sentence") end
    return
  end
  local schema = env.engine.schema
  if schema.schema_id == "finput_ja" then
    if not env.ja_init then
      env.ja_init = true
      ja.translator.init(env)
    end
    local piece = Segment(0, #code)
    piece.tags = Set({"abc"})
    ja.candidates(code, piece, env, emit)
    local target = ctx:get_property(preferred_prop)
    if target ~= "" then emit(target, "sentence") end
    return
  end
  local faded = words.lookup(schema, code, emit, nil, nil, env.engine.context:get_property("finput_application"))
  words.lookup_flexible(schema, code, emit)
  local target = ctx:get_property(preferred_prop)
  if target ~= "" then emit(target, "sentence") end
  local stream = decode.dictionary(env, code, faded)
  if stream then
    for c in stream:iter() do
      if c._end < #code then break end
      if c._end == #code and (c.type ~= "user_phrase" or words.native_visible(schema.schema_id, code, c.text)) then
        emit(c.text, c.type)
      end
    end
  end
  if not next(seen) and ctx:get_property(single_unit_prop) == "1" then
    emit(code, "sentence")
  end
end

local function exact(stream, env)
  local ctx = env.engine.context
  local active = ctx:get_property(layout_prop) ~= ""
  local schema = env.engine.schema.schema_id
  local seg = not active and ctx.composition:back() or nil
  local seg_has_upper = seg and seg:has_tag("abc") and
      ctx.input:sub(seg.start + 1, seg._end):find("[A-Z]") ~= nil
  for c in stream:iter() do
    if seg_has_upper and (c.start ~= seg.start or c._end ~= seg._end) then
      -- Skip partial lowercase prefix matches when the active segment has uppercase.
    elseif not active and c.type == "user_phrase" then
      local code = ctx.input:sub(c.start + 1, c._end)
      local canonical = schema == "finput_ja" and ja.dictionary_code(code) or code
      local ja_visible = schema ~= "finput_ja" or
          (words.native_visible(schema, code, c.text) and
           (not canonical or canonical == code or words.native_visible(schema, canonical, c.text)))
      if ja_visible and words.native_preference(schema, code, c.text) then
        c.comment = words.marker
        yield(c)
      elseif schema == "finput_zh" and words.native_visible(schema, code, c.text) then
        local piece = Segment(c.start, c._end)
        piece.tags = Set({"abc"})
        local dict = words.ensure_base(env)
        local base = dict and dict:query(code, piece)
        if base then
          for word in base:iter() do
            if word._end ~= c._end then break end
            yield(word)
            if word.text == c.text then break end
          end
        end
      end
    elseif not active or c.type == "finput_piece" then
      yield(c)
    end
  end
end

-- Strip Phrase/Sentence/wrapper objects at the very end of the filter pipeline
-- when learning is paused so upstream filters keep intact :to_sentence()/:to_phrase().
local function freeze_learning(stream, env)
  if env.engine.context:get_option("finput_learning") then
    for c in stream:iter() do yield(c) end
    return
  end
  for c in stream:iter() do
    local g = c:get_genuine() or c
    if c.type == "uniquified" or g ~= c or
        g.type == "phrase" or g.type == "sentence" or g.type == "user_phrase" then
      local plain = Candidate(c.type == "uniquified" and g.type or c.type,
                              c.start, c._end, c.text, c.comment)
      plain.preedit, plain.quality = c.preedit, c.quality
      yield(plain)
    else
      yield(c)
    end
  end
end

return {processor = processor, translator = translator, exact = exact, filter = {func = exact}, freeze_learning = freeze_learning}
