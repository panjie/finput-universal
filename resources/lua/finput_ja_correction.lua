-- Romaji keystroke typo correction for Japanese using the shared QWERTY model,
-- the native FJA1 lattice, and optional S9 neural context refinement.
local context = require("finput_context")
local convert_sentence = require("finput_sentence")
local lexicon = require("finput_en_lexicon")
local japanese = require("finput_japanese")
local mark_model = require("finput_model_mark")
local typo = require("finput_typo")
local words = require("finput_words")

local native_lm
local function get_ja_lm()
  if native_lm ~= nil then return native_lm end
  native_lm = false
  local host = os.getenv("FINPUT_JA_LM_HOST")
  local loader = host and package.loadlib(host, "luaopen_finput_ja_lm")
  if loader then
    local ok, mod = pcall(loader)
    if ok and type(mod) == "table" and mod.ready and mod.convert then native_lm = mod end
  end
  return native_lm
end

local function japanese_char(cp)
  return (cp >= 0x3400 and cp <= 0x4dbf) or (cp >= 0x4e00 and cp <= 0x9fff) or
      (cp >= 0x3005 and cp <= 0x3007) or (cp >= 0x3041 and cp <= 0x3096) or
      (cp >= 0x30a1 and cp <= 0x30fa) or cp == 0x30fc
end

local opening_brackets = {
  [0x28]=true,   [0x3c]=true,   [0x5b]=true,   [0x7b]=true,
  [0x300c]=true, [0x300e]=true, [0x3010]=true, [0x3014]=true,
  [0x3008]=true, [0x300a]=true, [0xff08]=true, [0xff3b]=true,
  [0xff1c]=true, [0xff5b]=true,
}

local function active_sentence_context(recent)
  if not recent or recent == "" then return "" end
  local cut = 0
  for pos, cp in utf8.codes(recent) do
    if cp == 0x3002 or cp == 0xff01 or cp == 0xff1f or cp == 0x0a then
      cut = pos + #utf8.char(cp) - 1
    end
  end
  if cut > 0 then recent = recent:sub(cut + 1) end
  while recent ~= "" do
    local tail = utf8.offset(recent, -1)
    if not tail then return "" end
    local cp = utf8.codepoint(recent, tail)
    if opening_brackets[cp] then
      recent = recent:sub(1, tail - 1)
    else
      break
    end
  end
  local tail = utf8.offset(recent, -1)
  if not tail then return "" end
  local cp = utf8.codepoint(recent, tail)
  if japanese_char(cp) or (cp >= 0x3000 and cp <= 0x303f) or cp == 0x30fb or
      cp == 0xff09 or cp == 0xff0c or cp == 0xff1a or cp == 0xff1b or
      cp == 0xff3d or cp == 0xff5d then
    return recent
  end
  return ""
end

-- Inspect decoded romaji units to classify whether the input is:
--   "broken": stray ASCII in the middle, or an impossible trailing cluster
--   "typing": only a valid unfinished romaji prefix at the very end (skip!)
--   "complete": valid kana with no stray ASCII
local function classify(input)
  local units = {}
  local kana, _, pending_n = japanese.reading(input, units)
  local first_bad, last_bad
  local offset = 1
  local trailing_start, trailing_ascii = nil, nil
  for idx, unit in ipairs(units) do
    local u_start, u_end = offset, offset + #unit.raw - 1
    offset = u_end + 1
    if unit.label:find("[ -~]") then
      if not first_bad then first_bad = u_start end
      last_bad = u_end
      if not trailing_start then trailing_start = idx end
    else
      trailing_start = nil
    end
  end
  if not first_bad then
    return "complete", kana, pending_n, nil, nil, units
  end
  if trailing_start then
    local parts = {}
    for idx = trailing_start, #units do parts[#parts + 1] = units[idx].raw end
    trailing_ascii = table.concat(parts)
    if japanese.is_romaji_prefix(trailing_ascii) then
      return "typing", kana, pending_n
    end
  end
  return "broken", kana, pending_n, first_bad, last_bad, units
end

