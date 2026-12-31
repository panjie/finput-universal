-- Score existing Finput conversions with the local Japanese S9 model.
local context = require("finput_context")
local japanese = require("finput_japanese")
local mark_model = require("finput_model_mark")
local words = require("finput_words")
local model

local function get_model()
  if model ~= nil then return model end
  model = false
  local host = os.getenv("FINPUT_JA_LM_HOST")
  local loader = host and package.loadlib(host, "luaopen_finput_ja_lm")
  if loader then
    local ok, native = pcall(loader)
    if ok and type(native) == "table" and native.ready and native.score then model = native end
  end
  return model
end

local types = {finput_sentence=true, phrase=true, sentence=true}
local function japanese_char(cp)
  return (cp >= 0x3400 and cp <= 0x4dbf) or (cp >= 0x4e00 and cp <= 0x9fff) or
      (cp >= 0x3005 and cp <= 0x3007) or (cp >= 0x3041 and cp <= 0x3096) or
      (cp >= 0x30a1 and cp <= 0x30fa) or cp == 0x30fc
end

local function has_rerankable_text(text)
  if not text or text == "" then return false end
  for _, cp in utf8.codes(text) do
    if japanese_char(cp) or (cp >= 0x30 and cp <= 0x39) or
        (cp >= 0x41 and cp <= 0x5a) or (cp >= 0x61 and cp <= 0x7a) then
      return true
    end
  end
  return false
end

local function eligible(candidate, seg_start, seg_end, has_ctx, is_configured)
  if candidate.start ~= seg_start or candidate._end ~= seg_end then
    return false
  end
  local g = candidate:get_genuine()
  local kind = g and g.type or candidate.type
  local comment = candidate.comment
  if kind == "kana" then
    return has_ctx and japanese_char(utf8.codepoint(candidate.text) or 0)
  end
  if not has_rerankable_text(candidate.text) then
    return false
  end
  -- Protect explicit custom words, while letting learned base words yield to
  -- contextual reranking just like Chinese finput_zh_lm.lua does.
  if candidate.type == "finput_piece" then
    return comment == "" or
        (has_ctx and comment == "finput_learned_word" and not is_configured(candidate.text))
  end
  return types[kind] == true or
      (has_ctx and comment == "finput_learned_word" and kind == "finput_word" and
       not is_configured(candidate.text))
end

