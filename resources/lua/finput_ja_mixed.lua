-- Unified Japanese + English mixed-input segmentation, cross-segment learned
-- phrase recall, S9 contextual reranking with noun anchoring, and lowercase
-- embedded-English promotion (symmetric with finput_zh_mixed.lua).
local context = require("finput_context")
local digits = require("finput_digits")
local lexicon = require("finput_en_lexicon")
local ja = require("finput_japanese")
local mixed = require("finput_mixed")
local history = require("finput_words")
local M = {}

local strict_syllables = ja.strict_syllables
local strict_prefixes = ja.strict_prefixes
local reading = ja.reading
local kana_code = ja.kana_code
local is_romaji_prefix = ja.is_romaji_prefix
local split_trailing_romaji = ja.split_trailing_romaji
local active_sentence_context = ja.active_sentence_context
local model_results = ja.model_results
local alphabet_forms = ja.alphabet_forms

local ja_lm_native, ja_lm_attempted = nil, false
local function get_ja_lm()
  if ja_lm_attempted then return ja_lm_native end
  ja_lm_attempted = true
  local host = os.getenv("FINPUT_JA_LM_HOST")
  local loader = host and package.loadlib(host, "luaopen_finput_ja_lm")
  if loader then
    local ok, mod = pcall(loader)
    if ok and type(mod) == "table" and mod.ready and mod.score then
      ja_lm_native = mod
    end
  end
  return ja_lm_native
end

local single_kana_particles = {
  ["に"]=true, ["の"]=true, ["は"]=true, ["が"]=true, ["を"]=true,
  ["で"]=true, ["と"]=true, ["へ"]=true, ["も"]=true, ["や"]=true, ["か"]=true,
}