-- Check that a repaired romaji string decodes cleanly to complete kana.
local function decode_complete_kana(flat)
  local kana = japanese.reading(flat)
  if kana == "" or kana:find("[ -~]") then return nil end
  local len = utf8.len(kana)
  if not len or len < 2 or len > 64 then return nil end
  return kana, len
end

-- Optionally refine the lattice's top surface using the local S9 model + context.
local function refine_with_s9(ctx, env, kana, draft)
  if not ctx:get_option("finput_rerank") then return draft end
  local native = get_ja_lm()
  if not native or not native.ready() then return draft end
  local recent = active_sentence_context(context.get(env.committed, ctx))
  if recent == "" and (utf8.len(kana) or 0) < 6 then return draft end
  local text, best, draft_cost = native.convert(kana, recent, draft)
  if text and text ~= draft and best and draft_cost and best + 300 < draft_cost then
    return text
  end
  return draft
end

local function is_configured_word(schema, input, text)
  return words.configured_words(schema, input)[text] == true
end

local function find_broken_correction(env, ctx, input, first_bad, last_bad, seen)
  -- A single edit cannot fix two broken positions more than 8 bytes apart.
  if last_bad - first_bad > 8 then return nil end
  local decoded = {}
  local function accept(flat)
    local kana, klen = decode_complete_kana(flat)
    if not kana then return false end
    decoded[flat] = {kana = kana, klen = klen}
    return true
  end
  local opts = {
    min_len = 4,
    insert_chars = "aiueon",
    accept = accept,
    max_results = 24,
    -- Any single edit outside [first_bad - 4, last_bad + 4] cannot alter the
    -- romaji syllable decoding of the broken range (max romaji syllable is 4 chars).
    window_start = math.max(1, first_bad - 4),
    window_end = math.min(#input, last_bad + 4),
  }
  local variants = typo.raw_variants(input, opts)
  local best, evaluated, seen_kana = nil, 0, {}
  local tail_without_first = input:sub(2)
  for _, edit in ipairs(variants) do
    -- Never drop a non-duplicate leading consonant (e.g. English onset clusters
    -- like state/score/frame/cmake turning into tate/kore/rame/make).
    local info = not (edit.kind == "delete" and edit.flat == tail_without_first) and decoded[edit.flat]
    if info and not seen_kana[info.kana] then
      local canonical = japanese.kana_code(info.kana)
      if canonical and #canonical <= 80 then
        seen_kana[info.kana] = true
        evaluated = evaluated + 1
        local texts, exact, cost = convert_sentence(info.kana, {})
        local text = texts and texts[1]
        if text and cost and not seen[text] and
            words.native_visible(env.engine.schema.schema_id, canonical, text) then
          local is_exact = exact and exact[text] == true
          local max_cost = 5500 + info.klen * 1800
          if is_exact or (cost <= max_cost and text ~= info.kana) then
            local score = cost + edit.cost * 3000 - (is_exact and 1200 or 0)
            if not best or score < best.score then
              best = {text = text, kana = info.kana, code = canonical, score = score}
            end
          end
        end
        if evaluated >= 10 then break end
      end
    end
  end
  if not best then return nil end
  best.text = refine_with_s9(ctx, env, best.kana, best.text)
  if seen[best.text] or not words.native_visible(env.engine.schema.schema_id, best.code, best.text) then
    return nil
  end
  return best
end

local function find_complete_correction(env, ctx, input, kana, head, seen)
  if #input < 6 or #input > 16 or input:find("['-]") then return nil end
  local klen = utf8.len(kana)
  if not klen or klen < 4 or klen > 10 then return nil end
  local g = head:get_genuine() or head
  if g.type == "finput_word" or g.type == "user_phrase" or head.comment == "finput_learned_word" then
    return nil
  end
  local _, orig_exact, orig_cost = convert_sentence(kana, {})
  -- Never second-guess a direct dictionary entry or an already natural phrase.
  if not orig_cost or (orig_exact and next(orig_exact)) or orig_cost <= 3000 + klen * 900 then
    return nil
  end

  local decoded = {}
  local function accept(flat)
    local v_kana = decode_complete_kana(flat)
    if not v_kana or v_kana == kana then return false end
    decoded[flat] = {kana = v_kana}
    return true
  end
  local variants = typo.raw_variants(input, {min_len = 5, accept = accept, max_results = 24})
  local best, evaluated, seen_kana = nil, 0, {[kana] = true}
  for _, edit in ipairs(variants) do
    local info = decoded[edit.flat]
    if info and not seen_kana[info.kana] then
      local canonical = japanese.kana_code(info.kana)
      if canonical and #canonical <= 80 then
        seen_kana[info.kana] = true
        evaluated = evaluated + 1
        local texts, exact, cost = convert_sentence(info.kana, {})
        local text = texts and texts[1]
        if text and cost and exact and next(exact) and not seen[text] and
            words.native_visible(env.engine.schema.schema_id, canonical, text) then
          local threshold = cost + 3200 + edit.cost * 2500
          if threshold < orig_cost then
            local score = cost + edit.cost * 2500
            if not best or score < best.score then
              best = {text = text, kana = info.kana, code = canonical, score = score}
            end
          end
        end
        if evaluated >= 10 then break end
      end
    end
  end
  if not best then return nil end
  best.text = refine_with_s9(ctx, env, best.kana, best.text)
  if seen[best.text] or not words.native_visible(env.engine.schema.schema_id, best.code, best.text) then
    return nil
  end
  return best
end

-- Voicing and semi-voicing confusion table for local sentence-level repair.
local kana_voicing = {}
do
  local function link(a, b)
    kana_voicing[a] = kana_voicing[a] or {}
    kana_voicing[b] = kana_voicing[b] or {}
    kana_voicing[a][#kana_voicing[a] + 1] = b
    kana_voicing[b][#kana_voicing[b] + 1] = a
  end
  for _, pair in ipairs({
    {"かきくけこ", "がぎぐげご"},
    {"さしすせそ", "ざじずぜぞ"},
    {"たちつてと", "だぢづでど"},
    {"はひふへほ", "ばびぶべぼ"},
    {"はひふへほ", "ぱぴぷぺぽ"},
    {"ばびぶべぼ", "ぱぴぷぺぽ"},
  }) do
    for i = 1, #pair[1], 3 do
      link(pair[1]:sub(i, i + 2), pair[2]:sub(i, i + 2))
    end
  end
end

-- Long-sentence complete-kana correction: localize high-cost spans in the
-- FJA1 lattice, explore voicing flips and local QWERTY typos strictly within
-- those spans, and verify significant improvement with FJA1 + S9.
local function find_sentence_correction(env, ctx, input, kana, units, head, seen)
  local klen = utf8.len(kana)
  if not klen or klen < 6 or klen > 36 then return nil end
  local g = head:get_genuine() or head
  if g.type == "finput_word" or g.type == "user_phrase" or head.comment == "finput_learned_word" then
    return nil
  end
  local native = get_ja_lm()
  if not native or not native.lattice_ready or not native.lattice_ready() or
      not native.sentence_spans or not native.eval_variants then
    return nil
  end
  local orig_cost, orig_surface, has_exact, spans = native.sentence_spans(kana)
  if not orig_cost or has_exact or not spans or #spans < 2 then return nil end

  local suspects = {}
  for i = 1, #spans do
    local sp = spans[i]
    local slen = sp.finish - sp.start + 1
    if sp.cost >= 5500 or (sp.cost / math.max(1, slen)) >= 3200 then
      suspects[#suspects + 1] = {start = sp.start, finish = sp.finish, score = sp.cost}
    end
    if i < #spans then
      local nxt = spans[i + 1]
      local plen = nxt.finish - sp.start + 1
      local pcost = sp.cost + nxt.cost
      if plen <= 6 and (pcost >= 9000 or (pcost / math.max(1, plen)) >= 2400) then
        suspects[#suspects + 1] = {start = sp.start, finish = nxt.finish, score = pcost}
      end
    end
  end
  if #suspects == 0 then return nil end
  table.sort(suspects, function(a, b) return a.score > b.score end)

  local focus_pos, focus_set = {}, {}
  for s = 1, math.min(2, #suspects) do
    for p = suspects[s].start, suspects[s].finish do
      if not focus_set[p] then
        focus_set[p] = true
        focus_pos[#focus_pos + 1] = p
      end
    end
  end

  local chars = {}
  for _, cp in utf8.codes(kana) do chars[#chars + 1] = utf8.char(cp) end
  local seen_kana = {[kana] = true}
  local var_kanas, var_pens = {}, {}
  local function add_variant(vk, pen)
    if not vk or vk == "" or seen_kana[vk] or #var_kanas >= 32 then return end
    seen_kana[vk] = true
    var_kanas[#var_kanas + 1] = vk
    var_pens[#var_pens + 1] = pen
  end

  -- 1. Voicing / semi-voicing flips inside the high-cost spans.
  for _, p in ipairs(focus_pos) do
    local alts = kana_voicing[chars[p]]
    if alts then
      local orig_ch = chars[p]
      for _, rep in ipairs(alts) do
        chars[p] = rep
        add_variant(table.concat(chars), 600)
      end
      chars[p] = orig_ch
    end
  end

  -- 2. Local romaji key-bounce dedup, adjacent swap, and QWERTY neighbor
  --    substitutions restricted to units overlapping the high-cost spans.
  if units and #var_kanas < 32 then
    local r_off, k_off = 1, 1
    for _, u in ipairs(units) do
      local r_start, r_end = r_off, r_off + #u.raw - 1
      local u_klen = utf8.len(u.label) or 0
      local k_start, k_end = k_off, k_off + u_klen - 1
      r_off = r_end + 1
      k_off = k_end + 1
      local in_focus = false
      for kp = k_start, k_end do
        if focus_set[kp] then in_focus = true; break end
      end
      if in_focus then
        for rp = r_start, r_end do
          local ch = input:sub(rp, rp)
          if ch:match("^[a-z]$") then
            if rp > 1 and ch == input:sub(rp - 1, rp - 1) then
              local vk = decode_complete_kana(input:sub(1, rp - 1) .. input:sub(rp + 1))
              add_variant(vk, 300)
            elseif rp < #input and ch == input:sub(rp + 1, rp + 1) then
              local vk = decode_complete_kana(input:sub(1, rp - 1) .. input:sub(rp + 1))
              add_variant(vk, 300)
            end
            if rp < #input then
              local nx = input:sub(rp + 1, rp + 1)
              if nx ~= ch and nx:match("^[a-z]$") then
                local vk = decode_complete_kana(input:sub(1, rp - 1) .. nx .. ch .. input:sub(rp + 2))
                add_variant(vk, 450)
              end
            end
            local nearby = not ch:match("^[aiueo]$") and typo.neighbors[ch]
            if nearby then
              local before, after = input:sub(1, rp - 1), input:sub(rp + 1)
              for _, item in ipairs(nearby) do
                if not item.key:match("^[aiueo]$") then
                  local vk = decode_complete_kana(before .. item.key .. after)
                  add_variant(vk, math.floor(item.cost * 2000))
                  if #var_kanas >= 32 then break end
                end
              end
            end
          end
          if #var_kanas >= 32 then break end
        end
      end
      if #var_kanas >= 32 then break end
    end
  end

  if #var_kanas == 0 then return nil end

  local best_idx, best_raw_cost, best_surface =
      native.eval_variants(var_kanas, var_pens, orig_cost - 2200, orig_cost - 3100)
  if not best_idx then return nil end
  local raw_lat_gain = orig_cost - best_raw_cost
  if raw_lat_gain < 3100 then return nil end

  local best_kana = var_kanas[best_idx]
  local canonical = japanese.kana_code(best_kana)
  if not canonical or #canonical > 80 then return nil end

  local final_text = best_surface
  local s9_ready = ctx:get_option("finput_rerank") and native.ready and native.ready()
  local promote = false
  if s9_ready then
    local recent = active_sentence_context(context.get(env.committed, ctx))
    local orig_s9_text, orig_s9_best = native.convert(kana, recent, orig_surface)
    local fix_s9_text, fix_s9_best = native.convert(best_kana, recent, best_surface)
    if not orig_s9_best or not fix_s9_best then return nil end
    local s9_gain = orig_s9_best - fix_s9_best
    if s9_gain < 2000 then return nil end
    if fix_s9_text and fix_s9_text ~= "" then final_text = fix_s9_text end
    if orig_s9_text and final_text == orig_s9_text then return nil end
    promote = (s9_gain >= 4000) or (raw_lat_gain >= 5000)
  else
    if raw_lat_gain < 3600 then return nil end
    promote = raw_lat_gain >= 4500
  end

  if final_text == orig_surface or final_text == head.text or seen[final_text] then
    return nil
  end
  if not words.native_visible(env.engine.schema.schema_id, canonical, final_text) then
    return nil
  end
  return {text = final_text, kana = best_kana, code = canonical, promote = promote}
end

local filter = {}

function filter.init(env)
  env.committed = context.init(env.engine.context)
end

function filter.fini(env)
  context.fini(env.committed)
end

function filter.func(stream, env)
  local ctx = env.engine.context
  local input, seg = ctx.input, ctx.composition:back()
  local page = env.engine.schema.page_size
  local enabled = ctx:get_option("finput_ja_correction") and not ctx:get_option("ascii_mode") and
      page > 1 and #input >= 4 and #input <= 64 and
      input:match("^[a-z][a-z'-]*[a-z-]$") and
      seg and seg.start == 0 and seg._end == #input and seg:has_tag("abc") and
      ctx.caret_pos == #input and ctx:get_property("finput_segment_layout") == "" and
      not japanese.pending_split(ctx) and
      ctx:get_property("finput_ja_alphabet") ~= input and
      ctx:get_property("finput_ja_katakana") ~= input and
      ctx:get_property("finput_ja_hiragana") ~= input and
      not (ctx:get_option("finput_english_mixed") and lexicon.lookup(input))

  if not enabled then
    for candidate in stream:iter() do yield(candidate) end
    return
  end

  local mode, kana, pending_n, first_bad, last_bad, units = classify(input)
  if mode == "typing" or (mode == "complete" and pending_n) then
    for candidate in stream:iter() do yield(candidate) end
    return
  end

  local head, seen = {}, {}
  local suggestion
  local function flush()
    local first = head[1]
    if not first or first.type == "finput_alphabet" or
        is_configured_word(env.engine.schema, input, first.text) then
      for _, c in ipairs(head) do yield(c) end
      return
    end
    local best
    if mode == "broken" then
      best = find_broken_correction(env, ctx, input, first_bad, last_bad, seen)
    else
      best = find_complete_correction(env, ctx, input, kana, first, seen)
      if not best then
        best = find_sentence_correction(env, ctx, input, kana, units, first, seen)
      end
    end
    if best then
      local cycling = ctx:get_property("finput_ja_conversion") == input
      local cand = Candidate(words.correction, 0, #input, best.text, words.correction .. ":" .. best.code)
      cand.preedit = cycling and best.text or first.preedit
      suggestion = mark_model(cand)
    end
    -- Broken romaji and high-confidence long-sentence repairs lead at slot 1
    -- so Space converts directly; Enter without Space still commits the raw
    -- reading. Short single-word complete-kana edits stay behind slot 1.
    local keep = (mode == "broken" or (best and best.promote)) and 0 or math.min(1, page - 1, #head)
    for i = 1, keep do yield(head[i]) end
    if suggestion then yield(suggestion) end
    for i = keep + 1, #head do yield(head[i]) end
  end

  local buffered = true
  for candidate in stream:iter() do
    if buffered then
      head[#head + 1] = candidate
      seen[candidate.text] = true
      if #head >= page then
        flush()
        buffered = false
      end
    elseif not suggestion or candidate.text ~= suggestion.text then
      yield(candidate)
    end
  end
  if buffered and #head > 0 then flush() end
end

return {filter = filter}