-- Opening brackets in a preceding punctuation segment (e.g. 手を + （ + furu,
-- or 「 + kisha...) sit syntactically outside the clause boundary; feeding a
-- bare trailing opening bracket into S9 breaks particle-verb and sentence-start
-- attention. Strip trailing opening brackets after sentence truncation.
local opening_brackets = {
  [0x28]=true,   [0x3c]=true,   [0x5b]=true,   [0x7b]=true,   -- ( < [ {
  [0x300c]=true, [0x300e]=true, [0x3010]=true, [0x3014]=true, -- 「 『 【 〔
  [0x3008]=true, [0x300a]=true, [0xff08]=true, [0xff3b]=true, -- 〈 《 （ ［
  [0xff1c]=true, [0xff5b]=true,                               -- ＜ ｛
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
  -- An explicit Latin conversion ends Japanese context. Intra-sentence Japanese
  -- punctuation (e.g. 、, ・, ，, ：) keeps context active.
  if japanese_char(cp) or (cp >= 0x3000 and cp <= 0x303f) or cp == 0x30fb or
      cp == 0xff09 or cp == 0xff0c or cp == 0xff1a or cp == 0xff1b or
      cp == 0xff3d or cp == 0xff5d then
    return recent
  end
  return ""
end

local function rerank(head, native, seg_start, seg_end, kana, recent, right, is_configured, tail, env, code)
  local has_ctx = recent ~= "" or right ~= ""
  tail = tail or ""
  local candidates, texts, slots, scored_texts = {}, {}, {}, {}
  for i, candidate in ipairs(head) do
    if eligible(candidate, seg_start, seg_end, has_ctx, is_configured) then
      local text = candidate.text
      if tail == "" or (#text > #tail and text:sub(-#tail) == tail) then
        local base_text = tail == "" and text or text:sub(1, #text - #tail)
        candidates[#candidates + 1] = candidate
        texts[#texts + 1] = base_text
        scored_texts[base_text] = true
        slots[#slots + 1] = i
        if #slots == 12 then break end
      end
    end
  end
  if #slots < 1 then return end
  local costs, best_text, best_cost = native.score(kana, recent, texts, true, right)
  -- Keep the original order if the leading candidate has no dictionary path.
  if not costs or #costs ~= #slots or costs[1] == math.huge then return end
  -- For short contextual readings, blend Context-PMI (neutral_cost - ctx_cost)
  -- so strong contextual evidence (e.g. 鉛筆を + 二本, 経費の + 精算) is not
  -- drowned out by a high-frequency standalone homophone's prior.
  local neutral_costs
  local pmi_alpha = 0.12
  local best_neutral = math.huge
  if has_ctx and #slots >= 2 and #kana <= 3 * 12 then
    neutral_costs = native.score(kana, "", texts, false)
    if neutral_costs and #neutral_costs == #slots then
      for _, nc in ipairs(neutral_costs) do
        if nc < best_neutral then best_neutral = nc end
      end
    else
      neutral_costs = nil
    end
  end
  local ranked, destinations = {}, {}
  -- Require a clear S9 advantage before overtaking the base engine's first
  -- choice so marginal score noise does not rewrite slot 1 and wear ⚡.
  local lead_margin = has_ctx and 200 or 300
  local function adjusted_cost(i, cost)
    local nc = neutral_costs and neutral_costs[i]
    if nc and nc < math.huge and nc <= best_neutral + 5000 then
      return cost - pmi_alpha * (nc - cost)
    end
    return cost
  end
  local best_context = math.min(table.unpack(costs))
  local raw_costs = {}
  local history
  local best_existing = costs[1] - lead_margin
  for i, cost in ipairs(costs) do
    if cost < math.huge then
      raw_costs[texts[i]] = cost
      local raw_effective = i == 1 and (cost - lead_margin) or cost
      if raw_effective < best_existing then best_existing = raw_effective end
      local adj = adjusted_cost(i, cost)
      if has_ctx and cost - best_context < 750 then
        local item
        if candidates[i].comment == "finput_learned_word" then
          history = history or words.history_for("finput_ja", code)
          item = history(texts[i])
        end
        adj = adj - 750 * context.preference(env.committed, env.engine.context,
            texts[i], item, (cost - best_context) / 750)
      end
      local effective = i == 1 and (adj - lead_margin) or adj
      ranked[#ranked + 1] = {candidate=candidates[i], cost=effective, index=i}
      destinations[#destinations + 1] = slots[i]
    end
  end
  if #ranked >= 2 then
    table.sort(ranked, function(a, b)
      if a.cost ~= b.cost then return a.cost < b.cost end
      return a.index < b.index
    end)
    for i, item in ipairs(ranked) do
      head[destinations[i]] = item.candidate
    end
  end
  -- If S9's unrestricted Viterbi optimal path on the already-scored lattice
  -- clearly beats both the base leader and all top-12 candidates, inject it
  -- ahead of the first eligible slot without discarding any existing candidate.
  local ref_cost = best_context
  local leader = candidates[1]
  local leader_genuine = leader:get_genuine()
  local is_piece = (leader_genuine and leader_genuine.type or leader.type) == "finput_piece"
  local synth_margin = has_ctx and 300 or 500
  if best_text and best_text ~= "" and (has_ctx or best_text ~= kana) and not scored_texts[best_text] and
      best_cost and best_cost < math.huge and
      best_cost + synth_margin < costs[1] and best_cost < best_existing then
    local synth_text = best_text .. tail
    local insert_at = destinations[1]
    local already_ahead = false
    for i = 1, insert_at - 1 do
      if head[i].text == synth_text then already_ahead = true; break end
    end
    if not already_ahead then
      local synth = Candidate(is_piece and "finput_piece" or "finput_sentence", seg_start, seg_end, synth_text, "")
      if is_piece then synth.quality = 20000 end
      synth.preedit = (leader.preedit == leader.text) and synth_text or leader.preedit
      for i = #head, insert_at, -1 do
        if head[i].text == synth_text then table.remove(head, i) end
      end
      table.insert(head, insert_at, synth)
      raw_costs[best_text] = best_cost
      if best_cost < ref_cost then ref_cost = best_cost end
    end
  end
  -- A synthesized sentence can still displace the highest-scoring existing choice.
  if slots[1] == 1 and head[1].text ~= candidates[1].text then
    head[1] = mark_model(head[1])
  end
  -- JapaneseLattice::sentence already narrows multi-token paths to a
  -- 1200-cost window through 18 kana. Give those paths room for alternate
  -- spellings and homophones after scoring, up to the lattice's eight paths.
  -- Longer readings use a wider lattice and need stricter noise suppression.
  local short_reading = #kana <= 18 * 3
  local sentence_prune_gap = short_reading and 5000 or 2000
  local sentence_max = short_reading and 8 or 3
  if not is_piece and #kana >= 24 and ref_cost < math.huge then
    local kept, sentence_count = {}, 0
    for i, candidate in ipairs(head) do
      local g = candidate:get_genuine()
      local kind = g and g.type or candidate.type
      local is_sentence = kind == "finput_sentence" and candidate.start == seg_start and candidate._end == seg_end
      if i == 1 or not is_sentence or candidate.comment ~= "" then
        kept[#kept + 1] = candidate
        if is_sentence then sentence_count = sentence_count + 1 end
      else
        local text = candidate.text
        local base_text = (tail ~= "" and #text > #tail and text:sub(-#tail) == tail)
            and text:sub(1, #text - #tail) or text
        local sc = raw_costs[base_text]
        if sentence_count < sentence_max and (sc == nil or sc - ref_cost <= sentence_prune_gap) then
          kept[#kept + 1] = candidate
          sentence_count = sentence_count + 1
        end
      end
    end
    for i = 1, #head do head[i] = kept[i] end
  end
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
  local seg = ctx.composition:back()
  local input = ctx.input
  local seg_start = seg and seg.start or 0
  local seg_end = seg and seg._end or #input
  local sub_input = seg and input:sub(seg_start + 1, seg_end) or ""
  local code = ctx:get_property("finput_segment_code")
  local lookup_code = code ~= "" and code or sub_input
  if ctx:get_option("finput_rerank") and not ctx:get_option("ascii_mode") and
      seg and seg:has_tag("abc") and
      seg_end == #input and lookup_code:match("^[a-z'_-]+$") and
      ctx:get_property("finput_segment_override") == "" and
      not japanese.pending_split(ctx) then
    -- Use the active span's reading and any converted/confirmed clauses to its left.
    local prefix = context.segment_left(ctx, ctx:get_property("finput_segment_layout"))
    if seg_start > 0 and ctx.composition.toSegmentation then
      local segs = ctx.composition:toSegmentation()
      local parts = {}
      for i = 0, segs.size - 2 do
        local part = segs:get_at(i)
        local chosen = part and part:get_selected_candidate()
        if chosen and chosen.text then parts[#parts + 1] = chosen.text end
      end
      if #parts > 0 then prefix = table.concat(parts) .. prefix end
    end
    local recent = active_sentence_context(context.get(env.committed, ctx) .. prefix)
    local right = seg_end == #ctx.input and context.following(ctx, true) or ""
    local native = get_model()
    if native and native.ready() then
      local kana = japanese.reading(lookup_code)
      local tail = ""
      if kana:find("[ -~]") then
        local done_kana, tail_ascii = japanese.split_trailing_romaji(kana)
        if done_kana and lookup_code:sub(-#tail_ascii) == tail_ascii then
          kana = done_kana
          tail = tail_ascii
        end
      end
      if #kana <= 3 * 64 and not kana:find("[ -~]") then
        local config_code = tail ~= "" and lookup_code:sub(1, #lookup_code - #tail) or lookup_code
        local configured
        local function is_configured(text)
          configured = configured or words.configured_words(env.engine.schema, config_code)
          local base = tail ~= "" and #text > #tail and text:sub(-#tail) == tail and text:sub(1, #text - #tail) or text
          return configured[base] == true
        end
        local head, flushed = {}, false
        local function flush()
          flushed = true
          rerank(head, native, seg_start, seg_end, kana, recent, tail == "" and right or "", is_configured, tail, env, config_code)
          for _, candidate in ipairs(head) do yield(candidate) end
        end
        for candidate in stream:iter() do
          if flushed then
            yield(candidate)
          else
            head[#head + 1] = candidate
            if #head == 24 then flush() end
          end
        end
        if not flushed then flush() end
        return
      end
    end
  end
  for candidate in stream:iter() do yield(candidate) end
end

-- Continuous punctuation is one outer candidate. Score the inner reading
-- before combining it with marks, using the same model and context as plain kana.
local function rank_clause(head, raw, env, sealed)
  local native = get_model()
  if not native or not native.ready() then return end
  local kana = japanese.reading(raw)
  if #kana > 3 * 64 or kana:find("[ -~]") then return end
  local ctx = env.engine.context
  local recent = active_sentence_context(context.get(env.committed, ctx))
  local right = not sealed and context.following(ctx, true) or ""
  local custom
  local function configured(text)
    custom = custom or words.configured_words(env.engine.schema, raw)
    return custom[text] == true
  end
  rerank(head, native, 0, #raw, kana, recent, right, configured, "", env, raw)
end

return {filter=filter, rank_clause=rank_clause}
