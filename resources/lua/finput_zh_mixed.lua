-- Unified Chinese + English mixed-input segmentation, single-pass candidate
-- and preedit rendering, uppercase translator, and lowercase LM promotion.
local context = require("finput_context")
local mixed = require("finput_mixed")
local words = require("finput_words")
local zh_lm = require("finput_zh_lm")
local M = {}

local pinyin_prefixes = {}
for syl in pairs(context.valid_pinyin_syllables) do
  for i = 1, #syl do
    pinyin_prefixes[syl:sub(1, i)] = true
  end
end

local function is_pinyin_span(s, at_end)
  local n = #s
  if n == 0 then return true, false, false end
  local dp = {[0] = true}
  for i = 0, n - 1 do
    if dp[i] then
      if s:sub(i + 1, i + 1) == "'" then
        dp[i + 1] = true
      else
        local max_l = math.min(6, n - i)
        for len = 1, max_l do
          if context.valid_pinyin_syllables[s:sub(i + 1, i + len)] then
            dp[i + len] = true
          end
        end
      end
    end
  end
  if dp[n] then return true, true, false end
  if at_end then
    for i = n - 1, 0, -1 do
      if dp[i] then
        local tail = s:sub(i + 1)
        if not tail:find("'", 1, true) and pinyin_prefixes[tail] then
          return true, i > 0, true
        end
      end
    end
  end
  return false, false, false
end

