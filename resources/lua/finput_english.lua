-- Collision-aware lowercase English mixed-input filter for Chinese and Japanese.
-- Lexicon access lives in finput_en_lexicon.lua; Chinese embedded-English
-- promotion lives in finput_zh_mixed.lua.
local lexicon = require("finput_en_lexicon")
local M = {lookup = lexicon.lookup}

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

local function is_broken_chinese(env, input, first)
  if not first then return true end
  if first.start ~= 0 or first._end < #input then return true end
  local g = first:get_genuine() or first
  if g.type ~= "sentence" then return false end
  local sentence = g:to_sentence()
  if not sentence then return false end
  env.reader = env.reader or Memory(env.engine, env.engine.schema, "finput_base")
  local reading = env.reader:decode(sentence.entry.code)
  local pre = (g.preedit or ""):gsub("ü", "v")
  local pre_units = {}
  for label in pre:gmatch("[a-z]+") do pre_units[#pre_units + 1] = label end
  if #pre_units ~= #reading then return true end
  for i = 1, #reading do
    if pre_units[i] ~= reading[i] then return true end
  end
  return false
end

local function is_broken_japanese(first)
  if not first then return true end
  local text = first.text or ""
  -- Ignore a single trailing 'n' (e.g. にほn while typing nihon).
  local stripped = text:gsub("n$", "")
  return stripped:find("[A-Za-z]") ~= nil
end

local filter = {}

function filter.init(env)
  env.japanese = env.engine.schema.schema_id == "finput_ja"
  lexicon.load()
  if env.japanese then
    env.ja = require("finput_japanese")
    env.ja_mixed = require("finput_ja_mixed")
  else
    env.zh_mixed = require("finput_zh_mixed")
  end
end

function filter.fini(env)
  if env.reader then env.reader:disconnect() end
end

function filter.func(stream, env)
  local ctx = env.engine.context
  local input = ctx.input
  local seg = ctx.composition:back()
  -- Ctrl+K in Chinese asks for the letters exactly as typed. Tab segmentation
  -- keeps its own per-clause override, so only the whole composition is served here.
  if not env.japanese then
    local typed = env.zh_mixed.alphabet_candidate(ctx, seg)
    if typed then yield(typed) end
  end
  local word = ctx:get_option("finput_english_mixed") and not ctx:get_option("ascii_mode") and
      seg and seg.start == 0 and seg._end == #input and seg:has_tag("abc") and
      ctx.caret_pos == #input and ctx:get_property("finput_segment_layout") == "" and
      (not env.japanese or (not env.ja.pending_split(ctx) and
          ctx:get_property("finput_ja_alphabet") ~= input and
          ctx:get_property("finput_ja_katakana") ~= input and
          ctx:get_property("finput_ja_hiragana") ~= input)) and
      lexicon.lookup(input)
  if not word then
    local lower_pat = env.japanese and "^[a-z'_-]+$" or "^[a-z']+$"
    if input:match(lower_pat) and seg and seg.start == 0 and
        seg._end == #input and seg:has_tag("abc") and ctx.caret_pos == #input then
      local head = {}
      for c in stream:iter() do
        head[#head + 1] = c
        if #head >= 6 then break end
      end
      local promoter = env.japanese and env.ja_mixed or env.zh_mixed
      local candidate = promoter.promote_lowercase(env, input, head)
      if candidate then
        local promoted = Candidate("finput_alphabet", 0, #input, candidate.text, "")
        promoted.preedit = candidate.preedit or input
        yield(promoted)
      end
      for _, c in ipairs(head) do yield(c) end
      for c in stream:iter() do yield(c) end
      return
    end
    for c in stream:iter() do yield(c) end
    return
  end

  local head = {}
  for c in stream:iter() do
    head[#head + 1] = c
    if #head >= 6 then break end
  end

  local protected = is_protected_user_word(head[1], #input)
  local trailing_romaji = env.japanese and
      env.ja.split_trailing_romaji((env.ja.reading(input))) ~= nil
  local broken = not protected and not trailing_romaji and (
      (env.japanese and is_broken_japanese(head[1])) or
      (not env.japanese and is_broken_chinese(env, input, head[1])))

  local cycling = env.japanese and ctx:get_property("finput_ja_conversion") == input
  local base_preedit = head[1] and head[1].preedit or input

  local function make_candidate(text)
    local cand = Candidate("finput_alphabet", 0, #input, text, "")
    if env.japanese then
      cand.preedit = (broken or cycling) and text or base_preedit
    else
      cand.preedit = input
    end
    return cand
  end

  local en_cands = {make_candidate(word)}
  if word ~= input then
    en_cands[#en_cands + 1] = make_candidate(input)
  end

  local seen = {}
  local function emit(cand)
    if not seen[cand.text] then
      seen[cand.text] = true
      yield(cand)
    end
  end

  local function emit_en()
    for _, cand in ipairs(en_cands) do emit(cand) end
  end

  local keep = 0
  if trailing_romaji then
    -- Keep the Japanese stream ahead of English while the last syllable is still being typed.
    keep = #head
  elseif not broken then
    keep = math.min(2, #head)
  end
  for i = 1, keep do emit(head[i]) end
  if not trailing_romaji then emit_en() end
  for i = keep + 1, #head do emit(head[i]) end
  for cand in stream:iter() do
    if not seen[cand.text] then yield(cand) end
  end
  if trailing_romaji then emit_en() end
end

M.filter = filter
return M
