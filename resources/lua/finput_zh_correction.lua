local context = require("finput_context")
local lexicon = require("finput_en_lexicon")
local index = require("finput_zh_index")
local words = require("finput_words")
local mark_model = require("finput_model_mark")
local typo = require("finput_typo")
local get_lm = require("finput_zh_lm").get_lm
local filter = {}

local neighbors = typo.neighbors
local alphabet = typo.alphabet

-- Canonical Mandarin syllables in finput_zh (with ü normalized to v).
-- Used to pre-filter local-window sentence edits before invoking Rime's full
-- script_translator, since corrected_sentence only accepts strict full-syllable parses.
local valid_syllables = context.valid_pinyin_syllables

-- Check whether a short trailing remainder could simply be an unfinished
-- pinyin syllable (e.g. "ch" in "caiwuhech") rather than a typo.
local function is_pinyin_prefix(tail)
  if #tail == 1 then
    return tail:match("^[a-hj-tw-z]$") ~= nil
  end
  if #tail == 2 then
    return tail == "zh" or tail == "ch" or tail == "sh" or
        tail == "ai" or tail == "ao" or tail == "an" or
        tail == "ei" or tail == "en" or tail == "er" or tail == "ou" or
        tail:match("^[bpmfdtnlgkhjqxzcsryw][aeiouv]$") ~= nil
  end
  return false
end