local function reachable_pinyin(s, start, at_end)
  local n = #s
  local reachable = {[start] = true}
  local queue, head = {start}, 1
  while head <= #queue do
    local pos = queue[head]
    head = head + 1
    if pos < n then
      local ch = s:sub(pos + 1, pos + 1)
      if ch == "'" then
        if not reachable[pos + 1] then
          reachable[pos + 1] = true
          queue[#queue + 1] = pos + 1
        end
      else
        for len = 1, math.min(6, n - pos) do
          local piece = s:sub(pos + 1, pos + len)
          if not piece:match("^[a-z]+$") then break end
          if context.valid_pinyin_syllables[piece] and not reachable[pos + len] then
            reachable[pos + len] = true
            queue[#queue + 1] = pos + len
          end
        end
      end
    end
  end
  local targets = {}
  for pos in pairs(reachable) do
    if pos > start then targets[pos] = true end
    if at_end and pos < n then
      local tail = s:sub(pos + 1)
      if not tail:find("'", 1, true) and pinyin_prefixes[tail] then
        targets[n] = true
      end
    end
  end
  return targets
end

local function analyze_pinyin(s, at_end)
  local ok, has_syl, has_prefix = is_pinyin_span(s, at_end)
  if ok then
    return {last_invalid_end = 0, has_syllable = has_syl, has_trailing_prefix = has_prefix}
  end
  for k = 2, #s do
    local suf = s:sub(k)
    local sok, shas_syl, shas_prefix = is_pinyin_span(suf, at_end)
    if sok and shas_syl then
      return {last_invalid_end = k - 1, has_syllable = true, has_trailing_prefix = shas_prefix}
    end
  end
  return {last_invalid_end = #s, has_syllable = false, has_trailing_prefix = false}
end

local chinese_spec = {
  kind = "zh",
  digits = false,
  analyze = analyze_pinyin,
  valid_before_brand = function(before)
    return before == "" or is_pinyin_span(before, false)
  end,
  split_single_upper = function(head, lower_run, standalone, at_end, info)
    local ch_lower = head:lower()
    if standalone and is_pinyin_span(ch_lower .. lower_run, true) then return #lower_run end
    if info.last_invalid_end > 0 then return info.last_invalid_end end
    if not info.has_syllable and info.has_trailing_prefix then return #lower_run end
    if is_pinyin_span(ch_lower .. lower_run, at_end) and not info.has_syllable then return #lower_run end
    return 0
  end,
  lowercase = {
    is_native_span = is_pinyin_span,
    reachable_native = reachable_pinyin,
    pattern = "^[a-z']+$",
  },
}

M.is_pinyin_span = is_pinyin_span

function M.segment(input)
  return mixed.segment_two_stage(input, chinese_spec)
end

function M.pinyin_splits(raw, at_end)
  local n = #raw
  if n < 2 then return {} end
  local pref = {[0] = 0}
  for i = 0, n - 1 do
    local p = pref[i]
    if p then
      if raw:sub(i + 1, i + 1) == "'" then
        if not pref[i + 1] or p < pref[i + 1] then pref[i + 1] = p end
      else
        local max_l = math.min(6, n - i)
        for len = 1, max_l do
          if context.valid_pinyin_syllables[raw:sub(i + 1, i + len)] then
            local nxt = i + len
            if not pref[nxt] or p + 1 < pref[nxt] then pref[nxt] = p + 1 end
          end
        end
      end
    end
  end
  local full_units = {[n] = 0}
  for i = n - 1, 0, -1 do
    if raw:sub(i + 1, i + 1) == "'" then
      if full_units[i + 1] then full_units[i] = full_units[i + 1] end
    else
      local max_l = math.min(6, n - i)
      local best
      for len = 1, max_l do
        if context.valid_pinyin_syllables[raw:sub(i + 1, i + len)] then
          local rest = full_units[i + len]
          if rest and (not best or rest + 1 < best) then best = rest + 1 end
        end
      end
      if best then full_units[i] = best end
    end
  end
  local tail_ok
  if at_end then
    tail_ok = {[n] = true}
    for i = n - 1, 0, -1 do
      local tail = raw:sub(i + 1)
      if not tail:find("'", 1, true) and pinyin_prefixes[tail] then
        tail_ok[i] = true
      end
    end
    for i = n - 1, 0, -1 do
      if not tail_ok[i] then
        if raw:sub(i + 1, i + 1) == "'" then
          if tail_ok[i + 1] then tail_ok[i] = true end
        else
          local max_l = math.min(6, n - i)
          for len = 1, max_l do
            if context.valid_pinyin_syllables[raw:sub(i + 1, i + len)] and tail_ok[i + len] then
              tail_ok[i] = true
              break
            end
          end
        end
      end
    end
  end
  local splits, seen = {}, {}
  for i = 1, n - 1 do
    local pu = pref[i]
    local fu = full_units[i]
    if pu and pu > 0 and (fu ~= nil or (tail_ok and tail_ok[i])) then
      local left = raw:sub(1, i):gsub("'+$", "")
      local right = raw:sub(i + 1):gsub("^'+", "")
      if left ~= "" and right ~= "" then
        local key = left .. "\0" .. right
        if not seen[key] then
          seen[key] = true
          splits[#splits + 1] = {
            left = left,
            right = right,
            left_units = pu,
            right_units = fu or 0,
          }
        end
      end
    end
  end
  return splits
end

local function cache_pinyin_preedit(env, raw, display)
  local cache = env.mixed_pinyin_preedit
  if not cache or cache[0] >= 64 then
    cache = {[0] = 0}
    env.mixed_pinyin_preedit = cache
  end
  if cache[raw] == nil then
    cache[0] = cache[0] + 1
  end
  cache[raw] = display
end

local function pinyin_preedit(env, raw)
  local cache = env.mixed_pinyin_preedit
  local display = cache and cache[raw]
  if display ~= nil then return display end
  display = raw
  if env.dictionary == nil then
    env.dictionary = Component.Translator(env.engine, "", "script_translator@translator") or false
  end
  if env.dictionary then
    local segment = Segment(0, #raw)
    segment.tags = Set({"abc"})
    local stream = env.dictionary:query(raw, segment)
    if stream then
      for c in stream:iter() do
        if c._end == #raw and c.preedit and c.preedit ~= "" then
          display = c.preedit
          break
        end
      end
    end
  end
  cache_pinyin_preedit(env, raw, display)
  return display
end

function M.display_preedit(env, segments, preedit_map)
  if not segments then return nil end
  local parts = {}
  for _, segment in ipairs(segments) do
    if segment.kind == "zh" then
      parts[#parts + 1] = (preedit_map and preedit_map[segment.raw]) or pinyin_preedit(env, segment.raw)
    else
      parts[#parts + 1] = segment.raw
    end
  end
  return table.concat(parts, " ")
end

-- Convert a Chinese pinyin span and capture its spaced syllabification from the
-- same script_translator query so preedit construction does not re-query Rime.
-- For unpersonalized multi-word sentences, decode with zh_lm's mixed workspace
-- so spans like "cidianliyou" resolve to "词典里有" instead of unigram "词典理由".
local function convert_zh_segment(raw, env, baseline, left_context)
  if not raw:match("^[a-z']+$") then return {raw}, raw end
  local schema = env.engine.schema
  local ctx = env.engine.context
  local forms, seen = {}, {}
  local function add(text)
    if not text or text == "" or seen[text] or #forms >= 4 then return end
    seen[text] = true
    forms[#forms + 1] = text
  end
  local faded = false
  if baseline then
    words.configured(schema, raw, add)
  else
    faded = words.lookup(schema, raw, add, nil, nil, ctx:get_property("finput_application"))
    local pair = words.temporary(ctx, raw)
    if pair then add(pair) end
    if #forms < 4 then
      local fuzzy = words.read_fuzzy_flags(schema)
      for _, item in ipairs(words.collect_configured_matches(schema, raw, fuzzy)) do add(item.text) end
      for _, item in ipairs(words.collect_learned_matches(raw, fuzzy)) do
        if item.segmented then add(item.text) end
      end
    end
  end
  local pinned_count = #forms
  local preedit = env.mixed_pinyin_preedit and env.mixed_pinyin_preedit[raw] or nil
  local first_sentence
  if env.dictionary == nil then
    env.dictionary = Component.Translator(env.engine, "", "script_translator@translator") or false
  end
  if env.dictionary and (#forms < 4 or not preedit) then
    local piece = Segment(0, #raw)
    piece.tags = Set({"abc"})
    local stream = ((baseline or faded) and words.ensure_base(env) or env.dictionary):query(raw, piece)
    if stream then
      local best_partial, best_partial_end = nil, 0
      local scanned = 0
      for c in stream:iter() do
        scanned = scanned + 1
        if scanned > 20 or (#forms >= 4 and preedit) then break end
        if c._end == #raw then
          if not preedit and c.preedit and c.preedit ~= "" then
            preedit = c.preedit
          end
          if not first_sentence and c.type == "sentence" then
            first_sentence = c
          end
          if #forms < 4 and (c.type ~= "user_phrase" or words.native_visible(schema.schema_id, raw, c.text)) then
            add(c.text)
          end
        elseif #forms == 0 and c._end > best_partial_end and c._end < #raw and
            (c.type ~= "user_phrase" or words.native_visible(schema.schema_id, raw:sub(1, c._end), c.text)) then
          best_partial, best_partial_end = c.text, c._end
        end
      end
      if #forms == 0 and best_partial then
        add(best_partial .. raw:sub(best_partial_end + 1))
      end
    end
  end
  if pinned_count == 0 and first_sentence and
      ctx:get_option("finput_rerank") and zh_lm.decode_span then
    local decoded = zh_lm.decode_span(env, raw, first_sentence, true, left_context, 4)
    if decoded and #decoded > 0 then
      local merged, merged_seen = {}, {}
      local function push(t)
        if t and t ~= "" and not merged_seen[t] and #merged < 4 then
          merged_seen[t] = true
          merged[#merged + 1] = t
        end
      end
      for _, t in ipairs(decoded) do push(t) end
      for _, t in ipairs(forms) do push(t) end
      forms = merged
    end
  end
  if preedit then
    cache_pinyin_preedit(env, raw, preedit)
  else
    preedit = raw
  end
  if #forms == 0 then forms[1] = raw end
  return forms, preedit
end
M.convert_zh_segment = convert_zh_segment

function M.mixed_forms(input, env, baseline)
  local schema = env.engine.schema
  local ctx = env.engine.context
  local simplified = baseline or ctx:get_option("simplification")
  local s2t = not simplified and words.opencc_s2t() or nil
  local seen, matched_mixed, lowered_results = {}, {}, {}
  local function add_entry(text, kind, comment)
    if not text or text == "" or text == input then return end
    if s2t then text = words.convert_opencc(s2t, text) end
    if seen[text] then return end
    seen[text] = true
    local is_mixed = input:find("[a-z]") ~= nil and text:find("[\128-\255]") ~= nil
    if is_mixed then
      for run in input:gmatch("[A-Z]+") do
        if not text:find(run, 1, true) then
          is_mixed = false
          break
        end
      end
    end
    local target = is_mixed and matched_mixed or lowered_results
    target[#target + 1] = {text = text, kind = kind, comment = comment or ""}
  end
  if baseline then
    words.configured(schema, input, function(text) add_entry(text, "finput_alphabet", words.marker) end)
  else
    words.configured(schema, input, function(text) add_entry(text, "finput_alphabet", words.marker) end)
    words.lookup_learned(schema, input, function(text)
      add_entry(text, "finput_alphabet", words.marker)
    end, ctx:get_property("finput_application"))
    local pair = words.temporary(ctx, input)
    if pair then add_entry(pair, "finput_alphabet", words.marker) end
  end
  local lower = input:lower()
  if lower:match("^[a-z']+$") then
    local faded = false
    if baseline then
      words.configured(schema, lower, function(text) add_entry(text, "finput_alphabet", "") end)
    else
      faded = words.lookup(schema, lower, function(text) add_entry(text, "finput_alphabet", "") end)
    end
    if env.dictionary == nil then
      env.dictionary = Component.Translator(env.engine, "", "script_translator@translator") or false
    end
    if env.dictionary then
      local piece = Segment(0, #lower)
      piece.tags = Set({"abc"})
      local stream = ((baseline or faded) and words.ensure_base(env) or env.dictionary):query(lower, piece)
      if stream then
        local scanned = 0
        for c in stream:iter() do
          scanned = scanned + 1
          if scanned > 20 then break end
          if c._end == #lower and c.type ~= "sentence" and
              (c.type ~= "user_phrase" or words.native_visible(schema.schema_id, lower, c.text)) then
            add_entry(c.text, c.type, "")
          end
        end
      end
    end
  end
  local segments = M.segment(input)
  local preedit_map
  if segments then
    preedit_map = {}
    local function lookup_mixed_zh_span(span_raw, explicit_only)
      local forms, span_seen = {}, {}
      local function add(text)
        if not text or text == "" or text == span_raw or span_seen[text] or #forms >= 4 then return end
        if not text:find("[\128-\255]") then return end
        span_seen[text] = true
        forms[#forms + 1] = text
      end
      words.configured(schema, span_raw, add)
      if not baseline then
        words.lookup_learned(schema, span_raw, function(text, segmented)
          if not explicit_only or segmented then add(text) end
        end, ctx:get_property("finput_application"))
        if not explicit_only then
          local pair = words.temporary(ctx, span_raw)
          if pair then add(pair) end
        end
      end
      return #forms > 0 and forms or nil
    end
    local base_ctx = ""
    if ctx:get_option("finput_rerank") then
      local raw_ctx = ctx:get_property("finput_surrounding_context") or ""
      if raw_ctx ~= "" and raw_ctx ~= "\1" then
        env.mixed_opencc = env.mixed_opencc or words.opencc_t2s()
        base_ctx = words.to_simplified(env.mixed_opencc, raw_ctx):gsub("[A-Za-z]+", "某")
      end
    end
    local function eval_zh(segs)
      local seg_forms = {}
      local running_ctx = base_ctx
      for i, seg in ipairs(segs) do
        if seg.kind == "matched" then
          seg_forms[i] = seg.forms
          if seg.forms[1] then
            running_ctx = running_ctx .. seg.forms[1]:gsub("[A-Za-z]+", "某")
          end
        elseif seg.kind == "en" then
          seg_forms[i] = {seg.display or seg.raw}
          running_ctx = running_ctx .. "某"
        else
          local forms, pre = convert_zh_segment(seg.raw, env, baseline, running_ctx)
          seg_forms[i] = forms
          if pre and preedit_map[seg.raw] == nil then preedit_map[seg.raw] = pre end
          if forms[1] then running_ctx = running_ctx .. forms[1] end
        end
      end
      return seg_forms
    end
    local resolved = mixed.resolve_spans(segments, "zh", lookup_mixed_zh_span, M.pinyin_splits)
    local combined
    if resolved then
      local matched_combined = mixed.combine_forms(eval_zh(resolved), 6)
      local fallback_combined = mixed.combine_forms(eval_zh(segments), 6)
      combined = mixed.merge_with_fallback(matched_combined, fallback_combined, 6)
    else
      combined = mixed.combine_forms(eval_zh(segments), 6)
    end
    for _, text in ipairs(combined) do
      add_entry(text, "finput_alphabet", "")
    end
  end
  local preedit = segments and not baseline and M.display_preedit(env, segments, preedit_map) or nil
  return matched_mixed, lowered_results, preedit, segments
end

local function is_protected_user_word(first, input_len)
  if not first or first.start ~= 0 or first._end ~= input_len then return false end
  local g = first:get_genuine() or first
  local kind = g.type
  return kind == "finput_word" or kind == "user_phrase" or
      kind:sub(1, 16) == "finput_initials:" or
      kind:sub(1, 15) == "finput_reading:" or
      kind:sub(1, 27) == "finput_configured_initials:" or
      first.comment == "finput_user_word"
end

function M.promote_lowercase(env, input, head)
  local ctx = env.engine.context
  if not ctx:get_option("finput_english_mixed") or
      not ctx:get_option("finput_rerank") or ctx:get_option("ascii_mode") or
      input:find("[A-Z]") or ctx:get_property("finput_segment_layout") ~= "" then return nil end
  local segments = M.segment(input)
  if not segments then return nil end
  local lm = zh_lm.get_lm and zh_lm.get_lm()
  if not lm or not lm.ready() then return nil end
  if head[1] and is_protected_user_word(head[1], #input) then
    return nil
  end

  -- Only compare against a native or correction candidate that consumes the
  -- entire input. When an embedded word contains letters that cannot begin a
  -- pinyin syllable (e.g. "i", "u", "v" in "windows" or "iphone"), Rime's
  -- leading candidate is either missing or truncated to an earlier prefix, and
  -- comparing its shorter log-likelihood sum against a full sentence unfairly
  -- favors the truncated prefix.
  local baseline
  for _, c in ipairs(head) do
    if c.start == 0 and c._end == #input then
      if is_protected_user_word(c, #input) then return nil end
      baseline = c
      break
    end
  end

  local text = baseline and baseline.text or nil
  local candidates, seen = {}, {}
  local function add_candidate(candidate_text)
    if candidate_text and candidate_text ~= "" and candidate_text ~= text and
        not seen[candidate_text] then
      seen[candidate_text] = true
      candidates[#candidates + 1] = candidate_text
    end
  end

  -- Re-render the full-coverage native choice when its preedit has an exact,
  -- one-to-one alignment with the raw syllables. This preserves context-sensitive
  -- Chinese choices made by the full-sentence decoder around the replaced English word.
  if baseline then
    local units, plain = {}, input:gsub("'", "")
    for unit in ((baseline.preedit or ""):gmatch("[a-z]+")) do units[#units + 1] = unit end
    if #units > 0 and #units == (utf8.len(text) or 0) then
      local starts, ends, offset = {}, {}, 0
      for i, unit in ipairs(units) do
        starts[offset + 1], ends[offset + #unit] = i, i
        offset = offset + #unit
      end
      if offset == #plain then
        local aligned_segments = M.segment(plain)
        local replacements, byte, aligned = {}, 0, true
        if aligned_segments then
          for _, split in ipairs(aligned_segments) do
            if split.kind == "en" then
              local first_unit, last_unit = starts[byte + 1], ends[byte + #split.raw]
              if not first_unit or not last_unit then
                aligned = false
                break
              end
              replacements[#replacements + 1] = {
                first = first_unit, last = last_unit, text = split.display or split.raw,
              }
            end
            byte = byte + #split.raw
          end
        else
          aligned = false
        end
        if aligned then
          local parts, at, rep = {}, 1, 1
          while at <= #units do
            local item = replacements[rep]
            if item and item.first == at then
              parts[#parts + 1] = item.text
              at, rep = item.last + 1, rep + 1
            else
              parts[#parts + 1] = text:sub(utf8.offset(text, at),
                  (utf8.offset(text, at + 1) or (#text + 1)) - 1)
              at = at + 1
            end
          end
          add_candidate(table.concat(parts))
        end
      end
    end
  end

  -- Also compare the span-composed form. The native sentence's abbreviated
  -- pinyin can make its textual substitution impossible, while this form can
  -- still preserve the correct Chinese context around several English words.
  local matched, _, preedit = M.mixed_forms(input, env)
  if matched then
    for i = 1, math.min(3, #matched) do add_candidate(matched[i].text) end
  end
  if #candidates == 0 then return nil end

  env.mixed_opencc = env.mixed_opencc or words.opencc_t2s()
  local function normalize(s)
    local normalized = words.to_simplified(env.mixed_opencc, s):gsub("[A-Za-z]+", "某")
    return normalized
  end
  local context_text = ctx:get_property("finput_surrounding_context") or ""
  if context_text == "\1" then context_text = "" end
  local best
  if baseline then
    local models, texts = {normalize(text)}, {text}
    for _, candidate_text in ipairs(candidates) do
      models[#models + 1] = normalize(candidate_text)
      texts[#texts + 1] = candidate_text
    end
    local scores = lm.score(normalize(context_text), models)
    if not scores or #scores ~= #models then return nil end
    -- lm.score returns a per-character mean; compare whole-sentence likelihoods.
    local best_total = scores[1] * (utf8.len(models[1]) or 0)
    for i = 2, #models do
      local total = scores[i] * (utf8.len(models[i]) or 0)
      if total > best_total then best, best_total = texts[i], total end
    end
  elseif #candidates == 1 then
    best = candidates[1]
  else
    local models = {}
    for i, candidate_text in ipairs(candidates) do
      models[i] = normalize(candidate_text)
    end
    local scores = lm.score(normalize(context_text), models)
    if scores and #scores == #models then
      local best_total = -math.huge
      for i = 1, #models do
        local total = scores[i] * (utf8.len(models[i]) or 0)
        if total > best_total then best, best_total = candidates[i], total end
      end
    else
      best = candidates[1]
    end
  end
  return best and {text = best, preedit = preedit or M.display_preedit(env, segments)} or nil
end

function M.is_learnable_commit(input, text, kind)
  if not input or not text or text == "" then return false end
  if input:find("[A-Z]") then
    if not (kind == "finput_alphabet" or kind == "finput_word" or
        kind == "phrase" or kind == "user_phrase") or text:find("[%c%s]") then
      return false
    end
  elseif text:find("[%c%s%p]") then
    return false
  end
  -- Reject auto-generated mixed candidates ending in an unmatched raw lowercase
  -- tail (e.g. woshiFNSTdepanj -> 我是FNST的潘j), while preserving intentional
  -- raw-Enter literal tails assembled by the user (e.g. pan + Enter -> 潘lulu).
  local tail_lower = kind == "finput_alphabet" and text:match("[a-z]+$")
  if tail_lower then
    local segs = M.segment(input)
    local last_seg = segs and segs[#segs]
    local rendered = last_seg and (last_seg.display or last_seg.raw)
    if not (last_seg and last_seg.kind == "en" and rendered and
        rendered:lower():sub(-#tail_lower) == tail_lower) then
      return false
    end
  end
  return true
end

M.alphabet_prop = "finput_zh_alphabet"

function M.is_alphabet_active(ctx)
  local input = ctx and ctx.input
  return input ~= nil and input ~= "" and ctx:get_property(M.alphabet_prop) == input
end

function M.clear_alphabet(ctx)
  if ctx then ctx:set_property(M.alphabet_prop, "") end
end

function M.sync_alphabet_on_update(ctx)
  local active = ctx:get_property(M.alphabet_prop)
  if active ~= "" and (active ~= ctx.input or ctx:get_option("ascii_mode")) then
    ctx:set_property(M.alphabet_prop, "")
  end
end

-- Chinese Ctrl+K on a plain composition: switch the whole reading between the
-- converted candidates and the letters exactly as typed.
function M.toggle_alphabet(env)
  local ctx = env.engine.context
  local input = ctx.input
  if not ctx:is_composing() or input == "" or not input:match("^[A-Za-z']+$") then return false end
  local seg = ctx.composition:back()
  if not seg or seg.start ~= 0 or seg._end ~= #input then return false end
  local active = ctx:get_property(M.alphabet_prop) == input
  ctx:set_property(M.alphabet_prop, active and "" or input)
  ctx:refresh_non_confirmed_composition()
  seg = ctx.composition:back()
  if not seg then return true end
  if active then
    seg.selected_index = 0
    return true
  end
  local fallback
  for index = 0, 99 do
    local candidate = seg:get_candidate_at(index)
    if not candidate then break end
    if candidate.text == input then
      local genuine = candidate:get_genuine() or candidate
      if genuine.type == "finput_alphabet" then
        seg.selected_index = index
        return true
      end
      if not fallback then fallback = index end
    end
  end
  if fallback then seg.selected_index = fallback end
  return true
end

function M.alphabet_candidate(ctx, seg)
  local input = ctx.input
  if seg and not seg:has_tag("finput_raw") and input ~= "" and seg.start == 0 and seg._end == #input and
      ctx:get_property("finput_segment_layout") == "" and
      ctx:get_property(M.alphabet_prop) == input then
    local typed = Candidate("finput_alphabet", 0, #input, input, "")
    typed.preedit = input
    return typed
  end
end

local translator = {}

function translator.func(input, seg, env)
  if not seg:has_tag("abc") or not input:find("[A-Z]") then return end
  local matched_mixed, lowered_results, mixed_preedit = M.mixed_forms(input, env)
  local quality = 10000
  local function emit_entry(text, kind, comment)
    local cand = Candidate(kind, seg.start, seg._end, text, comment or "")
    cand.preedit = mixed_preedit or input
    cand.quality = quality
    quality = quality - 1
    yield(cand)
  end
  for _, entry in ipairs(matched_mixed) do emit_entry(entry.text, entry.kind, entry.comment) end
  emit_entry(input, "finput_alphabet", "")
  for _, entry in ipairs(lowered_results) do emit_entry(entry.text, entry.kind, entry.comment) end
end

M.translator = translator
return M
