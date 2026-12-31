-- Chinese N-best sentence generation and neural contextual candidate reranking.
local decision = require("finput_zh_decision")
local context = require("finput_context")
local lexicon = require("finput_en_lexicon")
local words = require("finput_words")
local mark_model = require("finput_model_mark")
local valid_syllables = context.valid_pinyin_syllables
local lm
local lm_attempted = false

-- Rime scores a word as log(freq/1e8), so a gap of 1 means the alternative's
-- words are about 2.7 times rarer than the first path's. Wider gaps need the model.
local nbest_homophone_gap = decision.homophone_gap
local nbest_display_limit = 1
local context_pmi_alpha = 0.25
local beam_opts = {
  beam_width = 6,
  top_k = 14,
  dict_weight = 0.08,
  word_penalty = 0.35,
  end_weight = 2.0,
  -- Count unique prefixes in the current search, including cached states.
  max_steps = 320,
}
local beam_ctx_opts = {
  beam_width = 6,
  top_k = 14,
  dict_weight = 0.08,
  word_penalty = 0.35,
  end_weight = 2.0,
  max_steps = 320,
  protect_same_boundary = true,
}
local mixed_beam_opts = {
  beam_width = 4,
  -- One winner plus up to three alternatives.
  top_k = 4,
  dict_weight = 0.08,
  word_penalty = 0.35,
  end_weight = 2.0,
  max_steps = 110,
}
local alt_mixed_beam_opts = {
  beam_width = 4,
  top_k = 2,
  dict_weight = 0.08,
  word_penalty = 0.35,
  end_weight = 2.0,
  max_steps = 80,
}

local function get_lm()
  if lm_attempted then return lm end
  lm_attempted = true
  local host = os.getenv("FINPUT_ZH_LM_HOST")
  local loader = host and package.loadlib(host, "luaopen_finput_zh_lm")
  if loader then
    local ok, mod = pcall(loader)
    if ok and type(mod) == "table" and mod.ready and mod.score then
      lm = mod
    end
  end
  return lm
end

local function has_cjk(text)
  if not text or text == "" or not text:find("[\128-\255]") then return false end
  for _, cp in utf8.codes(text) do
    if (cp >= 0x4e00 and cp <= 0x9fff) or (cp >= 0x3400 and cp <= 0x4dbf) or cp == 0x3007 then
      return true
    end
  end
  return false
end