-- Single-syllable edits for inputs already parsed into valid syllables.
-- Pre-filters against the zero-GC native index to avoid allocating/sorting
-- hundreds of non-existent edits while keeping exact prefix-budget and cost order.
local function syllable_variants(units, original_prefix)
  local labels, edits = {}, {}
  for i, unit in ipairs(units) do labels[i] = unit.label end
  local n = #units
  for i = n, 1, -1 do
    local label = labels[i]
    local by_syllable = {}
    local pre_flat = i > 1 and table.concat(labels, "", 1, i - 1) or ""
    local post_flat = i < n and table.concat(labels, "", i + 1, n) or ""
    local fixed_prefix = #pre_flat >= 4
    local function add(replacement, cost)
      if replacement == "" or replacement == label or by_syllable[replacement] or
          not valid_syllables[replacement] then return end
      by_syllable[replacement] = true
      local flat = pre_flat .. replacement .. post_flat
      local entries
      if fixed_prefix then
        entries = index.find_exact(flat, nil, 3)
        if not entries then return end
      else
        local p = flat:sub(1, 4)
        if p == original_prefix then
          entries = index.find_exact(flat, nil, 3)
          if not entries then return end
        elseif not index.has_prefix(p) then
          return
        end
      end
      labels[i] = replacement
      local parts = {}
      for j, part in ipairs(labels) do
        if j > 1 and (units[j].raw:sub(1, 1) == "'" or part:match("^[aeo]")) then
          parts[#parts + 1] = "'"
        end
        parts[#parts + 1] = part
      end
      edits[#edits + 1] = {flat=flat, syllables=table.concat(labels, " "),
                          code=table.concat(parts), cost=cost, order=#edits + 1}
    end
    for pos = #label - 1, 1, -1 do
      add(label:sub(1, pos - 1) .. label:sub(pos + 1, pos + 1) ..
          label:sub(pos, pos) .. label:sub(pos + 2), 0.25)
    end
    for pos = #label, 1, -1 do
      local ch = label:sub(pos, pos)
      local before, after = label:sub(1, pos - 1), label:sub(pos + 1)
      local del_cost = (pos > 1 and ch == label:sub(pos - 1, pos - 1)) and 0.15 or 0.35
      add(before .. after, del_cost)
      for _, item in ipairs(neighbors[ch] or {}) do add(before .. item.key .. after, item.cost) end
    end
    if #label < 6 then
      for pos = #label, 0, -1 do
        local before, after = label:sub(1, pos), label:sub(pos + 1)
        for j = 1, #alphabet do add(before .. alphabet:sub(j, j) .. after, 0.65) end
      end
    end
    labels[i] = label
  end
  table.sort(edits, function(a, b)
    if a.cost ~= b.cost then return a.cost < b.cost end
    return a.order < b.order
  end)
  return edits
end

-- Raw-string single edits catch invalid syllables, key bounce, cross-syllable
-- swaps, and internal missing keys that Rime leaves uncovered or abbreviated.
local function raw_variants(raw, allow_insert, accept, focus)
  return typo.raw_variants(raw, {
    window_start = focus and focus - 1,
    window_end = focus and focus + 2,
    min_len = 4,
    insert_chars = allow_insert and "aeiougnh" or nil,
    accept = accept,
  })
end

local function code_from_syllables(syllables)
  local parts, i = {}, 0
  for part in syllables:gmatch("[a-z]+") do
    i = i + 1
    if i > 1 and part:match("^[aeo]") then parts[#parts + 1] = "'" end
    parts[#parts + 1] = part
  end
  return table.concat(parts)
end

local function score_and_pick(env, ctx, head, texts, rows, lm, margin)
  if #texts <= 1 then return end
  local prefix = context.get(env.committed, ctx)
  local scores = lm.score(prefix, texts)
  if not scores or #scores ~= #texts then return end
  local best, threshold = nil, scores[1] + margin
  for i = 2, #scores do
    local score = scores[i] - rows[i].cost
    if score > threshold then best, threshold = rows[i], score end
  end
  if best then
    local candidate = Candidate(words.correction, 0, #ctx.input, best.text, words.correction .. ":" .. best.code)
    candidate.preedit = head.preedit
    -- Require a clear per-character lead after edit cost. Only raw edits
    -- carry a kind: syllable completions may simply be unfinished typing.
    local gain = threshold - scores[1]
    local promote = (best.kind == "swap" and gain >= 1.25) or
        (best.kind == "insert" and gain >= 2.0)
    return mark_model(candidate), promote
  end
end

local function correction_choices(converter, schema, ctx, units, text, seen, limit)
  local simplified = ctx:get_option("simplification")
  local normal = words.to_simplified(converter, text)
  local original_prefix = ctx.input:gsub("'", ""):sub(1, 4)
  local allowed_prefixes, other_prefixes = {[original_prefix] = true}, 0
  local texts, rows, scored = {normal}, {}, {[normal]=true}
  -- Keep work bounded on a keypress, with a separate allowance for edits
  -- that leave the index's four-letter prefix intact.
  for _, edit in ipairs(syllable_variants(units, original_prefix)) do
    local prefix = edit.flat:sub(1, 4)
    local allowed = allowed_prefixes[prefix]
    if allowed == nil then
      if other_prefixes < 4 and index.has_prefix(prefix) then
        allowed = true
        other_prefixes = other_prefixes + 1
      else
        allowed = false
      end
      allowed_prefixes[prefix] = allowed
    end
    if allowed then
      local entries = index.find_exact(edit.flat, edit.syllables, 3)
      if entries then
        for k = 1, #entries, 2 do
          local normalized = entries[k + 1]
          local text = simplified and normalized or words.convert_opencc(words.opencc_s2t(), normalized)
          if not seen[text] and not scored[normalized] and words.native_visible(schema, edit.code, text) then
            scored[normalized] = true
            texts[#texts + 1] = normalized
            rows[#texts] = {text=text, code=edit.code, cost=edit.cost}
            if #texts == limit then break end
          end
        end
        if #texts == limit then break end
      end
    end
  end
  return texts, rows
end

local function corrected(env, ctx, units, head, seen, lm, margin)
  local texts, rows = correction_choices(env.opencc, env.engine.schema.schema_id, ctx, units, head.text, seen, 7)
  return score_and_pick(env, ctx, head, texts, rows, lm, margin)
end

-- A long run of initials does not qualify for whole-sentence spelling
-- repair. On Tab only, compare one edit to a fully spelled opening word
-- with the same few following characters for every alternative.
local function opening(ctx, units, text, following)
  local lm = get_lm()
  if not lm or not lm.ready() then return end
  local converter = words.opencc_t2s()
  -- Tab runs once per composition. Allow a wider shortlist than the
  -- per-key filter so homophones of cheap edits don't crowd out insertions.
  local texts, rows = correction_choices(converter, "finput_zh", ctx, units, text, {}, 16)
  if #texts < 2 then return end
  local tail = words.to_simplified(converter, following)
  for i, word in ipairs(texts) do texts[i] = word .. tail end
  local scores = lm.score("", texts)
  if not scores or #scores ~= #texts then return end
  local best, gain = nil, 1.5
  for i = 2, #texts do
    local delta = (scores[i] - scores[1]) * utf8.len(texts[i]) - rows[i].cost * #units
    if delta > gain then best, gain = rows[i], delta end
  end
  return best
end

local function corrected_raw(env, ctx, input, head, seen, lm, partial_cover, extra_margin, focus)
  local raw_flat = input:gsub("'", "")
  local min_input = partial_cover and 4 or 5
  if #raw_flat < min_input or #raw_flat > 24 then return end
  local simplified = ctx:get_option("simplification")
  local normal = words.to_simplified(env, head.text)
  local schema = env.engine.schema.schema_id
  local original_prefix = raw_flat:sub(1, 4)
  local allowed_prefixes, other_prefixes = {[original_prefix] = true}, 0
  local texts, rows, scored = {normal}, {}, {[normal]=true}
  local cached_exact = {}
  local function accept_raw(flat)
    local p = flat:sub(1, 4)
    if p == original_prefix then
      local entries = index.find_exact(flat, nil, 3)
      if entries then cached_exact[flat] = entries; return true end
      return false
    end
    return index.has_prefix(p)
  end
  for _, edit in ipairs(raw_variants(raw_flat, partial_cover or #raw_flat >= 6, accept_raw, focus)) do
    local prefix = edit.flat:sub(1, 4)
    local allowed = allowed_prefixes[prefix]
    if allowed == nil then
      if other_prefixes < 5 and index.has_prefix(prefix) then
        allowed = true
        other_prefixes = other_prefixes + 1
      else
        allowed = false
      end
      allowed_prefixes[prefix] = allowed
    end
    if allowed then
      local entries = cached_exact[edit.flat] or index.find_exact(edit.flat, nil, 3)
      if entries then
        for k = 1, #entries, 2 do
          local syllables = entries[k]
          local normalized = entries[k + 1]
          local code = code_from_syllables(syllables)
          local text = simplified and normalized or words.convert_opencc(words.opencc_s2t(), normalized)
          if not seen[text] and not scored[normalized] and words.native_visible(schema, code, text) then
            scored[normalized] = true
            texts[#texts + 1] = normalized
            rows[#texts] = {text=text, code=code, cost=edit.cost, kind=edit.kind}
            if #texts == 7 then break end
          end
        end
        if #texts == 7 then break end
      end
    end
  end
  if #texts == 1 then return end
  if partial_cover then
    local prefix = context.get(env.committed, ctx)
    local cand_texts = {}
    for i = 2, #texts do cand_texts[#cand_texts + 1] = texts[i] end
    local scores = lm.score(prefix, cand_texts)
    if not scores or #scores ~= #cand_texts then return end
    local best, best_score = nil, -math.huge
    for i = 1, #scores do
      local score = scores[i] - rows[i + 1].cost
      if score > best_score then best, best_score = rows[i + 1], score end
    end
    if best then
      local candidate = Candidate(words.correction, 0, #ctx.input, best.text, words.correction .. ":" .. best.code)
      candidate.preedit = head.preedit
      return mark_model(candidate), best.kind == "swap" and #input >= 8
    end
    return
  end
  return score_and_pick(env, ctx, head, texts, rows, lm, 0.5 + (extra_margin or 0))
end

-- Return the flat input position of a likely deliberate abbreviation.
-- Keep raw correction around the initials, including swaps at either edge.
local function abbreviation_focus(reader, sentence, units, reading)
  if not units or #units ~= #reading then return false end
  local first, last
  for i, unit in ipairs(units) do
    if unit.label ~= reading[i] then
      if last or #unit.label ~= 1 or unit.label ~= reading[i]:sub(1, 1) then return false end
      if first then last = i else first = i end
    end
  end
  if not first then return false end
  local focus = 1
  for i = 1, first - 1 do focus = focus + #units[i].label end
  if not last and first < #units and not units[first + 1].label:match("^[aeo]") then return focus end
  if not last or last ~= first + 1 or last == #units then return false end
  -- Two consonants followed by a complete syllable can straddle a word
  -- boundary. Keep the full repair path for possible nasal finals and
  -- vowel splits unless both initials are backed by a dictionary word.
  if not units[last].label:match("^[ng]$") and
      not units[last + 1].label:match("^[aeo]") then return focus end
  local start = 1
  for _, word in ipairs(sentence.entrys) do
    local size = #reader:decode(word.code)
    if start >= first then return start == first and size == 2 and focus end
    start = start + size
  end
  return false
end

-- Local-window sentence repair for partial coverage or an internal typo.
local function corrected_sentence(env, ctx, input, head, seen, lm, focus_pos, partial_cover)
  local raw_flat = input:gsub("'", "")
  local n = #raw_flat
  local min_len = partial_cover and 6 or 10
  local raw_bp
  if focus_pos then
    raw_bp = focus_pos
    if n < min_len or n > 36 or raw_bp <= 0 or raw_bp >= n then return end
  else
    local bp = head._end
    if n < min_len or n > 36 or bp <= 0 or bp >= #input then return end
    if partial_cover then
      local tail = input:sub(bp + 1):gsub("'", "")
      if #tail == 0 or (#tail <= 2 and is_pinyin_prefix(tail)) then return end
    end
    raw_bp = #input:sub(1, bp):gsub("'", "")
  end
  local w1 = math.max(1, raw_bp - 1)
  local w2 = math.min(n, raw_bp + 3)
  -- Swaps at pos == w2 can also touch w2 + 1, so the untouched suffix starts at w2 + 2.
  local s_start = math.min(n + 1, w2 + 2)
  local s_end = s_start - 1

  -- Precompute strict-pinyin segmentability outside the local edit window.
  -- If either side has another unsegmentable/unfinished fragment, no single
  -- edit inside [w1, w2] can produce a strict full-syllable sentence.
  local suffix_ok = {[n + 1] = true}
  for i = n, s_start, -1 do
    local max_l = math.min(6, n - i + 1)
    for l = 1, max_l do
      if suffix_ok[i + l] and valid_syllables[raw_flat:sub(i, i + l - 1)] then
        suffix_ok[i] = true
        break
      end
    end
  end
  local has_suffix = false
  for k = s_start, math.min(n + 1, s_end + 6) do
    if suffix_ok[k] then has_suffix = true; break end
  end
  if not has_suffix then return end

  local prefix_ok = {[0] = true}
  for i = 1, w1 - 1 do
    local max_l = math.min(6, i)
    for l = 1, max_l do
      if prefix_ok[i - l] and valid_syllables[raw_flat:sub(i - l + 1, i)] then
        prefix_ok[i] = true
        break
      end
    end
  end
  local has_prefix = false
  for q = math.max(0, w1 - 6), w1 - 1 do
    if prefix_ok[q] then has_prefix = true; break end
  end
  if not has_prefix then return end

  local function accept_strict_pinyin(flat)
    local m = #flat
    local delta = m - n
    local dp = {}
    for i = math.max(0, w1 - 6), w1 - 1 do
      if prefix_ok[i] then dp[i] = true end
    end
    local check_from = math.max(w1 - 1, s_end + delta)
    if check_from == w1 - 1 and dp[w1 - 1] and suffix_ok[w1 - delta] then
      return true
    end
    local stop = math.min(m, s_end + delta + 5)
    for j = w1, stop do
      local max_l = math.min(6, j)
      for l = 1, max_l do
        if dp[j - l] and valid_syllables[flat:sub(j - l + 1, j)] then
          dp[j] = true
          break
        end
      end
      if dp[j] and j >= check_from and suffix_ok[j + 1 - delta] then
        return true
      end
    end
    return false
  end

  local edits = typo.raw_variants(raw_flat, {
    min_len = min_len,
    window_start = w1,
    window_end = w2,
    insert_chars = "aeiougnh",
    accept = accept_strict_pinyin,
    max_results = 20,
  })
  if #edits == 0 then return end
  env.base = env.base or Component.Translator(env.engine, "finput_nbest", "script_translator")
  env.reader = env.reader or Memory(env.engine, env.engine.schema, "finput_base")
  if not env.base then return end

  -- Lock untouched full-syllable words separated from [w1, s_end] by at least
  -- one max syllable length (6 bytes) so Rime only decodes the local slice.
  local slice_start, slice_end = 1, n
  local left_norm, right_norm = "", ""
  local left_syls, right_syls = {}, {}
  if not partial_cover then
    local genuine = head:get_genuine() or head
    local sentence = genuine and genuine:to_sentence()
    if sentence and env.reader then
      local reading = env.reader:decode(sentence.entry.code)
      local pre = (genuine.preedit or ""):gsub("ü", "v")
      local pre_units = {}
      for label in pre:gmatch("[a-z]+") do pre_units[#pre_units + 1] = label end
      if #pre_units == #reading and table.concat(pre_units) == raw_flat then
        local w_info, syl_idx, byte_pos = {}, 1, 1
        local aligned = true
        for _, word in ipairs(sentence.entrys) do
          local wcode = env.reader:decode(word.code)
          local wlen = #wcode
          if wlen == 0 or syl_idx + wlen - 1 > #reading then
            aligned = false
            break
          end
          local b_start, all_full = byte_pos, true
          for k = syl_idx, syl_idx + wlen - 1 do
            if pre_units[k] ~= reading[k] then all_full = false end
            byte_pos = byte_pos + #pre_units[k]
          end
          w_info[#w_info + 1] = {
            b_start = b_start,
            b_end = byte_pos - 1,
            all_full = all_full,
            norm = words.to_simplified(env, word.text),
            syl_start = syl_idx,
            syl_end = syl_idx + wlen - 1,
          }
          syl_idx = syl_idx + wlen
        end
        if aligned and syl_idx == #reading + 1 and #w_info >= 2 then
          local L, R = 1, #w_info
          while L < R and w_info[L].all_full and w_info[L].b_end <= w1 - 7 do
            L = L + 1
          end
          while R > L and w_info[R].all_full and w_info[R].b_start >= s_end + 7 do
            R = R - 1
          end
          if L > 1 or R < #w_info then
            slice_start = w_info[L].b_start
            slice_end = w_info[R].b_end
            local l_parts, r_parts = {}, {}
            for i = 1, L - 1 do
              l_parts[#l_parts + 1] = w_info[i].norm
              for k = w_info[i].syl_start, w_info[i].syl_end do
                left_syls[#left_syls + 1] = reading[k]
              end
            end
            for i = R + 1, #w_info do
              r_parts[#r_parts + 1] = w_info[i].norm
              for k = w_info[i].syl_start, w_info[i].syl_end do
                right_syls[#right_syls + 1] = reading[k]
              end
            end
            left_norm = table.concat(l_parts)
            right_norm = table.concat(r_parts)
          end
        end
      end
    end
  end

  local simplified = ctx:get_option("simplification")
  local normal = words.to_simplified(env, head.text)
  local schema = env.engine.schema.schema_id
  local texts = partial_cover and {} or {normal}
  local rows, scored = {}, {[normal] = not partial_cover or nil}
  local tried = 0
  local sliced = slice_start > 1 or slice_end < n
  for _, edit in ipairs(edits) do
    tried = tried + 1
    local delta = #edit.flat - n
    local query_flat = sliced and edit.flat:sub(slice_start, slice_end + delta) or edit.flat
    local seg = Segment(0, #query_flat)
    seg.tags = Set({"abc"})
    local stream = env.base:query(query_flat, seg)
    if stream then
      for cand in stream:iter() do
        if cand._end == #query_flat then
          local item = cand:to_sentence() or cand:to_phrase()
          local reading = item and env.reader and env.reader:decode(item.entry.code)
          if reading and #reading > 0 and table.concat(reading):gsub("ü", "v") == query_flat then
            local normalized = sliced and (left_norm .. cand.text .. right_norm) or cand.text
            local text = simplified and normalized or words.convert_opencc(words.opencc_s2t(), normalized)
            local all_syls
            if sliced then
              local merged = {}
              for _, s in ipairs(left_syls) do merged[#merged + 1] = s end
              for _, s in ipairs(reading) do merged[#merged + 1] = s end
              for _, s in ipairs(right_syls) do merged[#merged + 1] = s end
              all_syls = table.concat(merged, " ")
            else
              all_syls = table.concat(reading, " ")
            end
            local code = code_from_syllables(all_syls)
            if not seen[text] and not scored[normalized] and words.native_visible(schema, code, text) then
              scored[normalized] = true
              texts[#texts + 1] = normalized
              rows[#texts] = {text = text, code = code, cost = edit.cost, kind = edit.kind}
            end
          end
        end
        break
      end
    end
    if #texts >= (partial_cover and 4 or 5) or tried >= 20 then break end
  end
  if partial_cover then
    if #texts == 0 then return end
    local prefix = context.get(env.committed, ctx)
    local scores = lm.score(prefix, texts)
    if not scores or #scores ~= #texts then return end
    local best, best_score = nil, -math.huge
    for i = 1, #scores do
      local score = scores[i] - rows[i].cost
      if score > best_score then best, best_score = rows[i], score end
    end
    if best then
      local candidate = Candidate(words.correction, 0, #ctx.input, best.text, words.correction .. ":" .. best.code)
      candidate.preedit = head.preedit
      return mark_model(candidate), best.kind == "swap" and #input >= 8
    end
    return
  end
  return score_and_pick(env, ctx, head, texts, rows, lm, 0.8)
end

function filter.init(env)
  env.opencc = words.opencc_t2s()
  env.committed = context.init(env.engine.context, function(text)
    return words.to_simplified(env, text)
  end)
end

function filter.fini(env)
  context.fini(env.committed)
  if env.reader then env.reader:disconnect() end
end

local function stock_sentence(env, input, segment, candidate)
  local genuine = candidate:get_genuine() or candidate
  if genuine.type == "sentence" and genuine:to_sentence() then return genuine, false end
  if genuine.type ~= "sentence" and genuine.type ~= "finput_word" and genuine.type ~= "user_phrase" then return end
  local synthetic = genuine.type == "sentence"

  local function normalize(text) return words.to_simplified(env, text) end
  local schema = env.engine.schema
  if words.configured_words(schema, input, normalize)[normalize(candidate.text)] then return end

  -- A previous selection or an LM-synthesized N-best sentence can hide the
  -- stock Rime Sentence. Recover the stock reading while still scoring the
  -- visible first choice.
  env.base = env.base or Component.Translator(env.engine, "finput_nbest", "script_translator")
  local stream = env.base and env.base:query(input, segment)
  if stream then
    for original in stream:iter() do
      if original.type == "sentence" and original._end == #input then return original, synthetic end
      break
    end
  end
end

local function classify(env, input, segment, candidate)
  if candidate.start ~= 0 then return "clean" end
  if candidate._end ~= #input then return "partial" end
  local genuine, synthetic = stock_sentence(env, input, segment, candidate)
  if not genuine then return "clean" end
  local sentence = genuine:to_sentence()
  if not sentence then return "clean" end
  local units = context.parse_pinyin_syllables(input, genuine.preedit, 2, 20)
  env.reader = env.reader or Memory(env.engine, env.engine.schema, "finput_base")
  local reading = env.reader:decode(sentence.entry.code)
  -- Keep exact typo lookup, including its usual margin, but skip the
  -- expensive edit-and-rescore pass for an aligned abbreviation.
  local focus = #input >= 10 and abbreviation_focus(env.reader, sentence, units, reading)
  if focus then return "abbrev_word", focus, synthetic end
  if units and #units <= 6 and #reading == #units then
    local all_full = true
    local first_short_idx, has_full_after, ab_pos = nil, false, nil
    local offset = 0
    for i, unit in ipairs(units) do
      if reading[i] ~= unit.label then all_full = false end
      local is_short = #unit.label < #reading[i]
      if is_short and not first_short_idx then
        first_short_idx = i
        ab_pos = offset + 1
      elseif not is_short and first_short_idx then
        has_full_after = true
      end
      offset = offset + #unit.label
    end
    if all_full then return "full", units, synthetic end
    return "abbrev", has_full_after and ab_pos or nil, synthetic
  end
  local pre = (genuine.preedit or ""):gsub("ü", "v")
  local pre_units = {}
  for label in pre:gmatch("[a-z]+") do pre_units[#pre_units + 1] = label end
  if #pre_units == #reading then
    local first_ab_idx, has_full_after, ab_pos = nil, false, nil
    local offset = 0
    for i = 1, #reading do
      local is_ab = #pre_units[i] < #reading[i]
      if is_ab and not first_ab_idx then
        first_ab_idx = i
        ab_pos = offset + 1
      elseif not is_ab and first_ab_idx then
        has_full_after = true
      end
      offset = offset + #pre_units[i]
    end
    local tail_vowel_swap = #reading >= 2 and first_ab_idx and first_ab_idx >= #reading - 1 and
        #pre_units[#reading] == 1 and #pre_units[#reading] < #reading[#reading] and
        pre_units[#reading - 1]:match("^[aeo]$") ~= nil
    if first_ab_idx then
      local focus = has_full_after and ab_pos or
          (tail_vowel_swap and (first_ab_idx == #reading and (ab_pos - 1) or ab_pos) or nil)
      return "abbrev", focus, synthetic
    end
  end
  return "clean"
end

function filter.func(stream, env)
  local ctx = env.engine.context
  local input, seg = ctx.input, ctx.composition:back()
  local page = env.engine.schema.page_size
  local enabled = ctx:get_option("finput_zh_correction") and not ctx:get_option("ascii_mode") and page > 1 and
      #input >= 4 and #input <= 36 and input:match("^[a-z][a-z']*[a-z]$") and seg and
      seg.start == 0 and seg._end == #input and seg:has_tag("abc") and ctx.caret_pos == #input and
      ctx:get_property("finput_segment_layout") == "" and
      not (ctx:get_option("finput_english_mixed") and lexicon.lookup(input))
  local head, seen = {}, {}
  local mode, units, synthetic, lm, suggestion
  local function flush()
    local keep = mode == "partial" and math.min(1, page - 1, #head) or math.min(2, page - 1, #head)
    local promote
    local extra = synthetic and 1.2 or 0
    if #input >= 5 or mode == "partial" then
      if mode == "full" then
        local margin = (#units == 2 and 0.9 or 0.4) + extra
        suggestion, promote = corrected(env, ctx, units, head[1], seen, lm, margin)
        if not suggestion and #units <= 4 then
          suggestion, promote = corrected_raw(env, ctx, input, head[1], seen, lm, false, extra)
        end
      elseif mode == "abbrev_word" then
        suggestion, promote = corrected_raw(env, ctx, input, head[1], seen, lm, false, extra - 0.3, units)
      elseif mode == "abbrev" then
        local raw_extra = extra - (type(units) == "number" and 0.3 or 0)
        suggestion, promote = corrected_raw(env, ctx, input, head[1], seen, lm, false, raw_extra)
        if not suggestion and type(units) == "number" then
          suggestion, promote = corrected_sentence(env, ctx, input, head[1], seen, lm, units, false)
        end
      elseif mode == "partial" then
        suggestion, promote = corrected_raw(env, ctx, input, head[1], seen, lm, true)
        if not suggestion then
          suggestion, promote = corrected_sentence(env, ctx, input, head[1], seen, lm, head[1]._end, true)
        end
      end
    end
    -- A high-confidence repair may lead, but the original stays selectable.
    -- Do not replace explicit boundaries, learned words or custom entries.
    local unfinished = mode == "partial" and is_pinyin_prefix(input:sub(head[1]._end + 1))
    if promote and ctx:get_option("finput_rerank") and not unfinished and
        (not synthetic or mode == "full") and not input:find("'") and
        words.strip_model_mark(head[1].comment) == "" then
      local kind = (head[1]:get_genuine() or head[1]).type
      if kind == "sentence" or (mode == "partial" and kind == "phrase") then
        keep = 0
      end
    end
    for i = 1, keep do yield(head[i]) end
    if suggestion then yield(suggestion) end
    for i = keep + 1, #head do yield(head[i]) end
  end
  for candidate in stream:iter() do
    if enabled then
      if #head == 0 then
        mode, units, synthetic = classify(env, input, seg, candidate)
        lm = mode ~= "clean" and get_lm()
        enabled = lm and lm.ready()
      end
      if enabled then
        head[#head + 1] = candidate
        seen[candidate.text] = true
        if #head >= page then
          flush()
          enabled = false
        end
      else
        yield(candidate)
      end
    elseif not suggestion or candidate.text ~= suggestion.text then
      yield(candidate)
    end
  end
  if enabled and #head > 0 then flush() end
end

return {filter=filter, opening=opening}