local function analyze_strict_kana(s, at_end)
  local units, i = {}, 1
  local has_syllable, pending_n = false, false
  while i <= #s do
    local start = i
    local c, next_c = s:sub(i, i), s:sub(i + 1, i + 1)
    if c == "n" and next_c == "n" then
      units[#units + 1] = {start=start, finish=i + 1, is_ascii=false}
      i = i + 2
    elseif c == "n" and not next_c:match("[aiueoy]") then
      pending_n = next_c == ""
      local finish = i + (next_c == "'" and 1 or 0)
      units[#units + 1] = {start=start, finish=finish, is_ascii=false}
      i = finish + 1
    elseif (c == next_c and c:match("[bcdfghjkmprstvwz]")) or s:sub(i, i + 2) == "tch" then
      units[#units + 1] = {start=start, finish=i, is_ascii=false}
      i = i + 1
    else
      local length = math.min(4, #s - i + 1)
      while length > 1 and not strict_syllables[s:sub(i, i + length - 1)] do length = length - 1 end
      local syllable = strict_syllables[s:sub(i, i + length - 1)]
      if syllable then
        has_syllable = true
        units[#units + 1] = {start=start, finish=i + length - 1, is_ascii=false}
      else
        units[#units + 1] = {start=start, finish=i, is_ascii=true}
      end
      i = i + length
    end
  end
  -- When at the end of active input, allow a valid trailing romaji prefix
  -- (e.g. "h" in "nih", "w" in "inputw") without counting it as invalid.
  local trailing_prefix_start = #s + 1
  if at_end and #units > 0 and units[#units].is_ascii then
    local run_start = #units
    while run_start > 1 and units[run_start - 1].is_ascii do run_start = run_start - 1 end
    for u = run_start, #units do
      local tail = s:sub(units[u].start)
      if strict_prefixes[tail] then
        trailing_prefix_start = units[u].start
        break
      end
    end
  end
  local last_invalid_end = 0
  for _, u in ipairs(units) do
    if u.is_ascii and u.start < trailing_prefix_start then
      last_invalid_end = u.finish
    end
  end
  local has_trailing_prefix = trailing_prefix_start <= #s
  return {
    last_invalid_end = last_invalid_end,
    has_trailing_prefix = has_trailing_prefix,
    has_syllable = has_syllable,
    pending_n = pending_n,
    is_complete = last_invalid_end == 0 and not has_trailing_prefix and not pending_n,
  }
end

local function is_japanese_span(s, at_end)
  if s == "" then return true end
  return analyze_strict_kana(s, at_end).last_invalid_end == 0
end

local function reachable_japanese(s, start, at_end)
  local n = #s
  local targets = {}
  local pos = start
  while pos < n do
    local c = s:sub(pos + 1, pos + 1)
    local next_c = s:sub(pos + 2, pos + 2)
    if c == "n" and next_c == "n" then
      pos = pos + 2
      targets[pos] = true
    elseif c == "n" and next_c == "'" then
      pos = pos + 2
      targets[pos] = true
    elseif c == "n" and not next_c:match("[aiueoy]") then
      pos = pos + 1
      targets[pos] = true
    elseif (c == next_c and c:match("[bcdfghjkmprstvwz]")) or s:sub(pos + 1, pos + 3) == "tch" then
      -- Geminate っ cannot terminate a native span on its own; advance without
      -- recording pos as an end boundary.
      pos = pos + 1
    else
      local length = math.min(4, n - pos)
      while length > 1 and not strict_syllables[s:sub(pos + 1, pos + length)] do
        length = length - 1
      end
      if strict_syllables[s:sub(pos + 1, pos + length)] then
        pos = pos + length
        targets[pos] = true
      else
        break
      end
    end
  end
  if at_end then
    if start < n and strict_prefixes[s:sub(start + 1)] then
      targets[n] = true
    end
    for p in pairs(targets) do
      if p < n and strict_prefixes[s:sub(p + 1)] then
        targets[n] = true
        break
      end
    end
  end
  return targets
end

local function combines_with_consonant(ch_lower, rest)
  if ch_lower:match("^[aeiou]$") or rest == "" then return false end
  local joined = ch_lower .. rest
  for len = math.min(4, #joined), 2, -1 do
    if strict_syllables[joined:sub(1, len)] then return true end
  end
  return false
end

local japanese_mixed_spec = {
  kind = "jp",
  digits = true,
  analyze = analyze_strict_kana,
  valid_before_brand = function(before)
    if before == "" or before:match("^[0-9]+$") then return true end
    local _, rest = before:match("^([0-9]*)(.*)$")
    return rest == "" or analyze_strict_kana(rest, false).last_invalid_end == 0
  end,
  split_single_upper = function(head, lower_run, standalone, at_end, info)
    if info.last_invalid_end > 0 then
      -- Lowercase contains non-romaji characters (e.g. Finputwotsukau, Foobarnohanashi).
      return info.last_invalid_end
    end
    local ch_lower = head:lower()
    if standalone and analyze_strict_kana(ch_lower .. lower_run, true).last_invalid_end == 0 then
      -- Standalone capitalized romaji (e.g. Nihon, Kyou, Ano): keep in pure alphabet mode.
      return #lower_run
    end
    if combines_with_consonant(ch_lower, lower_run) and
        analyze_strict_kana(ch_lower .. lower_run, at_end).last_invalid_end == 0 then
      -- Capitalized consonant+vowel word (e.g. Rime, Windo, Finpu while typing Finput).
      return #lower_run
    end
    if info.has_trailing_prefix or (not info.has_syllable and info.pending_n) then
      -- Incomplete trailing consonant (e.g. Finput, Zed, Fn).
      return #lower_run
    end
    -- Single uppercase label followed by valid Japanese (e.g. Cgengo, Bsha, Fni, AtoB, Asan).
    return 0
  end,
  lowercase = {
    is_native_span = is_japanese_span,
    reachable_native = reachable_japanese,
    pattern = "^[a-z'_-]+$",
  },
}

function M.segment(input)
  return mixed.segment_two_stage(input, japanese_mixed_spec)
end

local function rerank_mixed_forms(kana, forms, recent, prune_kana_bytes)
  local native = get_ja_lm()
  if not native or not native.ready() or #forms < 1 or #kana > 3 * 64 then return forms end
  local costs, best_text, best_cost = native.score(kana, recent, forms)
  if not costs or #costs ~= #forms or costs[1] == math.huge then return forms end
  local has_ctx = recent ~= ""
  local neutral_costs
  local pmi_alpha = 0.12
  local best_neutral = math.huge
  if has_ctx and #forms >= 2 and #kana <= 3 * 16 then
    neutral_costs = native.score(kana, "", forms, false)
    if neutral_costs and #neutral_costs == #forms then
      for _, nc in ipairs(neutral_costs) do
        if nc < best_neutral then best_neutral = nc end
      end
    else
      neutral_costs = nil
    end
  end
  local function adjusted_cost(i, cost)
    local nc = neutral_costs and neutral_costs[i]
    if nc and nc < math.huge and nc <= best_neutral + 5000 then
      return cost - pmi_alpha * (nc - cost)
    end
    return cost
  end
  local lead_margin = has_ctx and 200 or 300
  local best_existing = costs[1] - lead_margin
  local ref_cost = math.huge
  local ranked, scored = {}, {}
  for i, cost in ipairs(costs) do
    scored[forms[i]] = true
    if cost < math.huge then
      if cost < ref_cost then ref_cost = cost end
      local raw_effective = i == 1 and (cost - lead_margin) or cost
      if raw_effective < best_existing then best_existing = raw_effective end
      local adj = adjusted_cost(i, cost)
      local effective = i == 1 and (adj - lead_margin) or adj
      ranked[#ranked + 1] = {text=forms[i], cost=effective, raw_cost=cost, index=i}
    end
  end
  table.sort(ranked, function(a, b)
    if a.cost ~= b.cost then return a.cost < b.cost end
    return a.index < b.index
  end)
  local out, seen = {}, {}
  local synth_margin = has_ctx and 300 or 500
  if best_text and best_text ~= "" and best_text ~= kana and not scored[best_text] and
      best_cost and best_cost < math.huge and
      best_cost + synth_margin < costs[1] and best_cost < best_existing then
    seen[best_text] = true
    out[#out + 1] = best_text
    if best_cost < ref_cost then ref_cost = best_cost end
  end
  local prune = (prune_kana_bytes or #kana) >= 24 and ref_cost < math.huge
  local sentence_prune_gap, sentence_max = 2000, 3
  for _, item in ipairs(ranked) do
    if not seen[item.text] then
      if not prune or #out == 0 or (#out < sentence_max and item.raw_cost - ref_cost <= sentence_prune_gap) then
        seen[item.text] = true
        out[#out + 1] = item.text
      end
    end
  end
  if not prune then
    for _, text in ipairs(forms) do
      if not seen[text] then
        seen[text] = true
        out[#out + 1] = text
      end
    end
  end
  return out
end

local post_en_kana = "しすてむ"
local post_en_surface = "システム"

local function convert_jp_kana_segment(jp_kana, raw, env, baseline, use_rerank, after_en, recent)
  recent = recent or ""
  local klen = jp_kana and utf8.len(jp_kana)
  if not jp_kana or jp_kana == "" or not klen or klen > 64 then return {jp_kana or raw} end
  local ctx = env.engine.context
  local app = not baseline and ctx:get_property("finput_application") or ""
  local ver = history.version and history.version() or 0
  local seg_cache = env.mixed_seg_cache
  if not seg_cache then seg_cache = {count=0}; env.mixed_seg_cache = seg_cache end
  local cache_key = jp_kana .. "\0" .. (raw or "") .. "\0" .. recent .. "\0" ..
      (use_rerank and "1" or "0") .. "\0" .. (baseline and "1" or "0") .. "\0" ..
      (after_en and "1" or "0") .. "\0" .. app .. "\0" .. tostring(ver)
  local cached = seg_cache[cache_key]
  if cached then return cached end

  local forms, seen, pinned, pinned_set, keep = {}, {}, {}, {}, {}
  local function add(text, is_pinned, is_keep)
    if not text or text == "" or seen[text] then return end
    seen[text] = true
    forms[#forms + 1] = text
    if is_pinned then
      pinned[#pinned + 1] = text
      pinned_set[text] = true
    end
    if is_keep then keep[#keep + 1] = text end
  end
  local is_single_particle = klen == 1 and single_kana_particles[jp_kana]
  if is_single_particle then
    add(jp_kana)
  end
  local schema = env.engine.schema
  if raw then
    history.configured(schema, raw, function(text) add(text, not is_single_particle, true) end)
    if not baseline then
      local alpha
      local function allow_jp_learned(text)
        if not text:find("[\128-\255]") then return false end
        if not alpha then
          local _, aforms = alphabet_forms(raw)
          alpha = aforms or {}
        end
        if alpha[text] then return false end
        if not ctx:get_option("finput_english_mixed") and lexicon.lookup(raw) == text then
          return false
        end
        if not ctx:get_option("finput_associate") and history.is_circled_number(text) then
          return false
        end
        return true
      end
      history.lookup_learned(schema, raw, function(text, segmented, joined)
        if allow_jp_learned(text) then
          add(text, (segmented or joined) and not is_single_particle, true)
        end
      end, app)
      local pair = history.temporary(ctx, raw)
      if pair and allow_jp_learned(pair) then
        add(pair, not is_single_particle, true)
      end
    end
  end
  local mcache = env.mixed_cache
  if not mcache then mcache = {}; env.mixed_cache = mcache end
  -- A Japanese segment following an English noun (e.g. GitHub + niageru, FNST + nihoumonsuru)
  -- is not at sentence start; decoding after a neutral noun prefix prevents BOS dependent-start
  -- penalties from turning particles into homophone verbs/numerals (e.g. 煮上げる / 二訪問).
  local use_noun_anchor = after_en and klen >= 2 and klen <= 58
  if use_noun_anchor then
    local anchored = model_results(post_en_kana .. jp_kana, mcache)
    if anchored then
      for _, text in ipairs(anchored) do
        if text:sub(1, #post_en_surface) == post_en_surface then
          add(text:sub(#post_en_surface + 1))
          if #forms >= 8 then break end
        end
      end
    end
  end
  if #forms < 4 then
    local sentences = klen >= 2 and model_results(jp_kana, mcache) or nil
    if sentences then
      for _, text in ipairs(sentences) do
        add(text)
        if #forms >= 8 then break end
      end
    end
  end
  if #forms < 4 then
    local base = env.base or history.ensure_base(env)
    if base then
      local canonical = kana_code(jp_kana)
      if canonical then
        local piece = Segment(0, #canonical)
        piece.tags = Set({"abc"})
        local stream = base:query(canonical, piece)
        if stream then
          local scanned = 0
          for c in stream:iter() do
            scanned = scanned + 1
            if scanned > 16 or #forms >= 6 then break end
            if c._end == #canonical then add(c.text) end
          end
        end
      end
    end
  end
  if #forms == 0 then add(jp_kana) end
  if use_rerank and not baseline and klen >= 2 and #forms >= 1 then
    local pool = forms
    if #pinned > 0 then
      pool = {}
      for _, f in ipairs(forms) do
        if not pinned_set[f] then pool[#pool + 1] = f end
      end
    end
    local reranked_pool = pool
    if #pool >= 1 then
      if use_noun_anchor then
        local anchored_forms = {}
        for i, f in ipairs(pool) do anchored_forms[i] = post_en_surface .. f end
        local reranked = rerank_mixed_forms(post_en_kana .. jp_kana, anchored_forms, recent, #jp_kana)
        local stripped, seen_s = {}, {}
        for _, text in ipairs(reranked) do
          if text:sub(1, #post_en_surface) == post_en_surface then
            local s = text:sub(#post_en_surface + 1)
            if s ~= "" and not seen_s[s] then
              seen_s[s] = true
              stripped[#stripped + 1] = s
            end
          end
        end
        if #stripped > 0 then reranked_pool = stripped end
      else
        reranked_pool = rerank_mixed_forms(jp_kana, pool, recent, #jp_kana)
      end
    end
    if #pinned > 0 or #keep > 0 then
      local merged, seen_m = {}, {}
      local function push_m(t)
        if t and t ~= "" and not seen_m[t] then
          seen_m[t] = true
          merged[#merged + 1] = t
        end
      end
      for _, t in ipairs(pinned) do push_m(t) end
      for _, t in ipairs(reranked_pool) do push_m(t) end
      for _, t in ipairs(keep) do push_m(t) end
      forms = merged
    else
      forms = reranked_pool
    end
  end
  while #forms > 6 do forms[#forms] = nil end
  if seg_cache.count >= 64 then
    for k in pairs(seg_cache) do seg_cache[k] = nil end
    seg_cache.count = 0
  end
  seg_cache.count = seg_cache.count + 1
  seg_cache[cache_key] = forms
  return forms
end

local function convert_jp_segment(seg_raw, is_last, env, baseline, use_rerank, after_en, recent)
  local num, rest = seg_raw:match("^([0-9]+)(.+)$")
  if num and rest then
    local rest_forms, rest_kana = convert_jp_segment(rest, is_last, env, baseline, use_rerank, false, recent)
    local forms, seen = {}, {}
    local function add(text)
      if not text or seen[text] then return end
      seen[text] = true
      forms[#forms + 1] = text
    end
    local full = digits.fullwidth(num)
    local primary, secondary = num, full
    if history.prefer_fullwidth_digits(env) then primary, secondary = full, num end
    if rest_forms[1] then
      add(primary .. rest_forms[1])
      add(secondary .. rest_forms[1])
    end
    for i = 2, #rest_forms do add(primary .. rest_forms[i]) end
    return forms, primary .. rest_kana
  elseif seg_raw:match("^[0-9]+$") then
    local full = digits.fullwidth(seg_raw)
    if history.prefer_fullwidth_digits(env) then return {full, seg_raw}, full end
    return {seg_raw, full}, seg_raw
  end
  local jp_kana, _, pending_n = reading(seg_raw)
  if is_last and pending_n and seg_raw == "n" then
    return {"n"}, "n"
  end
  if jp_kana:find("[ -~]") then
    local done_kana, tail_ascii = jp_kana:match("^(.-)([ -~]+)$")
    if done_kana and done_kana ~= "" and not done_kana:find("[ -~]") then
      local base_forms = convert_jp_kana_segment(done_kana, nil, env, baseline, use_rerank, after_en, recent)
      local forms = {}
      for _, f in ipairs(base_forms) do forms[#forms + 1] = f .. tail_ascii end
      return forms, jp_kana
    end
    return {jp_kana}, jp_kana
  end
  local forms = convert_jp_kana_segment(jp_kana, seg_raw, env, baseline, use_rerank, after_en, recent)
  return forms, jp_kana
end
M.convert_jp_segment = convert_jp_segment

local function split_japanese_digits(segments)
  local pieces = {}
  for _, seg in ipairs(segments) do
    if seg.kind == "jp" and seg.raw:find("[a-z'_-]%d") then
      local start = 1
      while start <= #seg.raw do
        local first, last = seg.raw:find("%d+", start)
        if not first then
          pieces[#pieces + 1] = {kind="jp", raw=seg.raw:sub(start)}
          break
        end
        if first > start then
          pieces[#pieces + 1] = {kind="jp", raw=seg.raw:sub(start, first - 1)}
        end
        pieces[#pieces + 1] = {kind="digit", raw=seg.raw:sub(first, last)}
        start = last + 1
      end
    else
      pieces[#pieces + 1] = seg
    end
  end
  return pieces
end

local function jp_split_points(raw, at_end)
  if not raw or #raw < 2 then return {} end
  local units = {}
  reading(raw, units)
  if #units < 2 then return {} end
  local end_offset, total = {}, 0
  for i, u in ipairs(units) do
    total = total + #u.raw
    end_offset[i] = total
  end
  local splits, seen = {}, {}
  for u = 1, #units - 1 do
    local left_raw = raw:sub(1, end_offset[u])
    local right_raw = raw:sub(end_offset[u] + 1):gsub("^'+", "")
    local clean_left = left_raw:gsub("'+$", "")
    if clean_left ~= "" and right_raw ~= "" then
      local lk = reading(left_raw)
      if not lk:find("[ -~]") then
        local rk = reading(right_raw)
        local rk_complete = not rk:find("[ -~]")
        local rk_ok = rk_complete or (at_end and (
          split_trailing_romaji(rk) ~= nil or right_raw == "n" or is_romaji_prefix(right_raw)
        ))
        if rk_ok then
          local key = clean_left .. "\0" .. right_raw
          if not seen[key] then
            seen[key] = true
            splits[#splits + 1] = {
              left = clean_left,
              right = right_raw,
              left_units = utf8.len(lk) or 0,
              right_units = rk_complete and (utf8.len(rk) or 0) or 0,
            }
          end
        end
      end
    end
  end
  return splits
end

local function lookup_mixed_jp_span(span_raw, explicit_only, env, baseline)
  local schema = env.engine.schema
  local ctx = env.engine.context
  local forms, seen = {}, {}
  local function add(text)
    if not text or text == "" or text == span_raw or seen[text] or #forms >= 4 then return end
    if not text:find("[\128-\255]") then return end
    seen[text] = true
    forms[#forms + 1] = text
  end
  history.configured(schema, span_raw, add)
  if not baseline then
    history.lookup_learned(schema, span_raw, function(text, segmented)
      if not explicit_only or segmented then add(text) end
    end, ctx:get_property("finput_application"))
    if not explicit_only then
      local pair = history.temporary(ctx, span_raw)
      if pair then add(pair) end
    end
  end
  return #forms > 0 and forms or nil
end

function M.mixed_forms(segments, env, baseline)
  segments = split_japanese_digits(segments)
  local ctx = env.engine.context
  local use_rerank = not baseline and ctx:get_option("finput_rerank")
  local base_ctx = (use_rerank and env.committed)
      and active_sentence_context(context.get(env.committed, ctx)) or ""
  local function eval_segments(segs)
    local running_ctx = base_ctx
    local seg_forms, seg_kana = {}, {}
    for i, seg in ipairs(segs) do
      if seg.kind == "matched" then
        seg_forms[i] = seg.forms
        seg_kana[i] = ""
        if use_rerank and seg.forms[1] then
          running_ctx = active_sentence_context(running_ctx .. seg.forms[1])
        end
      elseif seg.kind == "en" then
        seg_forms[i] = {seg.display or seg.raw}
        seg_kana[i] = seg.raw
      elseif seg.kind == "digit" then
        local full = digits.fullwidth(seg.raw)
        if history.prefer_fullwidth_digits(env) then
          seg_forms[i] = {full, seg.raw}
          seg_kana[i] = full
        else
          seg_forms[i] = {seg.raw, full}
          seg_kana[i] = seg.raw
        end
      else
        local prev = i > 1 and segs[i - 1] or nil
        local after_en = prev ~= nil and (prev.kind == "en" or
            (prev.kind == "matched" and prev.forms[1] and prev.forms[1]:match("[A-Za-z0-9]$") ~= nil))
        seg_forms[i], seg_kana[i] = convert_jp_segment(
            seg.raw, i == #segs, env, baseline, use_rerank, after_en, running_ctx)
        if #seg_forms[i] == 0 then seg_forms[i][1] = seg.raw end
        if use_rerank and seg_forms[i][1] then
          running_ctx = active_sentence_context(running_ctx .. seg_forms[i][1])
        end
      end
    end
    return seg_forms, seg_kana
  end
  local resolved = mixed.resolve_spans(segments, "jp", function(r, novel_only)
    return lookup_mixed_jp_span(r, novel_only, env, baseline)
  end, jp_split_points)
  if not resolved then
    local seg_forms, seg_kana = eval_segments(segments)
    local results, seen = mixed.combine_forms(seg_forms, 6)
    local kana_form = table.concat(seg_kana)
    return results, not seen[kana_form] and kana_form
  end
  local matched_seg_forms = eval_segments(resolved)
  local matched_results = mixed.combine_forms(matched_seg_forms, 6)
  local orig_seg_forms, orig_kana = eval_segments(segments)
  local fallback_results = mixed.combine_forms(orig_seg_forms, 6)
  local results, seen = mixed.merge_with_fallback(matched_results, fallback_results, 6)
  local kana_form = table.concat(orig_kana)
  return results, not seen[kana_form] and kana_form
end

function M.is_mixed(input)
  return M.segment(input) ~= nil
end

function M.has_incomplete_mixed(input)
  local segments = M.segment(input)
  if not segments then return false end
  segments = split_japanese_digits(segments)
  for i, seg in ipairs(segments) do
    if seg.kind == "jp" then
      local raw = seg.raw:gsub("^[0-9]+", "")
      if raw ~= "" then
        local jp_kana, _, pending_n = reading(raw)
        if jp_kana:find("[ -~]") or (i == #segments and pending_n and raw == "n") then
          return true
        end
      end
    end
  end
  return false
end

function M.mixed_alphabet_candidates(input, env, emit, baseline)
  local segments = M.segment(input)
  if not segments then return false end
  local ctx = env.engine.context
  local schema = env.engine.schema
  local seen = {}
  local function offer(text, comment)
    if not text or text == "" or text == input or seen[text] then return end
    seen[text] = true
    emit(text, "finput_alphabet", nil, text, comment or "")
  end
  if baseline then
    history.configured(schema, input, function(text) offer(text, history.marker) end)
  else
    history.configured(schema, input, function(text) offer(text, history.marker) end)
    history.lookup_learned(schema, input, function(text)
      offer(text, history.marker)
    end, ctx:get_property("finput_application"))
    local pair = history.temporary(ctx, input)
    if pair then offer(pair, history.marker) end
  end
  local results, kana_form = M.mixed_forms(segments, env, baseline)
  for _, text in ipairs(results) do
    offer(text)
  end
  if kana_form and kana_form ~= input then
    offer(kana_form)
  end
  return next(seen) ~= nil
end

local function is_protected_user_word(first, input_len)
  if not first or first.start ~= 0 or first._end ~= input_len then return false end
  local g = first:get_genuine() or first
  local kind = g.type
  return kind == "finput_word" or kind == "user_phrase" or
      first.comment == "finput_user_word"
end

local function find_correction(head)
  for _, c in ipairs(head) do
    local g = c:get_genuine() or c
    local comment = c.comment or ""
    local code = comment:match(history.correction .. ":(.+)$")
    if g.type == history.correction or code then
      return c, code
    end
  end
  return nil, nil
end

-- Reject accidental 3-letter English collisions inside short Japanese typos
-- (e.g. mactya -> mac + ちゃ) while allowing genuine 4+ letter words (docker,
-- windows, github, linux) and 3-letter words backed by a real Japanese phrase
-- or particle boundary (e.g. watashihamac, gitwotsukau).
local function plausible_lowercase_mixed(segments)
  local max_en, jp_chars, has_particle_edge = 0, 0, false
  for i, seg in ipairs(segments) do
    if seg.kind == "en" then
      if #seg.raw > max_en then max_en = #seg.raw end
    elseif seg.kind == "jp" then
      local k = reading(seg.raw)
      local len = utf8.len(k) or 0
      jp_chars = jp_chars + len
      if i > 1 and segments[i - 1].kind == "en" and len >= 1 then
        local first_char = k:sub(1, (utf8.offset(k, 2) or (#k + 1)) - 1)
        if single_kana_particles[first_char] then has_particle_edge = true end
      end
      if i < #segments and segments[i + 1].kind == "en" and len >= 1 then
        local last_off = utf8.offset(k, -1)
        if last_off and single_kana_particles[k:sub(last_off)] then has_particle_edge = true end
      end
    end
  end
  if max_en >= 4 then return true end
  return jp_chars >= 3 or has_particle_edge
end

local function beats_correction(native, env, ctx, segments, mixed_text, corr, corr_code)
  if not corr_code then return false end
  local corr_kana = reading(corr_code)
  local corr_len = utf8.len(corr_kana) or 0
  if corr_len == 0 or corr_kana:find("[ -~]") then return true end
  local norm_kana_parts = {}
  for _, seg in ipairs(segments) do
    if seg.kind == "en" then
      norm_kana_parts[#norm_kana_parts + 1] = post_en_kana
    else
      local k = reading(seg.raw)
      if k:find("[ -~]") then return false end
      norm_kana_parts[#norm_kana_parts + 1] = k
    end
  end
  local norm_kana = table.concat(norm_kana_parts)
  local norm_len = utf8.len(norm_kana) or 0
  if norm_len == 0 or norm_len > 64 or corr_len > 64 then return false end
  local norm_surface = mixed_text:gsub("[A-Za-z]+", post_en_surface)
  local recent = env.committed and active_sentence_context(context.get(env.committed, ctx)) or ""
  local corr_costs = native.score(corr_kana, recent, {corr.text}, false)
  local mixed_costs = native.score(norm_kana, recent, {norm_surface}, false)
  local corr_cost = corr_costs and corr_costs[1] or math.huge
  local mixed_cost = mixed_costs and mixed_costs[1] or math.huge
  if mixed_cost == math.huge then return false end
  if corr_cost == math.huge then return true end
  return (mixed_cost / norm_len) < (corr_cost / corr_len)
end

-- Promote the single best lowercase embedded-English candidate in Japanese
-- when the input cannot be read as pure kana (including explicit x/l small-kana
-- spellings), S9 reranking is enabled and ready, and either no romaji typo
-- correction applies or the mixed sentence scores cleaner in S9.
function M.promote_lowercase(env, input, head)
  local ctx = env.engine.context
  if not ctx:get_option("finput_english_mixed") or not ctx:get_option("finput_rerank") or
      ctx:get_option("ascii_mode") or input:find("[A-Z]") or
      ctx:get_property("finput_segment_layout") ~= "" then return nil end
  local native = get_ja_lm()
  if not native or not native.ready() then return nil end
  if ja.pending_split(ctx) or
      ctx:get_property("finput_ja_alphabet") == input or
      ctx:get_property("finput_ja_katakana") == input or
      ctx:get_property("finput_ja_hiragana") == input then
    return nil
  end
  -- Never replace valid complete kana (including explicit x/l small kana).
  local full_kana = reading(input)
  if not full_kana:find("[ -~]") then return nil end
  if head[1] and is_protected_user_word(head[1], #input) then return nil end

  local segments = M.segment(input)
  if not segments or not plausible_lowercase_mixed(segments) then return nil end
  local results, kana_form = M.mixed_forms(segments, env, false)
  local best = results and results[1]
  if not best or best == "" or best == input then return nil end
  local corr, corr_code = find_correction(head)
  if corr and not beats_correction(native, env, ctx, segments, best, corr, corr_code) then
    return nil
  end
  local cycling = ctx:get_property("finput_ja_conversion") == input
  local preedit = cycling and best or (kana_form or best)
  return {text = best, preedit = preedit}
end

return M