local function raw_span(units, a, b)
  local parts = {}
  for i = a, b do parts[#parts + 1] = units[i].raw end
  return (table.concat(parts):gsub("^'+", ""):gsub("'+$", ""))
end

local function ensure_base(env)
  if env.base == nil then
    env.base = Component.Translator(env.engine, "finput_nbest", "script_translator") or false
  end
  return env.base or nil
end

local function ensure_abbrev_base(env)
  if env.abbrev_base == nil then
    env.abbrev_base = Component.Translator(env.engine, "finput_abbrev", "script_translator")
        or Component.Translator(env.engine, "finput_base", "script_translator") or false
  end
  return env.abbrev_base or nil
end

local function query_span(env, units, a, b, wide)
  local code = raw_span(units, a, b)
  if code == "" then return {} end
  local span_len = b - a + 1
  local limit = span_len == 1 and (wide and 20 or 6) or (wide and 6 or 4)
  local key = (wide and "w:" or "n:") .. (env.simplified and "s:" or "t:") .. span_len .. ":" .. code
  local cached = env.probes[key]
  if cached then return cached end
  local entries, seen = {}, {}
  local base = ensure_base(env)
  if base then
    local seg = Segment(0, #code)
    seg.tags = Set({"abc"})
    local stream = base:query(code, seg)
    if stream then
      local scanned = 0
      local scan_cap = wide and 64 or 48
      for c in stream:iter() do
        scanned = scanned + 1
        if scanned > scan_cap then break end
        local g = c:get_genuine()
        local gtype = g and g.type or c.type
        if c._end == #code and gtype ~= "sentence" and has_cjk(c.text) and
            (span_len ~= 1 or c.preedit:gsub("ü", "v") == code) then
          local norm = c.text
          local text = env.simplified and norm or words.convert_opencc(words.opencc_s2t(), norm)
          local logq = math.log(math.max(c.quality or 0, 1e-12))
          local prev = seen[text]
          if not prev then
            -- When widening multi-char spans beyond top-4, skip ultra-rare
            -- artifacts (>55x rarer than the top entry) to prevent noise.
            if span_len >= 2 and #entries >= 4 and (entries[1].logq - logq) > 4.0 then
              break
            end
            local item = {text = text, norm = norm, logq = logq}
            seen[text] = item
            entries[#entries + 1] = item
            if #entries >= limit then break end
          elseif logq > prev.logq then
            prev.logq = logq
          end
        end
      end
    end
  end
  if (env.probes_count or 0) >= 2048 then
    env.probes = {}
    env.probes_count = 0
  end
  env.probes[key] = entries
  env.probes_count = (env.probes_count or 0) + 1
  return entries
end

local function query_span_abbrev(env, units, a, b)
  local code = raw_span(units, a, b)
  if code == "" then return {} end
  local span_len = b - a + 1
  if span_len < 2 then return {} end
  local key = "a:" .. (env.simplified and "s:" or "t:") .. span_len .. ":" .. code
  local cached = env.probes[key]
  if cached then return cached end
  local limit = span_len == 2 and 24 or 8
  local entries, seen = {}, {}
  local base = ensure_abbrev_base(env)
  if base then
    local seg = Segment(0, #code)
    seg.tags = Set({"abc"})
    local stream = base:query(code, seg)
    if stream then
      local scanned = 0
      for c in stream:iter() do
        scanned = scanned + 1
        if scanned > 48 then break end
        local g = c:get_genuine()
        local gtype = g and g.type or c.type
        if c._end == #code and gtype ~= "sentence" and has_cjk(c.text) and
            utf8.len(c.text) == span_len then
          local norm = c.text
          local text = env.simplified and norm or words.convert_opencc(words.opencc_s2t(), norm)
          local logq = math.log(math.max(c.quality or 0, 1e-12))
          local prev = seen[text]
          if not prev then
            local item = {text = text, norm = norm, logq = logq}
            seen[text] = item
            entries[#entries + 1] = item
            if #entries >= limit then break end
          elseif logq > prev.logq then
            prev.logq = logq
          end
        end
      end
    end
  end
  if (env.probes_count or 0) >= 2048 then
    env.probes = {}
    env.probes_count = 0
  end
  env.probes[key] = entries
  env.probes_count = (env.probes_count or 0) + 1
  return entries
end

local function generate_nbest(env, input, first, simplified)
  if not ensure_base(env) then return nil end
  local units = context.parse_pinyin_syllables(input, first.preedit, 2, 20)
  if not units then return nil end
  env.last_input = input
  env.simplified = simplified

  local m = #units
  -- The normal translator may consume an abbreviated or unfinished syllable
  -- (e.g. c or ch) as part of a sentence. Only the stock candidates should be
  -- shown until each unit can be read on its own by the strict probe.
  for i = 1, m do
    if #query_span(env, units, i, i) == 0 then return nil end
  end

  local sentence = first:to_sentence()
  if not sentence then return nil end
  env.reader = env.reader or Memory(env.engine, env.engine.schema, "finput_base")
  local states, start = {{text = "", logq = 0}}, 1
  for _, word in ipairs(sentence.entrys) do
    -- Rime's first sentence provides the word boundaries in typed syllables.
    local finish = start + #env.reader:decode(word.code) - 1
    if finish < start or finish > m then return nil end
    local entries = query_span(env, units, start, finish)
    if #entries == 0 then return nil end
    local combined = {}
    for _, state in ipairs(states) do
      for _, entry in ipairs(entries) do
        combined[#combined + 1] = {text=state.text .. entry.text, logq=state.logq + entry.logq}
      end
    end
    table.sort(combined, function(a, b)
      if a.logq ~= b.logq then return a.logq > b.logq end
      return a.text < b.text
    end)
    states = {}
    local seen = {}
    for _, item in ipairs(combined) do
      if not seen[item.text] then
        seen[item.text] = true
        states[#states + 1] = item
        if #states == 24 then break end
      end
    end
    start = finish + 1
  end
  if start == m + 1 then return states end
end

local function build_lattice(env, input, first, simplified, allow_phrase, allow_mixed, has_context)
  if not ensure_base(env) then return nil end
  local units = context.parse_pinyin_syllables(input, first.preedit, 2, 20)
  if not units then return nil end
  env.last_input = input
  env.simplified = simplified

  local m = #units
  local sentence = first:to_sentence()
  if not sentence and not (allow_phrase and m >= 3 and m <= 6) then return nil end
  env.reader = env.reader or Memory(env.engine, env.engine.schema, "finput_base")
  -- In a sentence the already typed words can disambiguate a rare reading
  -- even without committed context. Native search prunes single characters
  -- by prefix score before materializing their model states.
  local wide_singles = has_context or m >= 5

  -- An internal initial can be expanded via multi-char dictionary words.
  -- Only expand a trailing pair of initials when the stock parse already
  -- groups them into a two-character dictionary word after a longer prefix.
  -- Reject dense bursts of initials inside a single word (>2 initials in one
  -- Stage-1 word or >50% of all syllables), which are usually missing-vowel
  -- typos meant for finput_zh_correction.
  local reading, abbrev
  local abbrev_count = 0
  for i, unit in ipairs(units) do
    if #query_span(env, units, i, i, wide_singles) == 0 then
      if not allow_mixed or not sentence then return nil end
      if i == m and not (m >= 5 and abbrev and abbrev[m - 1] and
          #unit.label == 1 and #units[m - 1].label == 1) then return nil end
      reading = reading or env.reader:decode(sentence.entry.code)
      if #reading ~= m or reading[i]:sub(1, #unit.label) ~= unit.label then return nil end
      abbrev = abbrev or {}
      abbrev[i] = true
      abbrev_count = abbrev_count + 1
    end
  end
  if abbrev and abbrev_count * 2 > m then return nil end
  -- Reject unfinished trailing syllables that Rime split into an initial plus
  -- a bare vowel (e.g. "be" -> "b"+"e", "go" -> "g"+"o", "zho" -> "zh"+"o").
  if abbrev and abbrev[m - 1] and units[m].raw:match("^[aeo]") then
    return nil
  end

  local first_spans = {}
  local abbrev_single = {}
  local first_words = 0
  local first_tail_len = 0
  local first_dict_logq = 0
  local best_first_dict_logq = 0
  local first_parts = {}
  if sentence then
    local start = 1
    for _, word in ipairs(sentence.entrys) do
      local wlen = #env.reader:decode(word.code)
      local finish = start + wlen - 1
      if finish < start or finish > m then return nil end
      local norm = words.to_simplified(env.opencc, word.text)
      local text = simplified and norm or words.convert_opencc(words.opencc_s2t(), norm)
      local word_abbrev = 0
      if abbrev then
        for i = start, finish do
          if abbrev[i] then word_abbrev = word_abbrev + 1 end
        end
      end
      if word_abbrev > 2 then return nil end
      if abbrev and abbrev[m] and finish == m and wlen ~= 2 then return nil end
      local has_abbrev = word_abbrev > 0
      local entries
      if has_abbrev then
        if wlen >= 2 then
          entries = query_span_abbrev(env, units, start, finish)
          if #entries == 0 then
            entries = {{text = text, norm = norm, logq = -12}}
          end
        else
          abbrev_single[start] = true
          entries = {{text = text, norm = norm, logq = -12}}
        end
      else
        entries = query_span(env, units, start, finish, has_context or (wlen == 1 and wide_singles))
      end
      if #entries == 0 then return nil end
      first_spans[start .. ":" .. finish] = true
      first_words = first_words + 1
      first_tail_len = wlen
      best_first_dict_logq = best_first_dict_logq + entries[1].logq
      local matched_logq
      for _, e in ipairs(entries) do
        if e.text == text then
          matched_logq = e.logq
          break
        end
      end
      local wlogq = matched_logq or entries[#entries].logq
      first_dict_logq = first_dict_logq + wlogq
      first_parts[#first_parts + 1] = {
        start = start, finish = finish, text = text, norm = norm, logq = wlogq
      }
      start = finish + 1
    end
    if start ~= m + 1 then return nil end
  else
    local entries = query_span(env, units, 1, m, has_context)
    if #entries == 0 then return nil end
    first_spans["1:" .. m] = true
    first_words = 1
    first_tail_len = m
    best_first_dict_logq = entries[1].logq
    local norm = words.to_simplified(env.opencc, first.text)
    local text = simplified and norm or words.convert_opencc(words.opencc_s2t(), norm)
    local matched_logq
    for _, e in ipairs(entries) do
      if e.text == text then
        matched_logq = e.logq
        break
      end
    end
    local wlogq = matched_logq or entries[#entries].logq
    first_dict_logq = wlogq
    first_parts[1] = {
      start = 1, finish = m, text = text, norm = norm, logq = wlogq
    }
  end

  local edges = {}
  local emitted_first = {}
  for s = 1, m do
    local max_len = math.min(4, m - s + 1)
    local initials = 0
    for span_len = 1, max_len do
      local f = s + span_len - 1
      if abbrev and abbrev[f] then initials = initials + 1 end
      local on_first = first_spans[s .. ":" .. f] == true
      if initials > 0 then
        -- An initial may belong to the word on either side of a stock
        -- boundary. Require a dictionary word covering the entire span.
        local pair = span_len == 2 and (initials == 2 or abbrev_single[s] or abbrev_single[f])
        local anchored = span_len == 3 and initials == 2
        if span_len >= 2 and (on_first or pair or anchored) then
          local entries = query_span_abbrev(env, units, s, f)
          local cap = on_first and (initials == 2 and 24 or 8) or 3
          for i = 1, math.min(#entries, cap) do
            local e = entries[i]
            local first_flag = on_first and i <= 4
            if first_flag then emitted_first[s .. ":" .. f .. ":" .. e.text] = true end
            edges[#edges + 1] = {s, f, e.text, e.norm, e.logq, first_flag}
          end
        end
      else
        local entries = query_span(env, units, s, f, has_context or (span_len == 1 and wide_singles))
        local cap
        if span_len == 1 then
          if has_context then
            cap = on_first and 20 or 12
          elseif wide_singles and not abbrev then
            cap = on_first and 12 or 4
          else
            cap = on_first and 6 or 3
          end
        elseif on_first then
          cap = has_context and 6 or 4
        else
          cap = 3
        end
        for i = 1, math.min(#entries, cap) do
          local e = entries[i]
          -- Only top-4 Stage-1 homophones get the on_first priority bypass;
          -- rank 5-6 contextual homophones compete purely on score + prior.
          local first_flag = on_first and (span_len == 1 and i <= 6 or i <= 4)
          if first_flag then emitted_first[s .. ":" .. f .. ":" .. e.text] = true end
          edges[#edges + 1] = {s, f, e.text, e.norm, e.logq, first_flag}
        end
      end
    end
  end
  -- Ensure Rime's Stage-1 words always exist in the lattice even if promoted from user_dict
  -- or skipped by abbreviation/length caps.
  for _, part in ipairs(first_parts) do
    if not emitted_first[part.start .. ":" .. part.finish .. ":" .. part.text] then
      edges[#edges + 1] = {part.start, part.finish, part.text, part.norm, part.logq, true}
    end
  end

  return m, edges, {
    text = first.text, parts = first_parts,
    abbreviated = abbrev ~= nil,
    words = first_words,
    tail_len = first_tail_len,
    dict_logq = first_dict_logq,
    best_dict_logq = best_first_dict_logq,
  }
end

-- Find a cleaner mixed-pinyin syllable segmentation when Rime shattered full
-- syllables into spurious abbreviations (e.g. "quan m pin g s hen dai ma" ->
-- "quan m ping shen dai ma"). Minimizes (abbreviations, syllables, boundary
-- mismatches) and never allows an unfinished trailing initial or bare vowel
-- created by absorbing an initial into the preceding syllable.
local function resegment_mixed(env, input, orig_units)
  if not orig_units or #orig_units < 2 then return nil end
  local orig_abbrevs = 0
  local orig_boundaries = {}
  local pos = 0
  for i, u in ipairs(orig_units) do
    pos = pos + #u.raw
    orig_boundaries[pos] = true
    if not valid_syllables[u.label] and #query_span(env, orig_units, i, i) == 0 then
      orig_abbrevs = orig_abbrevs + 1
    end
  end
  if orig_abbrevs == 0 then return nil end

  local n = #input
  local last_letter = n
  while last_letter > 0 and input:sub(last_letter, last_letter) == "'" do
    last_letter = last_letter - 1
  end
  if last_letter < 4 then return nil end

  local dp = {[0] = {abbrevs = 0, syls = 0, mis = 0}}
  local function better(a, b)
    if not b then return true end
    if a.abbrevs ~= b.abbrevs then return a.abbrevs < b.abbrevs end
    if a.syls ~= b.syls then return a.syls < b.syls end
    return a.mis < b.mis
  end
  local function relax(j, cand)
    if better(cand, dp[j]) then dp[j] = cand end
  end

  for i = 0, last_letter - 1 do
    local st = dp[i]
    if st then
      local start = i + 1
      while start <= last_letter and input:sub(start, start) == "'" do
        start = start + 1
      end
      if start <= last_letter then
        local max_len = math.min(6, last_letter - start + 1)
        for len = 1, max_len do
          local j = start + len - 1
          if input:sub(j, j) == "'" then break end
          local tok = input:sub(start, j)
          if valid_syllables[tok] then
            relax(j, {
              abbrevs = st.abbrevs,
              syls = st.syls + 1,
              mis = st.mis + (orig_boundaries[j] and 0 or 1),
              prev = i,
              tok = tok,
            })
          end
        end
        if start < last_letter then
          local ch = input:sub(start, start)
          if ch:match("^[bpmfdtnlgkhjqxzcsryw]$") then
            relax(start, {
              abbrevs = st.abbrevs + 1,
              syls = st.syls + 1,
              mis = st.mis + (orig_boundaries[start] and 0 or 1),
              prev = i,
              tok = ch,
            })
          end
          if start + 1 < last_letter and input:sub(start + 1, start + 1) ~= "'" then
            local dg = input:sub(start, start + 1)
            if dg == "zh" or dg == "ch" or dg == "sh" then
              relax(start + 1, {
                abbrevs = st.abbrevs + 1,
                syls = st.syls + 1,
                mis = st.mis + (orig_boundaries[start + 1] and 0 or 1),
                prev = i,
                tok = dg,
              })
            end
          end
        end
      end
    end
  end

  local best = dp[last_letter]
  if not best or best.abbrevs >= orig_abbrevs or best.syls < 2 or best.syls > 20 or
      best.abbrevs * 2 > best.syls then
    return nil
  end
  local labels = {}
  local cur = last_letter
  while cur > 0 do
    local node = dp[cur]
    labels[#labels + 1] = node.tok
    cur = node.prev
  end
  for l = 1, math.floor(#labels / 2) do
    labels[l], labels[#labels - l + 1] = labels[#labels - l + 1], labels[l]
  end
  -- Reject trailing bare vowels (e.g. "womengo" -> "wo meng o") unless the
  -- original segmentation already ended cleanly with that exact bare vowel.
  local last_alt = labels[#labels]
  local last_orig = orig_units[#orig_units].label
  if last_alt:match("^[aeo]$") and
      (last_alt ~= last_orig or (#orig_units >= 2 and not valid_syllables[orig_units[#orig_units - 1].label])) then
    return nil
  end
  local preedit = table.concat(labels, " "):gsub("([nl])v", "%1ü")
  return labels, preedit
end

-- Build a mixed-pinyin lattice directly from explicit syllable labels so Rime
-- cannot re-split a complete syllable (e.g. "dai" -> "d" + "ai") inside the
-- alternative parse.
local function build_alt_lattice(env, labels, simplified, has_context)
  if not ensure_base(env) then return nil end
  env.simplified = simplified
  local m = #labels
  local units, abbrev = {}, {}
  local abbrev_count = 0
  for i, label in ipairs(labels) do
    units[i] = {raw = (i > 1 and "'" or "") .. label, label = label}
    if not valid_syllables[label] then
      abbrev[i] = true
      abbrev_count = abbrev_count + 1
    end
  end
  if abbrev_count * 2 > m then return nil end

  local edges = {}
  for s = 1, m do
    local max_len = math.min(4, m - s + 1)
    local initials = 0
    for span_len = 1, max_len do
      local f = s + span_len - 1
      if abbrev[f] then initials = initials + 1 end
      if initials > 0 then
        if span_len >= 2 and initials <= 2 and (span_len <= 3 or initials == 2) then
          local entries = query_span_abbrev(env, units, s, f)
          local cap = initials == 2 and 24 or 8
          for i = 1, math.min(#entries, cap) do
            local e = entries[i]
            edges[#edges + 1] = {s, f, e.text, e.norm, e.logq, false}
          end
        end
      else
        local entries = query_span(env, units, s, f, has_context)
        local cap
        if span_len == 1 then
          cap = has_context and 12 or 6
        else
          cap = has_context and 6 or 4
        end
        for i = 1, math.min(#entries, cap) do
          local e = entries[i]
          edges[#edges + 1] = {s, f, e.text, e.norm, e.logq, false}
        end
      end
    end
  end
  return m, edges
end

local function dictionary_weights(env, code, normalize, single_syllable)
  local weights = {}
  local base = ensure_base(env)
  if not base then return weights end
  local seg = Segment(0, #code)
  seg.tags = Set({"abc"})
  local stream = base:query(code, seg)
  if not stream then return weights end
  local scanned = 0
  for c in stream:iter() do
    scanned = scanned + 1
    if scanned > 64 or c._end < #code then break end
    if c.type == "phrase" and
        (not single_syllable or c.preedit:gsub("ü", "v") == code) then
      local text = normalize(c.text)
      local weight = c:to_phrase().entry.weight
      weights[text] = math.max(weights[text] or -math.huge, weight)
    end
  end
  return weights
end

local function by_score(a, b)
  if a.score ~= b.score then return a.score > b.score end
  return a.index < b.index
end

local function rank_pinyin_collision(env, input, exact_weights, protected, pool, normalize, contextual_scores)
  local ranked, preferred, other, weights_by_reading, seen = {}, {}, {}, {}, {}
  local configured = words.configured_words(env.engine.schema, input, normalize)
  local now = os.time()
  local function add(c, remaining)
    local text = normalize(c.text)
    local genuine = c:get_genuine() or c
    local reading = words.learned_initial_reading(genuine)
    local exact = exact_weights[text]
    if configured[text] or (words.full_reading(genuine) and not reading) or (not reading and not exact) then
      remaining[#remaining + 1] = c
      return
    end
    if seen[c.text] then return end
    seen[c.text] = true
    local weight = exact
    if not weight then
      if not weights_by_reading[reading] then
        weights_by_reading[reading] = dictionary_weights(env, reading, normalize)
      end
      weight = weights_by_reading[reading][text]
    end
    local count = words.chinese_selections(reading or input, input, c.text, now)
    -- Rime entry weights are logarithmic. Give exact spelling a head start,
    -- and let repeated selections under this key sequence overcome it.
    local prior = 0.15 * math.max(weight or -18, -18) + (exact and 1.1 or 0)
    local personal = 2.5 * math.log(1 + count)
    ranked[#ranked + 1] = {cand = c, index = #ranked + 1, score = prior + personal, personal = personal}
  end
  for _, c in ipairs(protected) do add(c, preferred) end
  for _, c in ipairs(pool) do add(c, other) end
  table.sort(ranked, by_score)
  -- Exact spelling and personal history establish the baseline before the model runs.
  local baseline = ranked[1] and ranked[1].cand
  if contextual_scores and #ranked >= 2 then
    local candidates, scored = {}, {}
    for i = 1, math.min(#ranked, 24) do candidates[i] = ranked[i].cand end
    local scores = contextual_scores(candidates)
    if scores and #scores == #candidates then
      local best = math.max(table.unpack(scores))
      for i = 1, #scores do
        local item = ranked[i]
        item.index = i
        -- Discount a frequent shortcut if the sentence strongly favors
        -- another reading. Close matches keep their personal prior.
        local discount = math.min(1, math.max(0, best - scores[i] - 0.5) / 2)
        item.score = item.score + 0.6 * scores[i] - item.personal * discount
        scored[i] = item
      end
      table.sort(scored, by_score)
      for i, item in ipairs(scored) do ranked[i] = item end
    end
  end
  local combined = {}
  for _, item in ipairs(ranked) do combined[#combined + 1] = item.cand end
  for _, c in ipairs(other) do combined[#combined + 1] = c end
  return preferred, combined, baseline
end

local filter = {}

function filter.init(env)
  env.probes = {}
  env.neutral_cache = {}
  env.neutral_cache_count = 0
  env.opencc = words.opencc_t2s()

  env.committed = context.init(env.engine.context, function(text)
    return words.to_simplified(env.opencc, text)
  end)
end

function filter.fini(env)
  context.fini(env.committed)
  if env.reader then env.reader:disconnect() end
end

function filter.func(stream, env)
  local ctx = env.engine.context
  local seg = ctx.composition:back()
  if ctx:get_option("ascii_mode") or (seg and (seg:has_tag("finput_numeric") or seg:has_tag("finput_raw") or seg:has_tag("finput_user_cmd"))) then
    for c in stream:iter() do yield(c) end
    return
  end

  local passage = seg and seg:has_tag("finput_punctuation_passage")
  local seg_start = seg and seg.start or 0
  local seg_end = seg and seg._end or #ctx.input
  local segment_code = ctx:get_property("finput_segment_code")
  local sub_input = segment_code ~= "" and segment_code or ctx.input:sub(seg_start + 1, seg_end)
  if sub_input:find("[A-Z]") then
    for c in stream:iter() do yield(c) end
    return
  end
  local function normalize(text)
    return words.to_simplified(env.opencc, text)
  end
  local exact_weights
  if seg_end == #ctx.input and sub_input:match("^[a-z]+$") and
      words.has_learned_initials(sub_input, env.engine.schema) then
    local weights = dictionary_weights(env, sub_input, normalize, true)
    if next(weights) then exact_weights = weights end
  end
  local mod = ctx:get_option("finput_rerank") and get_lm()
  local smart = mod and mod.ready()
  if not smart and not exact_weights then
    for c in stream:iter() do yield(c) end
    return
  end

  local protected, pool, overflow = {}, {}, {}
  local has_protected = false
  local seen_pool = {}
  local pool_limit = 16
  local flushed = false
  local has_initials = false
  local simplified = ctx:get_option("simplification")
  local ctx_str = context.get(env.committed, ctx)
  -- Tab Clause Studio supplies converted left clauses (both locked and pre-decoded).
  local pieces = context.segment_left(ctx, ctx:get_property("finput_segment_layout"))
  if pieces ~= "" then ctx_str = ctx_str .. normalize(pieces) end
  local has_context = has_cjk(ctx_str)
  local right = smart and seg_end == #ctx.input and #sub_input >= 4 and
      sub_input:match("^[a-z]+$") and context.following(ctx) or ""
  local kept
  -- An aligned mixed-pinyin piece has already been ranked as part of
  -- the entire sentence. Left-only scoring would lose the following words.
  local preferred = segment_code ~= "" and ctx:get_property("finput_segment_preferred")
  local function is_protected(c)
    local g = c:get_genuine() or c
    local kind = g.type
    if kind == "finput_piece" and preferred == c.text then return true end
    local reading = words.full_reading(g)
    if exact_weights and reading and words.learned_initial_reading(g) then has_initials = true end
    if smart and (has_context or right ~= "") and c.comment == "finput_learned_word" and
        (kind == "finput_word" or kind == "user_phrase" or kind == "finput_piece") then
      -- A custom entry that also exists in the dictionary has this marker too.
      kept = kept or words.configured_words(env.engine.schema, sub_input, normalize)
      return kept[normalize(c.text)] == true
    end
    return kind == "finput_word" or kind == "user_phrase" or kind == "finput_alphabet" or
        reading ~= nil or c.comment == "finput_user_word" or
        c.comment == "finput_learned_word"
  end

  local function score(context, candidates)
    local texts = {}
    for i, c in ipairs(candidates) do
      texts[i] = simplified and c.text or words.to_simplified(env.opencc, c.text)
    end
    return mod.score(context, texts)
  end

  local function score_neutral(candidates)
    if not candidates or #candidates == 0 then return {} end
    local out = {}
    local uncached_texts, uncached_indices = {}, {}
    local cache = env.neutral_cache
    for i, c in ipairs(candidates) do
      local text = simplified and c.text or words.to_simplified(env.opencc, c.text)
      local v = cache and cache[text]
      if v ~= nil then
        out[i] = v
      else
        uncached_texts[#uncached_texts + 1] = text
        uncached_indices[#uncached_indices + 1] = i
      end
    end
    if #uncached_texts > 0 then
      local fresh = mod.score("", uncached_texts)
      if not fresh or #fresh ~= #uncached_texts then return nil end
      if cache and (env.neutral_cache_count or 0) + #uncached_texts > 2048 then
        env.neutral_cache = {}
        env.neutral_cache_count = 0
        cache = env.neutral_cache
      end
      for j, idx in ipairs(uncached_indices) do
        local s = fresh[j]
        out[idx] = s
        if cache then
          local t = uncached_texts[j]
          if cache[t] == nil then
            cache[t] = s
            env.neutral_cache_count = (env.neutral_cache_count or 0) + 1
          end
        end
      end
    end
    return out
  end

  -- The stock path can be pruned before the decoder returns its top K.
  -- Score it explicitly so every proposed replacement has a reference.
  local function reference(first, info, m, decoded)
    for _, item in ipairs(decoded) do
      if item.text == first.text then return item end
    end
    local scores = score(ctx_str, {first})
    local lm = scores and scores[1]
    if not lm then return end
    return {text = first.text, lm = lm, tail_len = info.tail_len, words = info.words,
        combined = lm + beam_opts.dict_weight * (info.dict_logq / m) -
            beam_opts.word_penalty * (info.words / m)}
  end

  -- Recover the conditional log probability of the suffix from the
  -- model's per-character means. Require both suffix and joint evidence.
  local function use_suffix()
    local n = utf8.len(pool[1].text)
    if n < 2 or n > 16 or #sub_input < n * 2 then return end
    local suffix = normalize(right)
    local total = n + utf8.len(suffix)
    local texts, slots = {}, {}
    for i = 1, math.min(6, #pool) do
      local text = normalize(pool[i].text)
      if utf8.len(text) == n and context.following_text(text, false, n) == text then
        slots[#slots+1] = i
        texts[#texts+1] = text
        texts[#texts+1] = text .. suffix
      end
    end
    if slots[1] ~= 1 or #slots < 2 then return end
    local scores = mod.score(ctx_str, texts)
    if not scores or #scores ~= #texts then return end
    local best, lead = 1, 0.6
    for j = 2, #slots do
      local joint = (scores[2*j] - scores[2]) * total
      local gain = joint - (scores[2*j-1] - scores[1]) * n
      if gain > 1 and joint > lead then best, lead = slots[j], joint end
    end
    if best ~= 1 then table.insert(pool, 1, table.remove(pool, best)) end
  end

  local function flush()
    flushed = true
    local alternatives
    local first = pool[1]
    local first_genuine = first and first:get_genuine()
    local first_kind = first and (first_genuine and first_genuine.type or first.type)
    local is_sentence = first_kind == "sentence"
    local contextual_phrase = not is_sentence and has_context and first_kind == "phrase"

    local function rerank_pool()
      local limit = math.min(8, #pool)
      local shortlist = {}
      for i = 1, limit do shortlist[i] = pool[i] end
      local neutral = score_neutral(shortlist)
      local scores = score(ctx_str, pool)
      if not scores or #scores ~= #pool then return end
      local best_context = math.max(table.unpack(scores))
      local history = words.history_for("finput_zh", sub_input)
      local best_neutral = -math.huge
      if neutral then
        for i = 1, #neutral do
          if neutral[i] > best_neutral then best_neutral = neutral[i] end
        end
      end
      local ranked = {}
      for i, c in ipairs(pool) do
        local nv = neutral and neutral[i]
        local pmi = (nv and nv >= best_neutral - 1.5) and (scores[i] - nv) or 0
        local item = c.comment == "finput_learned_word" and history(c.text)
        local cache_boost = context.preference(env.committed, ctx, normalize(c.text), item,
            best_context - scores[i])
        local combined = scores[i] + context_pmi_alpha * pmi + cache_boost - 0.22 * math.log(i)
        ranked[i] = {cand = c, idx = i, score = combined}
      end
      table.sort(ranked, function(a, b)
        if a.score ~= b.score then return a.score > b.score end
        return a.idx < b.idx
      end)
      for i, item in ipairs(ranked) do pool[i] = item.cand end
    end

    if has_initials then
      local contextual_scores = smart and has_context and function(candidates)
        return score(ctx_str, candidates)
      end
      protected, pool, first = rank_pinyin_collision(env, sub_input, exact_weights,
        protected, pool, normalize, contextual_scores)
      has_protected = #protected > 0
    elseif smart and (is_sentence or contextual_phrase) and #sub_input >= 4 and #sub_input <= 80 and sub_input:match("^[a-z']+$") then
      local handled_beam = false
      local lattice_refined = false
      local rerank_ready = mod.rerank_ready and mod.rerank_ready() and mod.rerank ~= nil
      if mod.decode then
        local allow_mixed = mod.decode_mixed ~= nil and
            not (ctx:get_option("finput_english_mixed") and lexicon.lookup(sub_input))
        local m, edges, first_info = build_lattice(env, sub_input, first_genuine or first,
            simplified, contextual_phrase, allow_mixed, has_context)
        local decoded
        local added = 0
        local mixed_cand, mixed_decoded, mixed_m, mixed_info
        if m and edges and #edges > 0 then
          local decode = mod.decode
          local active_opts = has_context and beam_ctx_opts or beam_opts
          if first_info.abbreviated then
            decode = mod.decode_mixed
            active_opts = mixed_beam_opts
          end
          decoded = decode and decode(ctx_str, m, edges, active_opts)
          -- Retain close complete paths before second-stage scoring narrows
          -- the shortlist. These are selectable alternatives only.
          if is_sentence and decoded and decoded[1] and m >= 4 and not has_protected then
            alternatives = {}
            for _, item in ipairs(decoded) do
              if (decoded[1].combined - item.combined) * m > 4.5 then break end
              if item.words <= first_info.words + 1 then
                alternatives[#alternatives + 1] = item.text
              end
            end
          end
          if first_info.abbreviated then
            -- Preserve the entire stock list and its order for mixed input.
            handled_beam = true
            mixed_decoded, mixed_m, mixed_info = decoded, m, first_info
            local winner = decoded and decoded[1]
            if winner and not seen_pool[winner.text] then
              local original = reference(first, first_info, m, decoded)
              if original and decision.contextual(winner, original, first_info, m, has_context, score_neutral) then
                mixed_cand = Candidate("sentence", seg_start, seg_end, winner.text, "")
                mixed_cand.preedit = first.preedit
              end
            end
          elseif decoded and #decoded > 0 then
            handled_beam = true
            local original = reference(first, first_info, m, decoded)
            if not original then
              for _, c in ipairs(protected) do yield(c) end
              for _, c in ipairs(pool) do yield(c) end
              for _, c in ipairs(overflow) do yield(c) end
              return
            end
            local all_decoded_by_text = {}
            for idx, it in ipairs(decoded) do
              it.orig_rank = idx
              it.lm6 = it.lm
              all_decoded_by_text[it.text] = it
            end
            -- Closed-competition second-stage refinement: when the 8x448 reranker
            -- is ready and there is a competitive top-1 contender, score a single
            -- fused-batch shortlist of `original` plus the top Stage-1 contenders.
            -- When Stage-2 runs, restrict `decoded` to the reranked shortlist so no
            -- unscored path can overtake a reranked candidate or distort rival_gap
            -- with a stale 6x256 score.
            local reranked_active = false
            if rerank_ready and not has_protected and m >= 4 then
              lattice_refined = true
              local base_wins = original.combined >= decoded[1].combined
              local top_comb = base_wins and original.combined or decoded[1].combined
              local gap_limit = base_wins and 1.8 or 4.5
              local max_short = base_wins and 4 or 5
              local shortlist, in_short = {original}, {[original.text] = true}
              for _, it in ipairs(decoded) do
                if #shortlist >= max_short then break end
                if not in_short[it.text] and (top_comb - it.combined) * m <= gap_limit then
                  in_short[it.text] = true
                  shortlist[#shortlist + 1] = it
                end
              end
              if #shortlist >= 2 then
                local norms = {}
                for i, it in ipairs(shortlist) do norms[i] = normalize(it.text) end
                local rscores = mod.rerank(ctx_str, norms)
                if rscores and #rscores == #shortlist then
                  local base_r = rscores[1]
                  original.reranked = true
                  local closed = {}
                  for idx = 2, #shortlist do
                    local it = shortlist[idx]
                    local lm8_delta = (rscores[idx] - base_r) / m
                    local lm6_delta = it.lm - original.lm
                    local shift = 0.65 * (lm8_delta - lm6_delta)
                    it.lm8_delta = lm8_delta
                    it.lm = it.lm + shift
                    it.combined = it.combined + shift
                    it.reranked = true
                    closed[#closed + 1] = it
                  end
                  table.sort(closed, function(a, b)
                    if a.combined ~= b.combined then return a.combined > b.combined end
                    return a.text < b.text
                  end)
                  decoded = closed
                  reranked_active = true
                end
              end
            end
            local decoded_by_text = {}
            for _, item in ipairs(decoded) do decoded_by_text[item.text] = item end
            local ranked = {}
            local missing_pool, missing_indices = {}, {}
            for i, c in ipairs(pool) do
              local item = decoded_by_text[c.text]
              if i == 1 then
                ranked[#ranked + 1] = {cand = c, idx = i, score = original.combined}
              elseif item then
                ranked[#ranked + 1] = {cand = c, idx = i, score = item.combined}
              elseif reranked_active and all_decoded_by_text[c.text] then
                -- Keep non-shortlisted lattice paths ordered below `original` so they
                -- neither fall into unpenalized missing_pool scoring nor beat Stage-2.
                local stale = all_decoded_by_text[c.text].combined
                ranked[#ranked + 1] = {
                  cand = c,
                  idx = i,
                  score = math.min(stale, original.combined - 1e-4),
                }
              else
                missing_pool[#missing_pool + 1] = c
                missing_indices[#missing_indices + 1] = i
              end
            end
            if #missing_pool > 0 then
              local ms = score(ctx_str, missing_pool)
              for j, c in ipairs(missing_pool) do
                local s = (ms and ms[j] or -1e9) - 0.08 * 0.5
                ranked[#ranked + 1] = {cand = c, idx = missing_indices[j], score = s}
              end
            end

            local original_count = #pool
            local gen_idx = original_count
            local baseline = {info = first_info, score = original.combined,
                lm = original.lm, size = m, context = has_context, phrase = contextual_phrase}
            local neutral_r8_delta = {}
            local neutral_batched = false
            local function score_neutral_eff(pair)
              local n6 = score_neutral(pair)
              if not pair or #pair ~= 2 or not pair[1].reranked or not n6 or not n6[1] or not n6[2] then
                return n6
              end
              local key = pair[1].text
              local lm8_delta = neutral_r8_delta[key]
              if lm8_delta == nil then
                local batch_items = {pair[2], pair[1]}
                local batch_seen = {[pair[2].text] = true, [key] = true}
                if not neutral_batched then
                  neutral_batched = true
                  for _, it in ipairs(decoded) do
                    if it.reranked and it.words > first_info.words and not batch_seen[it.text] then
                      batch_seen[it.text] = true
                      batch_items[#batch_items + 1] = it
                    end
                  end
                end
                local norms = {}
                for i, it in ipairs(batch_items) do norms[i] = normalize(it.text) end
                local nr = mod.rerank("", norms)
                if not nr or #nr ~= #batch_items then return n6 end
                for i = 2, #batch_items do
                  neutral_r8_delta[batch_items[i].text] = (nr[i] - nr[1]) / m
                end
                lm8_delta = neutral_r8_delta[key]
              end
              local lm6_delta = n6[1] - n6[2]
              return {n6[2] + 0.65 * lm8_delta + 0.35 * lm6_delta, n6[2]}
            end
            local function standalone(item)
              return score_neutral_eff({item, first})
            end
            for _, item in ipairs(decoded) do
              if not seen_pool[item.text] then
                local admit = decision.eligible(baseline, item, standalone)
                if admit then
                  seen_pool[item.text] = true
                  gen_idx = gen_idx + 1
                  local cand = Candidate("sentence", seg_start, seg_end, item.text, "")
                  cand.preedit = first.preedit
                  ranked[#ranked + 1] = {cand = cand, idx = gen_idx, score = item.combined}
                end
              end
            end

            table.sort(ranked, function(a, b)
              if a.score ~= b.score then return a.score > b.score end
              return a.idx < b.idx
            end)
            -- Strong contextual support may surface a split that failed
            -- standalone admission. It still passes the same final decision.
            local best = decoded[1]
            if ranked[1].idx == 1 and not contextual_phrase and has_context and
                not seen_pool[best.text] and best.words > first_info.words and
                decision.contextual(best, original, first_info, m, true, score_neutral_eff) then
              local cand = Candidate("sentence", seg_start, seg_end, best.text, "")
              cand.preedit = first.preedit
              table.insert(ranked, 1, {cand = cand, idx = gen_idx + 1, score = best.combined})
            end
            local proposal = ranked[1]
            local text = proposal.cand.text
            local generated = proposal.idx > original_count
            local promote, reason, suppress = decision.choose(baseline, text, decoded_by_text[text], decoded, generated)
            if decision.observe and not has_protected then
              decision.observe(ctx, sub_input, baseline, decoded, text, reason)
            end
            -- Keep the reference selectable immediately after a generated win.
            if generated then
              local slot = promote and 2 or 1
              for pos = 2, #ranked do
                if ranked[pos].idx == 1 then
                  table.insert(ranked, slot, table.remove(ranked, pos))
                  break
                end
              end
            end
            if suppress then
              added = nbest_display_limit
              alternatives = nil
            end
            pool = {}
            for _, item in ipairs(ranked) do
              local generated = item.idx > original_count
              if not generated or added < nbest_display_limit then
                pool[#pool + 1] = item.cand
                if generated then added = added + 1 end
              end
            end
          end
        end
        -- When Rime's Stage-1 parse shattered complete syllables into extra
        -- abbreviations (e.g. fuzzy nasal/long-word absorption), compare a
        -- strictly cleaner syllable segmentation on the isolated mixed tree.
        if allow_mixed and is_sentence and mod.decode_mixed and (not handled_beam or mixed_info) then
          local orig_units = context.parse_pinyin_syllables(sub_input, (first_genuine or first).preedit, 2, 20)
          local alt_labels, alt_preedit = resegment_mixed(env, sub_input, orig_units)
          if alt_labels then
            local alt_m, alt_edges = build_alt_lattice(env, alt_labels, simplified, has_context)
            if alt_m and alt_edges and #alt_edges > 0 then
              local alt_decoded = mod.decode_mixed(ctx_str, alt_m, alt_edges, alt_mixed_beam_opts)
              local alt_winner = alt_decoded and alt_decoded[1]
              if alt_winner and alt_winner.text ~= first.text and not seen_pool[alt_winner.text] and
                  (alt_winner.end_score or -1e9) >= -4.5 then
                local orig_tail_len = mixed_info and mixed_info.tail_len or 2
                local orig_words = mixed_info and mixed_info.words
                if not orig_words then
                  local orig_sent = (first_genuine or first):to_sentence()
                  if orig_sent then
                    orig_words = #orig_sent.entrys
                    local last_entry = orig_sent.entrys[orig_words]
                    if last_entry then orig_tail_len = utf8.len(last_entry.text) or 2 end
                  end
                end
                if (alt_winner.tail_len >= 2 or orig_tail_len == 1) and
                    (not orig_words or alt_winner.words <= orig_words + 1) then
                  local ref
                  if mixed_decoded and mixed_info then
                    local ref_text = mixed_cand and mixed_cand.text or first.text
                    for _, item in ipairs(mixed_decoded) do
                      if item.text == ref_text then ref = item; break end
                    end
                    if not ref and ref_text == first.text then
                      local fs = score(ctx_str, {first})
                      local flm = fs and fs[1]
                      if flm then
                        ref = {
                          text = first.text,
                          lm = flm,
                          combined = flm + beam_opts.dict_weight * (mixed_info.dict_logq / mixed_m) -
                              beam_opts.word_penalty * (mixed_info.words / mixed_m),
                        }
                      end
                    end
                  else
                    local fs = score(ctx_str, {first})
                    local flm = fs and fs[1]
                    if flm then ref = {text = first.text, lm = flm} end
                  end
                  if ref and decision.resegmented(alt_winner, ref, alt_m, has_context, score_neutral) then
                    local alt_cand = Candidate("sentence", seg_start, seg_end, alt_winner.text, "")
                    alt_cand.preedit = alt_preedit
                    mixed_cand = alt_cand
                    handled_beam = true
                  end
                end
              end
            end
          end
        end
        if mixed_cand then
          table.insert(pool, 1, mixed_cand)
          seen_pool[mixed_cand.text] = true
          added = 1
        end
        -- Promotion and availability are separate decisions. Fill unused
        -- slots after the stock conversions with competitive complete paths.
        -- Use a whole-sentence gap so longer inputs do not admit more noise.
        if not has_context and m and m >= 5 and decoded and decoded[1] then
          for _, item in ipairs(decoded) do
            if added >= nbest_display_limit or
                (decoded[1].combined - item.combined) * m > 3.0 then break end
            if not seen_pool[item.text] and item.words <= first_info.words + 1 then
              local cand = Candidate("sentence", seg_start, seg_end, item.text, "")
              cand.preedit = first.preedit
              pool[#pool + 1] = cand
              seen_pool[item.text] = true
              added = added + 1
            end
          end
        end
      end

      if not handled_beam and not is_sentence and #pool >= 2 and has_context then
        rerank_pool()
      end
      if not handled_beam and is_sentence then
        local nbest = generate_nbest(env, sub_input, first_genuine or first, simplified)
        local prior, gap = {}, {}
        local rerank_list = {}
        for _, c in ipairs(pool) do rerank_list[#rerank_list + 1] = c end
        if nbest and #nbest > 0 then
          local best_q = nbest[1].logq
          for _, item in ipairs(nbest) do
            local nchars = math.max(1, utf8.len(item.text) or 1)
            prior[item.text] = (item.logq - best_q) / nchars
            if not seen_pool[item.text] and #rerank_list < 24 then
              seen_pool[item.text] = true
              local cand = Candidate("sentence", seg_start, seg_end, item.text, "")
              cand.preedit = first.preedit
              rerank_list[#rerank_list + 1] = cand
              gap[#rerank_list] = best_q - item.logq
            end
          end
        end

        if nbest and #rerank_list >= 2 then
          local scores = score(ctx_str, rerank_list)
          if scores and #scores == #rerank_list then
            local ranked = {}
            for i, c in ipairs(rerank_list) do
              if not gap[i] or gap[i] <= nbest_homophone_gap or scores[i] > scores[1] then
                local p = prior[c.text] or (i == 1 and -0.25 or -0.5)
                ranked[#ranked + 1] = {cand = c, idx = i, score = scores[i] + 0.08 * p}
              end
            end
            table.sort(ranked, function(a, b)
              if a.score ~= b.score then return a.score > b.score end
              return a.idx < b.idx
            end)
            local original_count = #pool
            pool = {}
            local added = 0
            for _, item in ipairs(ranked) do
              local generated = item.idx > original_count
              if not generated or added < nbest_display_limit then
                pool[#pool + 1] = item.cand
                if generated then added = added + 1 end
              end
            end
          end
        end
      end

      -- Non-lattice sentence paths (mixed-pinyin, typo, fallback nbest):
      -- refine the top-5 same-length visible candidates with 8x448.
      if rerank_ready and not lattice_refined and is_sentence and not has_protected and
          pool[1] and pool[1].comment ~= "finput_learned_word" and
          pool[1].comment ~= "finput_user_word" then
        local flen = utf8.len(pool[1].text) or 0
        if flen >= 3 then
          local slots, norms = {}, {}
          for i = 1, math.min(10, #pool) do
            local c = pool[i]
            if (utf8.len(c.text) or 0) == flen then
              slots[#slots + 1] = i
              norms[#norms + 1] = normalize(c.text)
              if #slots >= 4 then break end
            end
          end
          if #slots >= 2 then
            local rscores = mod.rerank(ctx_str, norms)
            local best_idx = decision.refine_menu(norms, rscores)
            if best_idx and best_idx > 1 then
              table.insert(pool, 1, table.remove(pool, slots[best_idx]))
            end
          end
        end
      end
    elseif smart and #pool >= 2 and has_context then
      rerank_pool()
    end

    if right ~= "" and not has_protected and #pool > 1 and not has_initials then use_suffix() end
    -- A protected word ahead of the pool keeps the visible first choice unchanged.
    if not has_protected and first and pool[1] and pool[1].text ~= first.text then
      pool[1] = mark_model(pool[1])
    end
    for _, c in ipairs(protected) do yield(c) end
    for _, c in ipairs(pool) do yield(c) end
    if alternatives then
      local visible = {}
      for _, c in ipairs(pool) do visible[c.text] = true end
      local added = 0
      for _, text in ipairs(alternatives) do
        if not visible[text] then
          local cand = Candidate("sentence", seg_start, seg_end, text, "")
          cand.preedit = first.preedit
          yield(cand)
          visible[text] = true
          added = added + 1
          if added == 3 then break end
        end
      end
    end
    for _, c in ipairs(overflow) do yield(c) end
  end

  for c in stream:iter() do
    if flushed then
      yield(c)
    elseif c.start == seg_start and c._end == seg_end then
      -- Keep literal alternatives selectable, outside the converted sentence pool.
      if passage and (c:get_genuine() or c).type == "finput_punctuation_raw" then
        overflow[#overflow + 1] = c
      elseif is_protected(c) then
        -- Only an initials collision can reorder protected candidates.
        -- Otherwise let Rime stop at the visible page, even for a shortcut
        -- matching hundreds of configured words.
        has_protected = true
        if exact_weights then
          protected[#protected + 1] = c
        else
          yield(c)
        end
      elseif #pool < pool_limit and has_cjk(c.text) then
        if not seen_pool[c.text] then
          seen_pool[c.text] = true
          pool[#pool + 1] = c
        else
          overflow[#overflow + 1] = c
        end
      else
        overflow[#overflow + 1] = c
        if #pool >= pool_limit then flush() end
      end
    else
      overflow[#overflow + 1] = c
      if #pool > 0 or #overflow >= 32 then flush() end
    end
  end

  if not flushed then flush() end
end

-- Decode a multi-word Chinese pinyin span (used by mixed-input clause conversion)
-- on the separate mixed LM workspace so it never evicts the main full-pinyin
-- KV-cache. Preserves user-dictionary personalizations by only promoting a
-- decoded path when stock script_translator matches the unpersonalized base.
local function decode_span(env, raw, first, simplified, left_context, limit)
  local mod = get_lm()
  if not mod or not mod.ready() then return nil end
  local decode = mod.decode_mixed or mod.decode
  if not decode or not first or not raw or #raw < 4 or #raw > 80 or not raw:match("^[a-z']+$") then
    return nil
  end
  local first_genuine = first:get_genuine() or first
  if first_genuine.type ~= "sentence" then return nil end
  -- If user_dict personalized this sentence relative to finput_base, keep
  -- the user's preferred surface first instead of overriding it with LM.
  local base = ensure_base(env)
  if base then
    local piece = Segment(0, #raw)
    piece.tags = Set({"abc"})
    local bstream = base:query(raw, piece)
    if bstream then
      for bc in bstream:iter() do
        if bc._end == #raw and bc.text ~= first.text then return nil end
        break
      end
    end
  end
  env.probes = env.probes or {}
  env.opencc = env.opencc or words.opencc_t2s()
  local ctx_str = left_context or ""
  local has_context = has_cjk(ctx_str)
  local m, edges, first_info = build_lattice(env, raw, first_genuine, simplified, false, false, has_context)
  if not m or not edges or #edges == 0 or first_info.abbreviated then return nil end
  local opts = has_context and beam_ctx_opts or beam_opts
  local decoded = decode(ctx_str, m, edges, opts)
  if not decoded or #decoded == 0 then return nil end
  local out, cap = {}, limit or 4
  for _, item in ipairs(decoded) do
    if item.text and item.text ~= "" then
      out[#out + 1] = item.text
      if #out >= cap then break end
    end
  end
  return #out > 0 and out or nil
end

return {filter = filter, get_lm = get_lm, decode_span = decode_span}
