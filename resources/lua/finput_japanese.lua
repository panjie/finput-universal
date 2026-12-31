-- Keep the reading editable while offering dictionary candidates as the user types.
local syllables, roman = {}, {}
-- Readings come from the one table shared with the dictionary builder.
for _, row in ipairs(require("finput_kana")) do
  local next_key = row[1]:gmatch("%S+")
  for value in row[2]:gmatch("%S+") do
    local key = next_key()
    syllables[key] = value
    roman[value] = key
  end
end
-- Alternative spellings only add syllables; every kana keeps the reading above.
local function alias(keys, kana)
  local next_key = keys:gmatch("%S+")
  for value in kana:gmatch("%S+") do syllables[next_key()] = value end
end
alias("si ti tu hu zi whi whe xn ye sye tye zye jye", "し ち つ ふ じ うぃ うぇ ん いぇ しぇ ちぇ じぇ じぇ")
for prefix, base in pairs({sy="し",ty="ち",zy="じ",jy="じ"}) do
  for vowel, tail in pairs({a="ゃ",u="ゅ",o="ょ"}) do syllables[prefix..vowel] = base..tail end
end
for _, prefix in ipairs({"x","l","_"}) do
  for code, kana in pairs({a="ぁ",i="ぃ",u="ぅ",e="ぇ",o="ぉ",ya="ゃ",yu="ゅ",yo="ょ",tu="っ",tsu="っ"}) do
    syllables[prefix..code] = kana
  end
end
local strict_syllables = {}
for _, row in ipairs(require("finput_kana")) do
  local next_key = row[1]:gmatch("%S+")
  for value in row[2]:gmatch("%S+") do
    local key = next_key()
    if not key:match("^[xl_]") then strict_syllables[key] = value end
  end
end
for _, pair in ipairs({
  {"si","し"},{"ti","ち"},{"tu","つ"},{"hu","ふ"},{"zi","じ"},
  {"whi","うぃ"},{"whe","うぇ"},{"ye","いぇ"},
  {"sye","しぇ"},{"tye","ちぇ"},{"zye","じぇ"},{"jye","じぇ"},
}) do
  strict_syllables[pair[1]] = pair[2]
end
for prefix, base in pairs({sy="し",ty="ち",zy="じ",jy="じ"}) do
  for vowel, tail in pairs({a="ゃ",u="ゅ",o="ょ"}) do strict_syllables[prefix..vowel] = base..tail end
end
local strict_prefixes = {tc=true}
for spelling in pairs(strict_syllables) do
  for i = 1, #spelling - 1 do strict_prefixes[spelling:sub(1, i)] = true end
end
local romaji_prefixes = {tc=true}
for spelling in pairs(syllables) do
  for i = 1, #spelling - 1 do romaji_prefixes[spelling:sub(1, i)] = true end
end
local function is_romaji_prefix(s)
  return romaji_prefixes[s] == true
end
local function split_trailing_romaji(kana)
  local done_kana, tail_ascii = kana:match("^(.-)([ -~]+)$")
  if done_kana and done_kana ~= "" and not done_kana:find("[ -~]") and is_romaji_prefix(tail_ascii) then
    return done_kana, tail_ascii
  end
end

local function reading(input, units)
  local result, i = {}, 1
  local has_syllable, plausible = false, true
  local pending_n = false
  while i <= #input do
    local start = i
    local c, next_c = input:sub(i,i), input:sub(i+1,i+1)
    if c == "n" and next_c == "n" then
      result[#result+1] = "ん"
      i = i + 2
    elseif c == "n" and not next_c:match("[aiueoy]") then
      pending_n = next_c == ""
      result[#result+1] = "ん"
      i = i + (next_c == "'" and 2 or 1)
    elseif (c == next_c and c:match("[bcdfghjkmprstvwz]")) or input:sub(i,i+2) == "tch" then
      result[#result+1] = "っ"
      i = i + 1
    else
      local length = math.min(4, #input-i+1)
      while length > 1 and not syllables[input:sub(i,i+length-1)] do length = length-1 end
      local syllable = syllables[input:sub(i,i+length-1)]
      if syllable then
        has_syllable = true
      elseif plausible then
        plausible = romaji_prefixes[input:sub(i)] == true
      end
      result[#result+1] = syllable or c
      i = i + length
    end
    if units then units[#units+1] = {raw=input:sub(start,i-1), label=result[#result]} end
  end
  -- An isolated ん/っ inside an abbreviation is not enough, but an otherwise
  -- valid reading ending in an unfinished syllable (e.g. にほんg) is Japanese.
  return table.concat(result), has_syllable or plausible, pending_n
end

local function code(kana)
  local chars = {}
  for _, value in utf8.codes(kana) do chars[#chars + 1] = utf8.char(value) end
  local result, i = {}, 1
  while i <= #chars do
    local current, following = chars[i], chars[i + 1]
    if current == "ん" then
      result[#result + 1] = following and ("あいうえおやゆよなにぬねのん"):find(following, 1, true) and "n'" or "n"
      i = i + 1
    elseif current == "っ" and following and roman[following] and
        roman[following]:sub(1, 1):match("[bcdfghjkmprstvwz]") then
      result[#result + 1] = roman[following]:sub(1, 1)
      i = i + 1
    else
      local pair = following and current .. following
      local key = pair and roman[pair]
      if key then
        result[#result + 1] = key
        i = i + 2
      else
        -- Dictionary symbols can include literal digits (まる1 → ①).
        key = roman[current] or current:match("^%d$")
        if not key then return end
        result[#result + 1] = key
        i = i + 1
      end
    end
  end
  return table.concat(result)
end

local function dictionary_code(input)
  return code((reading(input:lower())))
end

local voiced = {}
for _, pair in ipairs({
  {"かきくけこ", "がぎぐげご"}, {"さしすせそ", "ざじずぜぞ"},
  {"たちつてと", "だぢづでど"}, {"はひふへほ", "ばびぶべぼ"},
}) do
  for i = 1, #pair[1], 3 do
    local plain, marked = pair[1]:sub(i, i + 2), pair[2]:sub(i, i + 2)
    voiced[plain], voiced[marked] = marked, plain
  end
end
local long_endings = {
  a={"あ", "ー"}, i={"い", "ー"}, u={"う", "ー"},
  e={"え", "い", "ー"}, o={"う", "お", "ー"},
}
local small_y = {["や"]="ゃ", ["ゆ"]="ゅ", ["よ"]="ょ"}
local large_y = {["ゃ"]="や", ["ゅ"]="ゆ", ["ょ"]="よ"}

local function fuzzy_readings(kana, length, ctx)
  -- A single edit keeps dictionary lookups bounded while typing.
  if length > 32 then return end
  local voicing = ctx:get_option("finput_ja_fuzzy_voicing")
  local long_vowel = ctx:get_option("finput_ja_fuzzy_long_vowel")
  local geminate = ctx:get_option("finput_ja_fuzzy_geminate")
  local yoon = ctx:get_option("finput_ja_fuzzy_yoon")
  if not (voicing or long_vowel or geminate or yoon) then return end

  local chars, variants, seen = {}, {}, {}
  for _, value in utf8.codes(kana) do chars[#chars + 1] = utf8.char(value) end
  local function add(first, last, replacement)
    local variant = table.concat(chars, "", 1, first - 1) .. replacement ..
        table.concat(chars, "", last + 1)
    if variant ~= "" and not seen[variant] then
      variants[#variants + 1] = variant
      seen[variant] = true
    end
  end
  for i, c in ipairs(chars) do
    local following = chars[i + 1]
    local pair = following and roman[c .. following]
    if voicing and voiced[c] then add(i, i, voiced[c]) end
    if geminate then
      if c == "っ" then
        add(i, i, "")
      elseif i > 1 and chars[i - 1] ~= "っ" and (pair or roman[c] or ""):match("^[kstpc]") then
        add(i, i - 1, "っ")
      end
    end
    if yoon and following then
      if pair and large_y[following] then
        add(i + 1, i + 1, large_y[following])
      elseif small_y[following] and roman[c .. small_y[following]] then
        add(i + 1, i + 1, small_y[following])
      end
    end
    if long_vowel then
      local last = pair and i + 1 or i
      local endings = long_endings[(pair or roman[c] or ""):sub(-1)]
      if endings then
        local extension = chars[last + 1]
        local shortened = false
        for _, ending in ipairs(endings) do
          if extension == ending then
            add(last + 1, last + 1, "")
            shortened = true
            break
          end
        end
        if not shortened then
          for _, ending in ipairs(endings) do add(last + 1, last, ending) end
        end
      end
    end
  end
  return variants
end

local function stabilize_prefix(units, count, right_tail, erase, tail, check_tch_c)
  local index = count
  while index >= 1 do
    local unit = units[index]
    local next_text = tail .. right_tail
    local rewrite
    if unit.label == "っ" and #unit.raw == 1 then
      local preserved = (next_text:sub(1, 1) == unit.raw and unit.raw:match("[bcdfghjkmprstvwz]")) or
          (unit.raw .. next_text):sub(1, 3) == "tch"
      if not preserved then rewrite = "xtsu" end
    elseif unit.label == "ん" and unit.raw == "n" and
        (next_text == "" or next_text:sub(1, 1):match("[aiueoyn]")) then
      rewrite = "n'"
    elseif check_tch_c and index == count and unit.raw == "c" and tail == "" and index > 1 and
        units[index - 1].label == "っ" and units[index - 1].raw == "t" then
      erase = erase + #unit.raw
      tail = unit.raw .. tail
      index = index - 1
    else
      break
    end
    if rewrite then
      erase = erase + #unit.raw
      tail = rewrite .. tail
      index = index - 1
    elseif index == count then
      break
    end
  end
  return erase, tail
end

local function backspace_kana(head)
  local units = {}
  reading(head, units)
  local count = #units
  if count == 0 then return end
  local last = units[count]
  local replacement = ""
  if (utf8.len(last.label) or 1) > 1 then
    local keep = last.label:sub(1, utf8.offset(last.label, -1) - 1)
    replacement = code(keep) or ""
  end
  return stabilize_prefix(units, count - 1, "", #last.raw, replacement, true)
end

local mode = "finput_ja_conversion"
local kana_mode = "finput_ja_katakana"
local hira_mode = "finput_ja_hiragana"
local alphabet_mode = "finput_ja_alphabet"
local caret_prop = "finput_ja_caret"
local caret_state_prop = "finput_ja_caret_state"
local caret_click_prop = "finput_ja_click"
local direct_select_option = "finput_ja_direct_select"
local decimal_width_prop = "finput_decimal_width"
local punctuation = require("finput_punctuation")
local punctuation_tag = punctuation.tag
local grid_preview = "finput_ja_preview_candidate"
local conversion_modes = {kana_mode, hira_mode, alphabet_mode}
local function alphabet_active(ctx)
  if ctx.input == "" then return false end
  if ctx:get_property(alphabet_mode) == ctx.input then return true end
  return ctx.input:find("[A-Z]") ~= nil and
      not (ctx:get_option(punctuation.option) and ctx.input:find("[^A-Za-z0-9'_-]")) and
      ctx:get_property(kana_mode) ~= ctx.input and
      ctx:get_property(hira_mode) ~= ctx.input
end
local function katakana(text)
  local result = {}
  for _, code in utf8.codes(text) do
    if code >= 0x3041 and code <= 0x3096 then code = code + 0x60 end
    result[#result+1] = utf8.char(code)
  end
  return table.concat(result)
end
local function alphabet_forms(input)
  if not input:match("^[A-Za-z0-9'_-]+$") or not input:match("[A-Za-z]") then return end
  local lower = input:lower()
  local capitalized = lower:sub(1, 1):upper() .. lower:sub(2)
  local forms, seen = {}, {}
  local function append(text)
    if seen[text] then return end
    seen[text] = true
    forms[#forms+1] = text
  end
  local function add(text)
    append(text)
    append((text:gsub(".", function(c)
      return utf8.char(c:byte() + 0xfee0)
    end)))
  end
  -- Keep what the user actually typed first, then the forms Japanese IMEs
  -- offer when converting romaji: upper case and capitalized, each in half
  -- and full width.
  add(input)
  add(input:upper())
  add(capitalized)
  if lower ~= input and lower ~= capitalized then add(lower) end
  return forms, seen
end
local translator = {}
local context = require("finput_context")
local convert_sentence = require("finput_sentence")
local lexicon = require("finput_en_lexicon")
local history = require("finput_words")
local digits = require("finput_digits")
local symbols

local function decimal_fullwidth(s)
  return (digits.fullwidth(s):gsub("%.", "．"))
end

-- A decimal or dotted numeric literal belongs to the reading. Keep the integer
-- and fraction segments in the same editable composition and allow kana to follow.
local function split_decimal_input(input)
  local whole, rest = input:match("^(%d+%.[0-9.]*)(.*)$")
  if not whole or whole:find("%.%.", 1, true) then return end
  if whole:sub(-1) == "." and rest ~= "" then return end
  if rest ~= "" and not rest:match("^[a-z'_-]+$") then return end
  return whole, rest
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

local function alphabet_candidates(input, schema, emit, explicit, baseline)
  local forms, allowed = alphabet_forms(input)
  if not forms then return end
  local function offer(text, learned)
    if not allowed[text] then return end
    allowed[text] = nil
    emit(text, "finput_alphabet", nil, text, learned and history.marker or "")
  end
  if explicit then offer(input) end
  if not baseline then history.lookup_learned(schema, input, function(text) offer(text, true) end) end
  for _, text in ipairs(forms) do offer(text) end
end
local function is_symbol(text)
  if symbols == nil then
    symbols = {}
    local file = io.open((os.getenv("FINPUT_DATA") or "data") .. "/finput_japanese_symbols.txt", "rb")
    if file then
      for line in file:lines() do symbols[line] = true end
      file:close()
    end
  end
  return symbols[text] == true
end
function translator.init(env)
  punctuation.init(env)
  if not env.ja_init then env.committed = context.init(env.engine.context) end
  env.dictionary = Component.Translator(env.engine, "", "script_translator@translator")
  env.base = Component.Translator(env.engine, "finput_base", "script_translator")
  env.ja_mixed = require("finput_ja_mixed")
end
function translator.fini(env)
  if env.committed then
    context.fini(env.committed)
    env.committed = nil
  end
end
local function model_results(kana, env)
  -- Match the compound rendaku spellings accepted by speller/algebra.
  kana = kana:gsub("こかいしゃ", "こがいしゃ"):gsub("おやかいしゃ", "おやがいしゃ")
      :gsub("かぶしきかいしゃ", "かぶしきがいしゃ")
  if env.reading ~= kana then
    local texts, exact, _, suppress = convert_sentence(kana, env)
    env.sentences, env.exact_words, env.suppress_katakana = texts, exact, suppress
    env.reading = texts and kana or nil
  end
  return env.sentences, env.exact_words, env.suppress_katakana
end

local function get_ja_mixed(env)
  if not env.ja_mixed then env.ja_mixed = require("finput_ja_mixed") end
  return env.ja_mixed
end

local function offer_fuzzy_candidates(kana, length, ctx, dictionary, seen, offer)
  local variants = dictionary and fuzzy_readings(kana, length, ctx)
  if not variants then return end
  local added = 0
  for _, variant in ipairs(variants) do
    local alternative = code(variant)
    if alternative and #alternative <= 80 then
      local piece = Segment(0, #alternative)
      piece.tags = Set({"abc"})
      local words = dictionary:query(alternative, piece)
      if words then
        local entries, has_word_form = {}, false
        local phonetic = katakana(variant)
        for word in words:iter() do
          if word._end < piece._end then break end
          if word._end == piece._end and word.type ~= "sentence" then
            has_word_form = has_word_form or (word.text ~= variant and word.text ~= phonetic)
            if not seen[word.text] then entries[#entries + 1] = word.text end
            if #entries == 3 then break end
          end
        end
        -- Short inflections such as 来て may come from the converter even
        -- when the whole reading has only a phonetic dictionary entry.
        if #entries > 0 and not has_word_form and #variant <= 18 then
          local decoded = convert_sentence(variant, {})
          for i = #(decoded or {}), 1, -1 do
            local text = decoded[i]
            if text ~= variant and text ~= phonetic then table.insert(entries, 1, text) end
          end
        end
        local per_reading = 0
        for _, text in ipairs(entries) do
          if not seen[text] then
            offer(text, history.japanese_fuzzy, nil, history.japanese_fuzzy .. ":" .. alternative)
            added, per_reading = added + 1, per_reading + 1
            if added == 12 then return end
            if per_reading == 3 then break end
          end
        end
      end
    end
  end
end
local function sentence_text(word)
  local text = word.text
  if not text:find("%d") then return text end
  -- The missing-model fallback also joins dictionary words.
  local sentence = word:to_sentence()
  if not sentence then return text end
  local parts = {}
  for _, entry in ipairs(sentence.entrys) do
    parts[#parts + 1] = digits.compound_piece(entry.text)
  end
  return table.concat(parts)
end
local function candidates(input, seg, env, emit, baseline, sealed)
  local decimal, decimal_rest = split_decimal_input(input)
  if decimal then
    local ctx = env.engine.context
    local width = ctx:get_property(decimal_width_prop)
    local prefer_full = width == "full" or (width == "" and history.prefer_fullwidth_digits(env))
    local full = decimal_fullwidth(decimal)
    if decimal_rest == "" then
      if prefer_full then
        emit(full, "finput_digit", nil, full)
        emit(decimal, "finput_digit", nil, decimal)
      else
        emit(decimal, "finput_digit", nil, decimal)
        emit(full, "finput_digit", nil, full)
      end
      return
    end
    local primary, secondary = decimal, full
    if prefer_full then primary, secondary = full, decimal end
    local first, first_pending
    local piece = Segment(0, #decimal_rest)
    piece.tags = Set({"abc"})
    candidates(decimal_rest, piece, env, function(text, kind, _, kana, _, pending)
      if not first then first, first_pending = text, pending end
      emit(primary .. text, kind, nil, primary .. kana, nil, pending and primary .. pending)
    end, baseline)
    if first then
      emit(secondary .. first, "finput_digit", nil, secondary .. reading(decimal_rest),
          nil, first_pending and secondary .. first_pending)
    end
    return
  end
  local number, rest = input:match("^([0-9]+)(.*)$")
  if number and rest == "" then
    -- Digit keys always type digits. Default to halfwidth (matching decimals,
    -- numeric associations and mixed readings), or fullwidth first when
    -- learned from recent commits, with grouped forms right behind, before
    -- kanji spellings.
    local full = digits.fullwidth(number)
    local prefer_full = history.prefer_fullwidth_digits(env)
    if prefer_full then
      emit(full, "finput_digit", nil, full)
      emit(number, "finput_digit", nil, number)
    else
      emit(number, "finput_digit", nil, number)
      emit(full, "finput_digit", nil, full)
    end
    local grouped = digits.with_commas(number)
    if grouped then
      local full_grouped = digits.fullwidth(grouped)
      if prefer_full then
        emit(full_grouped, "finput_digit", nil, full_grouped)
        emit(grouped, "finput_digit", nil, grouped)
      else
        emit(grouped, "finput_digit", nil, grouped)
        emit(full_grouped, "finput_digit", nil, full_grouped)
      end
    end
    local circled = digits.circled(number)
    if circled then emit(circled, "finput_digit", nil, circled) end
    local kanji = digits.kanji(number)
    if kanji then emit(kanji, "finput_digit", nil, kanji) end
    local daiji = digits.daiji(number)
    if daiji then emit(daiji, "finput_digit", nil, daiji) end
    local each = digits.each(number)
    emit(each, "finput_digit", nil, each)
    for _, variant in ipairs(digits.variants(number)) do
      emit(variant, "finput_digit", nil, variant)
    end
    return
  elseif number and rest:match("^[a-z'_-]+$") then
    -- Convert the kana part as usual and keep the digits as a prefix, e.g.
    -- 2024nen -> 2024年 (or ２０２４年 when fullwidth is preferred), plus one
    -- alternate-width variant of the best candidate.
    local full = digits.fullwidth(number)
    local primary, secondary = number, full
    if history.prefer_fullwidth_digits(env) then primary, secondary = full, number end
    local first, first_pending
    local piece = Segment(0, #rest)
    piece.tags = Set({"abc"})
    candidates(rest, piece, env, function(text, kind, _, kana, _, pending)
      if not first then first, first_pending = text, pending end
      emit(primary .. text, kind, nil, primary .. kana, nil, pending and primary .. pending)
    end, baseline)
    if first then
      emit(secondary .. first, "finput_digit", nil, secondary .. reading(rest), nil, first_pending and secondary .. first_pending)
    end
    return
  end
  local lookup_input = input:find("[A-Z]") and input:lower() or input
  local kana, japanese_reading, pending_n = reading(lookup_input)
  local complete = not kana:find("[ -~]")
  local done_kana, tail_ascii
  if not complete then
    done_kana, tail_ascii = split_trailing_romaji(kana)
    if done_kana and lookup_input:sub(-#tail_ascii) ~= tail_ascii then
      done_kana, tail_ascii = nil, nil
    end
  end
  local active_kana = done_kana or kana
  local active_input = tail_ascii and lookup_input:sub(1, #lookup_input - #tail_ascii) or lookup_input
  local suffix = tail_ascii or ""
  -- The dictionary is built from kana. Query that encoding, not the spelling
  -- the user typed, so two spellings of a reading have the same base words.
  local canonical = code(active_kana)
  local ctx = env.engine.context
  local as_katakana = ctx:get_property(kana_mode) == ctx.input
  local display_kana = as_katakana and katakana(kana) or kana
  local active_display_kana = as_katakana and katakana(active_kana) or active_kana
  -- The final n (or an unfinished trailing romaji prefix) can already use the
  -- completed reading for candidates while keeping the raw reading editable.
  local pending = nil
  if not sealed and pending_n and not as_katakana and ctx:get_property(hira_mode) ~= ctx.input then
    pending = kana:sub(1, #kana - #"ん") .. "n"
  elseif tail_ascii and not as_katakana and ctx:get_property(hira_mode) ~= ctx.input then
    pending = display_kana
  end
  if not sealed and pending == "n" and ctx:get_property(mode) ~= ctx.input and ctx:get_property("finput_segment_layout") == "" then
    emit("n", "kana", nil, "n", nil, pending)
    return
  end
  local length = utf8.len(active_kana)
  local convertible = complete or done_kana ~= nil
  local texts, exact, suppress_katakana
  if convertible and length >= 2 and length <= 256 then
    texts, exact, suppress_katakana = model_results(active_kana, env)
  end
  local hidden_kata = suppress_katakana and not as_katakana and katakana(active_kana) or nil
  local modeled = texts ~= nil
  local supported = {[active_kana] = true}
  for _, text in ipairs(texts or {}) do supported[text] = true end
  local base
  local function base_words()
    if not base then base = canonical and history.base_words(env, canonical) or {} end
    return base
  end
  local function allowed(text)
    if not modeled or supported[text] or exact[text] or is_symbol(text) then return true end
    if ctx:get_option("finput_associate") and digits.is_variant(text) then return true end
    return base_words()[text]
  end
  local seen = {}
  local function offer(text, kind, word, comment)
    local full_text = suffix == "" and text or (text .. suffix)
    if seen[full_text] then return end
    seen[full_text] = true
    local out_comment = comment
    if suffix ~= "" and out_comment == nil then out_comment = "" end
    emit(full_text, kind, suffix == "" and word or nil, display_kana, out_comment, pending)
  end
  local schema = env.engine.schema
  local alphabet
  local function not_learned_alphabet(text)
    if not alphabet then
      local _, forms = alphabet_forms(active_input)
      alphabet = forms or {}
    end
    if alphabet[text] then return false end
    if not ctx:get_option("finput_english_mixed") and lexicon.lookup(active_input) == text then
      return false
    end
    if not ctx:get_option("finput_associate") and history.is_circled_number(text) and not base_words()[text] then
      return false
    end
    return true
  end
  local faded
  if baseline then
    history.configured(schema, active_input, function(text) offer(text, "finput_word") end)
  else
    faded = history.lookup(schema, active_input, offer, allowed, not_learned_alphabet, ctx:get_property("finput_application"))
    local pair = history.temporary(env.engine.context, active_input)
    if pair and not_learned_alphabet(pair) then offer(pair, "finput_word") end
  end

  local checked = false
  local function offer_sentences(include_kana)
    checked = true
    for _, text in ipairs(texts or {}) do
      if text ~= active_kana or include_kana then
        offer(text == active_kana and active_display_kana or text, text == active_kana and "kana" or "finput_sentence")
      end
    end
  end
  local native = suffix == "" and canonical == input
  local query_seg = native and seg or canonical and Segment(0, #canonical)
  if query_seg and not native then query_seg.tags = Set({"abc"}) end
  local dictionary = (baseline or faded) and env.base or env.dictionary
  local words = query_seg and dictionary and dictionary:query(canonical, query_seg)
  if words then
    local kana_leader = texts and texts[1] == active_kana
    for word in words:iter() do
      if word._end < query_seg._end then break end
      if word._end == query_seg._end then
        -- Learned choices stay first. Score ALL base suggestions with the POS
        -- model: even an exact kana-only entry can be a worse full-phrase path.
        if not checked and word.type ~= "user_phrase" then
          -- A bare reading remains a fallback for a lexical conversion such
          -- as はし→橋; honor direct kana entries such as ありがとう and
          -- readings whose POS lattice leader is already plain hiragana.
          offer_sentences(word.type ~= "phrase" or word.text == active_kana or kana_leader)
        end
        -- Rime's concatenation is only a fallback when the model has no sentence
        -- paths; avoid creating unscored splits over an exact short word.
        if (word.type == "user_phrase" or word.text ~= hidden_kata)
            and (word.type ~= "user_phrase" or (not_learned_alphabet(word.text) and allowed(word.text) and
            history.native_visible(schema.schema_id, active_input, word.text) and
            (canonical == active_input or history.native_visible(schema.schema_id, canonical, word.text))))
            and (word.type ~= "sentence" or (not modeled and convertible and (length >= 8 or not next(base_words())))) then
          local text = word.type == "sentence" and sentence_text(word) or word.text
          if text == word.text then
            -- A query over different bytes must not expose the dictionary
            -- candidate's offsets to Rime; emit it over the original segment.
            offer(text, word.type, native and word or nil)
          else
            offer(text, "finput_sentence")
          end
        end
      end
    end
  end
  if not checked then offer_sentences(true) end
  -- Full dictionary readings such as まる1 → ① take priority. Otherwise
  -- treat literal digits like an English span, converting kana on both sides.
  if not complete and lookup_input:find("[a-z'_-]%d") then
    local forms = get_ja_mixed(env).mixed_forms({{kind="jp", raw=lookup_input}}, env, baseline)
    for _, text in ipairs(forms) do offer(text, "finput_digit") end
  end
  if not as_katakana and not japanese_reading and not next(seen) and input == ctx.input and
      ctx:get_property("finput_segment_layout") == "" and input:match("^[A-Za-z]+$") then
    alphabet_candidates(input, schema, emit, false, baseline)
    return
  end
  offer(active_display_kana, "kana")
  if not baseline and complete and canonical then
    offer_fuzzy_candidates(kana, length, ctx, env.base, seen, offer)
  end
end

local function clause_forms(raw, env, sealed, after_opening)
  local ja_mixed = get_ja_mixed(env)
  local ctx = env.engine.context
  local stream = coroutine.wrap(function()
    local function collect(text, kind, _, reading_text, comment, pending)
      coroutine.yield(text, (not sealed and pending) or reading_text, kind, comment)
    end
    if raw:find("[A-Z]") then
      if not ja_mixed.mixed_alphabet_candidates(raw, env, collect, false) then
        alphabet_candidates(raw, env.engine.schema, collect, true)
      end
    else
      local word = ctx:get_option("finput_english_mixed") and not ctx:get_option("ascii_mode") and
          lexicon.lookup(raw)
      if word and reading(raw):find("[ -~]") then
        collect(word, "finput_alphabet", nil, word)
        if word ~= raw then collect(raw, "finput_alphabet", nil, raw) end
      else
        local promoted = ja_mixed.promote_lowercase(env, raw, {})
        if promoted and promoted.text then
          collect(promoted.text, "finput_alphabet", nil, promoted.preedit or raw)
        end
      end
      local piece = Segment(0, #raw)
      piece.tags = Set({"abc"})
      candidates(raw, piece, env, collect, nil, sealed)
    end
  end)
  local forms, seen, kana = {}, {}, nil
  local head = after_opening and ctx:get_option("finput_rerank") and not ctx:get_option("ascii_mode") and
      raw:match("^[a-z'_-]+$") and {}
  for _ = 1, head and 24 or 8 do
    local text, reading_text, kind, comment = stream()
    if not text then break end
    if not seen[text] then
      seen[text] = true
      forms[#forms + 1] = text
      kana = kana or reading_text
      if head then
        head[#head + 1] = Candidate(kind or "literal", 0, #raw, text, comment or "")
        if #head == 12 then break end
      elseif #forms == 4 then break end
    end
  end
  if head and #head > 0 then
    require("finput_ja_lm").rank_clause(head, raw, env, sealed)
    forms = {}
    for i = 1, math.min(4, #head) do forms[i] = head[i].text end
  end
  return #forms > 0 and forms or {raw}, kana or raw
end

local function utf16_len(text)
  local n = 0
  for _, cp in utf8.codes(text) do n = n + (cp > 0xffff and 2 or 1) end
  return n
end

local function reading_units(input, split, as_katakana, keep_pending_end)
  local function apply_mode(units, pending_n, keep_pending)
    if keep_pending and pending_n and not as_katakana and #units > 0 then
      units[#units].label = "n"
    end
    if as_katakana then
      for _, u in ipairs(units) do u.label = katakana(u.label) end
    end
  end
  local units = {}
  if split and split > 0 and split < #input then
    local left_units, right_units = {}, {}
    local _, _, left_pending_n = reading(input:sub(1, split), left_units)
    apply_mode(left_units, left_pending_n, true)
    local _, _, right_pending_n = reading(input:sub(split + 1), right_units)
    apply_mode(right_units, right_pending_n, keep_pending_end)
    for _, u in ipairs(left_units) do units[#units + 1] = u end
    for _, u in ipairs(right_units) do units[#units + 1] = u end
  else
    local _, _, pending_n = reading(input, units)
    apply_mode(units, pending_n, keep_pending_end)
  end
  local labels = {}
  for _, u in ipairs(units) do labels[#labels + 1] = u.label end
  return units, table.concat(labels)
end

local function build_stops(units)
  local stops, raw_pos, pos = {{raw=0, pos=0}}, 0, 0
  for _, u in ipairs(units) do
    raw_pos = raw_pos + #u.raw
    pos = pos + utf16_len(u.label)
    stops[#stops + 1] = {raw=raw_pos, pos=pos}
  end
  return stops
end

local function split_units_at(input, raw)
  local all, prefix, offset = {}, {}, 0
  reading(input, all)
  local next_index
  for i, u in ipairs(all) do
    if offset < raw then
      prefix[#prefix + 1] = u
    elseif offset == raw and not next_index then
      next_index = i
    end
    offset = offset + #u.raw
  end
  return all, prefix, next_index
end

local function is_mid_pending(left, right)
  if #right == 0 or left == "" then return false end
  local kana, _, pending_n = reading(left)
  return pending_n or (kana:find("[ -~]") ~= nil)
end

local function edit_insert(input, raw, pending, ch)
  local left, right = input:sub(1, raw), input:sub(raw + 1)
  local erase, tail = 0, ""
  if not pending and raw > 0 then
    local _, prefix = split_units_at(input, raw)
    erase, tail = stabilize_prefix(prefix, #prefix, ch, 0, "", false)
  end
  local a, b = raw - erase, raw
  local insert = tail .. ch
  local new_left = input:sub(1, a) .. insert
  return a, b, insert, is_mid_pending(new_left, right)
end

local function is_clean_unit_boundary(left, right)
  if left == "" or right == "" then return false end
  local joined = left .. right
  local units = {}
  local kana = reading(joined, units)
  if kana:find("[ -~]") then return false end
  local offset = 0
  for _, u in ipairs(units) do
    offset = offset + #u.raw
    if offset == #left then
      -- Don't clear pending if left ends in single 'n' followed by a vowel/y/n
      -- (which would merge into な-row/ん instead of staying pending).
      return not (u.label == "ん" and u.raw == "n" and right:sub(1, 1):match("[aiueoyn]"))
    elseif offset > #left then
      return false
    end
  end
  return false
end

local function edit_backspace(input, raw, pending)
  if raw <= 0 then return end
  local right = input:sub(raw + 1)
  if pending then
    local a, b = raw - 1, raw
    local new_left = input:sub(1, a)
    local still_pending = not is_clean_unit_boundary(new_left, right) and is_mid_pending(new_left, right)
    return a, b, "", still_pending
  end
  local _, prefix = split_units_at(input, raw)
  local count = #prefix
  if count == 0 then return end
  local last = prefix[count]
  local replacement = ""
  if (utf8.len(last.label) or 1) > 1 then
    local keep = last.label:sub(1, utf8.offset(last.label, -1) - 1)
    replacement = code(keep) or ""
  end
  local erase, tail = stabilize_prefix(prefix, count - 1, right, #last.raw, replacement, true)
  return raw - erase, raw, tail, false
end

local function edit_delete(input, raw, pending)
  if raw >= #input then return end
  local right = input:sub(raw + 1)
  if pending then
    local right_units = {}
    reading(right, right_units)
    if #right_units == 0 then return end
    local drop = #right_units[1].raw
    local new_right = input:sub(raw + drop + 1)
    return raw, raw + drop, "", is_mid_pending(input:sub(1, raw), new_right)
  end
  local all, prefix, next_index = split_units_at(input, raw)
  local target = next_index and all[next_index]
  if not target then return end
  local b = raw + #target.raw
  local new_right = input:sub(b + 1)
  local erase, tail = stabilize_prefix(prefix, #prefix, new_right, 0, "", false)
  return raw - erase, b, tail, false
end

local function finalize_pending_edit(input, raw)
  if raw <= 0 or raw >= #input then return nil end
  local left, right = input:sub(1, raw), input:sub(raw + 1)
  local l_kana, _, l_pending_n = reading(left)
  if l_pending_n and not l_kana:find("[ -~]") and right:sub(1, 1):match("[aiueoyn]") then
    return raw, raw, "'", raw + 1
  end
  return nil
end

local function get_caret_state(ctx)
  local raw_prop = ctx:get_property(caret_state_prop)
  if raw_prop == "" then return nil end
  local r, p, saved = raw_prop:match("^(%d+):([01]):(.*)$")
  if not r or saved ~= ctx.input then return nil end
  local pos = tonumber(r)
  if not pos or pos < 0 or pos > #ctx.input then return nil end
  return {raw = pos, pending = p == "1"}
end

local function set_caret_state(ctx, raw, pending, input)
  if not raw or (raw >= #input and not pending) then
    ctx:set_property(caret_state_prop, "")
  else
    ctx:set_property(caret_state_prop, tostring(raw) .. ":" .. (pending and "1" or "0") .. ":" .. input)
  end
end

local function pending_split(ctx)
  local state = get_caret_state(ctx)
  return state and state.pending and state.raw or nil
end

local function whole_reading(ctx, seg)
  return seg and seg:has_tag("abc") and seg.start == 0 and seg._end == #ctx.input and
      ctx:get_property("finput_segment_layout") == ""
end

local function editable_caret(ctx)
  local input = ctx.input
  if input == "" or not input:match("^[a-z'_-]+$") or ctx:get_option("ascii_mode") then return false end
  local seg = ctx.composition:back()
  if not whole_reading(ctx, seg) or seg:has_tag(punctuation_tag) then return false end
  if ctx:get_property(mode) == input or alphabet_active(ctx) then return false end
  return true
end

local function publish_caret(ctx, raw, pending)
  local input = ctx.input
  local as_katakana = ctx:get_property(kana_mode) == input
  local keep_pending_end = not as_katakana and ctx:get_property(hira_mode) ~= input
  local units, display = reading_units(input, pending and raw or nil, as_katakana, keep_pending_end)
  local stops = build_stops(units)
  local index = #stops
  if raw then
    while index > 1 and stops[index].raw > raw do index = index - 1 end
  end
  ctx:set_property(caret_prop, tostring(stops[index].pos) .. "\t" .. display)
  return stops, index, display
end

local function finalize_pending_n(ctx, clear_pending)
  local state = get_caret_state(ctx)
  if not state or not state.pending then return false end
  local input = ctx.input
  local a, b, insert, new_raw = finalize_pending_edit(input, state.raw)
  if a then
    local updated = input:sub(1, a) .. insert .. input:sub(b + 1)
    set_caret_state(ctx, new_raw, false, updated)
    ctx.input = updated
    return true
  end
  if clear_pending then
    set_caret_state(ctx, state.raw, false, input)
    ctx:refresh_non_confirmed_composition()
    return true
  end
  return false
end

local function move_caret(ctx, direction, click)
  if not editable_caret(ctx) then return 2 end
  local state = get_caret_state(ctx)
  if state and state.pending then
    finalize_pending_n(ctx, true)
    state = get_caret_state(ctx)
  end
  local input = ctx.input
  local as_katakana = ctx:get_property(kana_mode) == input
  local keep_pending_end = not as_katakana and ctx:get_property(hira_mode) ~= input
  local units, display = reading_units(input, nil, as_katakana, keep_pending_end)
  local stops = build_stops(units)
  local index = #stops
  if state then
    while index > 1 and stops[index].raw > state.raw do index = index - 1 end
  end
  if click then
    if click < 0 or click > stops[#stops].pos then return 2 end
    index = 1
    while index < #stops and stops[index].pos < click do index = index + 1 end
    if index > 1 and (stops[index].pos - click) > (click - stops[index - 1].pos) then
      index = index - 1
    end
  else
    index = math.max(1, math.min(#stops, index + direction))
  end
  local target_raw = stops[index].raw
  set_caret_state(ctx, target_raw, false, input)
  if ctx:get_option("finput_completion") and (state == nil) ~= (target_raw == #input) then
    ctx:refresh_non_confirmed_composition()
  end
  ctx:set_property(caret_prop, tostring(stops[index].pos) .. "\t" .. display)
  return 1
end

function translator.func(input, seg, env)
  if not seg:has_tag("abc") then return end
  local ctx = env.engine.context
  local cycling = ctx:get_property(mode) == ctx.input
  local is_full = input == ctx.input
  local has_upper = input:find("[A-Z]") ~= nil
  local punctuated = seg:has_tag(punctuation_tag)
  local alphabet = not punctuated and ((is_full and alphabet_active(ctx)) or (not is_full and has_upper))
  local caret_editable = is_full and not punctuated and not alphabet and not cycling and
      input:match("^[a-z'_-]+$") and ctx:get_property("finput_segment_layout") == ""
  local state = caret_editable and get_caret_state(ctx) or nil
  local caret_display
  if caret_editable then
    local _, _, display = publish_caret(ctx, state and state.raw or nil, state and state.pending or false)
    caret_display = display
  else
    ctx:set_property(caret_prop, "")
  end
  local function emit(text, kind, word, kana, comment, pending)
    word = word or Candidate(kind, seg.start, seg._end, text,
        comment or (kind == "finput_word" and history.marker or ""))
    word.preedit = cycling and text or pending or kana
    yield(word)
  end
  if punctuated then
    local results, kana = punctuation.forms(input, env, clause_forms)
    for _, text in ipairs(results) do emit(text, punctuation_tag, nil, kana) end
  elseif alphabet then
    env.punctuation_clauses = nil
    local explicit_alphabet = is_full and ctx:get_property(alphabet_mode) == ctx.input
    if explicit_alphabet or not get_ja_mixed(env).mixed_alphabet_candidates(input, env, emit, false) then
      alphabet_candidates(input, env.engine.schema, emit, true)
    end
  elseif state and state.pending then
    env.punctuation_clauses = nil
    local left, right = input:sub(1, state.raw), input:sub(state.raw + 1)
    local l_kana, _, l_pending_n = reading(left)
    local r_kana = reading(right)
    if l_pending_n and not l_kana:find("[ -~]") and not r_kana:find("[ -~]") then
      local joined = left .. (right:sub(1, 1):match("[aiueoyn]") and "'" or "") .. right
      local piece = Segment(0, #joined)
      piece.tags = Set({"abc"})
      candidates(joined, piece, env, function(text, kind, _, _, comment)
        emit(text, kind, nil, caret_display, comment, caret_display)
      end)
    else
      emit(caret_display, "kana", nil, caret_display, "", caret_display)
    end
  else
    env.punctuation_clauses = nil
    candidates(input, seg, env, emit)
  end
end

local function redundant_reading(ctx)
  if pending_split(ctx) then return nil end
  local input = ctx.input
  if whole_reading(ctx, ctx.composition:back()) and input:match("^[a-z'_-]+$") and
      not alphabet_active(ctx) and
      ctx:get_property(kana_mode) ~= input then
    local kana, _, pending_n = reading(input)
    if not pending_n and (not kana:find("[ -~]") or split_trailing_romaji(kana)) then return kana end
  end
end
local function base_candidates(input, seg, env, emit)
  local ctx = env.engine.context
  local ja_mixed = get_ja_mixed(env)
  if input == ctx.input and alphabet_active(ctx) then
    local explicit_alphabet = ctx:get_property(alphabet_mode) == ctx.input
    if explicit_alphabet or not ja_mixed.mixed_alphabet_candidates(input, env, emit, true) then
      alphabet_candidates(input, env.engine.schema, emit, true, true)
    end
    return
  end
  if input == ctx.input and ctx:get_option("finput_english_mixed") and
      not input:find("[A-Z]") and reading(input):find("[ -~]") and ja_mixed.is_mixed(input) then
    ja_mixed.mixed_alphabet_candidates(input, env, emit, true)
  end
  local raw_kana = input == ctx.input and redundant_reading(ctx)
  local seen = false
  candidates(input, seg, env, function(text)
    if not seen or text ~= raw_kana then
      seen = true
      emit(text)
    end
  end, true)
end
local reading_filter = {}
function reading_filter.func(stream, env)
  local ctx = env.engine.context
  local input, raw_kana = ctx.input, redundant_reading(ctx)
  local has_full_candidate = false
  for candidate in stream:iter() do
    local full = raw_kana and candidate.start == 0 and candidate._end == #input
    -- Enter already commits the reading. Keep a leading kana result (including
    -- the sole fallback), but don't repeat the reading among the alternatives.
    -- Apply this during Space/arrow selection too so candidate indices stay put.
    if not (full and has_full_candidate and candidate.text == raw_kana) then
      has_full_candidate = has_full_candidate or full
      yield(candidate)
    end
  end
end
local function preview_selected(ctx)
  local seg = ctx.composition:back()
  local is_raw = seg and seg:has_tag("finput_raw") and seg._end == #ctx.input and
      ctx:get_property("finput_segment_layout") == ""
  if (not is_raw and not whole_reading(ctx, seg)) or ctx:get_option("ascii_mode") or
      (not is_raw and alphabet_active(ctx)) or ctx:get_property(mode) == ctx.input then return end
  local index = seg.selected_index
  if not is_raw then
    finalize_pending_n(ctx, false)
    ctx:set_property(caret_state_prop, "")
  end
  seg = ctx.composition:back()
  if not seg then return end
  ctx:set_property(mode, ctx.input)
  ctx:refresh_non_confirmed_composition()
  seg = ctx.composition:back()
  if seg and seg:get_candidate_at(index) then seg.selected_index = index end
end

local kana_processor = {}
function kana_processor.init(env)
  env.preview = env.engine.context.property_update_notifier:connect(function(ctx, name)
    if name == grid_preview then preview_selected(ctx) end
  end)
  env.update = env.engine.context.update_notifier:connect(function(ctx)
    if ctx.input == "" and ctx:get_property(caret_state_prop) ~= "" then
      set_caret_state(ctx, nil, false, "")
    end
    for _, property in ipairs(conversion_modes) do
      local active = ctx:get_property(property)
      if active ~= "" and active ~= ctx.input then ctx:set_property(property, "") end
    end
  end)
end
function kana_processor.fini(env)
  env.preview:disconnect()
  env.update:disconnect()
end
function kana_processor.func(key, env)
  local ctx = env.engine.context
  if key:release() or not ctx:is_composing() or ctx:get_option("ascii_mode") then return 2 end
  local k = key:repr()
  if k == "Tab" and #ctx.input <= 240 and ctx:has_menu() then
    -- Starting manual segmentation uses the normal Japanese candidates.
    finalize_pending_n(ctx, false)
    if alphabet_active(ctx) then ctx:set_property(alphabet_mode, "") end
    return 2
  end
  local input = ctx.input
  if k ~= "Control+k" or ctx:get_property("finput_segment_layout") ~= "" or
      not input:match("^[A-Za-z'_-]+$") or not input:match("[A-Za-z]") then return 2 end
  if finalize_pending_n(ctx, true) then input = ctx.input end
  local lower = input:lower()
  local kana, japanese_reading = reading(lower)
  local converted = katakana(kana)
  local has_upper = input:find("[A-Z]") ~= nil
  local was_alphabet = alphabet_active(ctx)
  local was_katakana = ctx:get_property(kana_mode) == input
  local was_hiragana = ctx:get_property(hira_mode) == input
  local show_hiragana, show_katakana, show_alphabet
  if has_upper then
    if not japanese_reading or converted == kana then return 2 end
    if was_alphabet then
      show_hiragana = true
    elseif was_hiragana then
      show_katakana = true
    else
      show_alphabet = true
    end
  else
    show_katakana = not was_alphabet and not was_katakana and japanese_reading and converted ~= kana
    show_alphabet = not was_alphabet and not show_katakana
  end
  ctx:set_property(mode, "")
  ctx:set_property(hira_mode, show_hiragana and input or "")
  ctx:set_property(kana_mode, show_katakana and input or "")
  ctx:set_property(alphabet_mode, show_alphabet and input or "")
  ctx:refresh_non_confirmed_composition()
  -- In ordinary hiragana input, all candidates already preview the reading.
  if not (show_alphabet or show_katakana or show_hiragana) then return 1 end
  local text = show_alphabet and input or show_katakana and converted or kana
  local seg = ctx.composition:back()
  local index = 0
  while true do
    local candidate = seg:get_candidate_at(index)
    if not candidate then break end
    if candidate.text == text then
      seg.selected_index = index
      break
    end
    index = index + 1
  end
  return 1
end

local digit_processor = {}
function digit_processor.init(env)
  env.prev = env.engine.schema.config:get_string("finput_page/prev")
  env.next = env.engine.schema.config:get_string("finput_page/next")
end
function digit_processor.func(key, env)
  local ctx = env.engine.context
  if key:release() or ctx:get_option("ascii_mode") then return 2 end
  if ctx.input == "" and ctx:get_property(decimal_width_prop) ~= "" then
    ctx:set_property(decimal_width_prop, "")
  end
  local is_int = ctx.input:match("^%d+$") ~= nil
  local is_dotted = not is_int and ctx.input:match("^%d+%.[0-9.]*%d$") ~= nil and
      not ctx.input:find("%.%.", 1, true)
  if key:repr() == "period" and (is_int or is_dotted) then
    local seg = ctx.composition:back()
    if seg and (env.prev == "period" or env.next == "period") then
      local size = tonumber(ctx:get_property(history.grid_page)) or env.engine.schema.page_size
      local start = seg.selected_index - seg.selected_index % size
      local target = start + (env.next == "period" and size or -size)
      if target >= 0 and seg:get_candidate_at(target) then
        return 2
      end
    end
    -- A period after digits is a decimal point, not a sentence-ending 。
    -- Match the selected numeric width (halfwidth by default, or fullwidth
    -- when selected or preferred). Must run before paging and key_binder.
    local candidate = seg and seg:get_candidate_at(seg.selected_index)
    local text = candidate and candidate.text or ctx.input
    if not text:match("^[%d,.]+$") and not text:match("^[０-９，．]+$") then
      -- Other numeral variants such as ③ or 三 have no decimal-width form;
      -- keep their established direct commit.
      local committed = text .. "．"
      history.interrupt(ctx)
      env.engine:commit_text(committed)
      ctx:clear()
      require("finput_context").note_commit(ctx, committed)
      return 1
    end
    if is_int or ctx:get_property(decimal_width_prop) == "" then
      ctx:set_property(decimal_width_prop, text:match("^[%d,.]+$") and "half" or "full")
    end
    if not ctx:push_input(".") then
      ctx:set_property(decimal_width_prop, "")
      return 2
    end
    return 1
  end
  return 2
end

-- Keep 3.14 (and 3.14ha) in one abc segment instead of splitting at the dot.
-- Numeric association still owns the pure-decimal segment when it is enabled.
local decimal_segmentor = {}
function decimal_segmentor.func(segmentation, env)
  local ctx = env.engine.context
  if ctx:get_option("ascii_mode") or ctx:get_option("ascii_punct") or
      ctx:get_property("finput_segment_layout") ~= "" or
      segmentation:get_current_start_position() ~= 0 or #segmentation.input > 128 then
    return true
  end
  local decimal = split_decimal_input(segmentation.input)
  if not decimal then return true end
  local seg = Segment(0, #segmentation.input)
  seg.tags = Set({"abc"})
  segmentation:add_segment(seg)
  return false
end

local function process(key, env)
  local ctx = env.engine.context
  if key:release() or ctx:get_option("ascii_mode") then return 2 end
  local direct = ctx:get_option(direct_select_option)
  if not ctx:is_composing() then
    if ctx:get_property(mode) ~= "" then ctx:set_property(mode, "") end
    if direct and not key:ctrl() and not key:alt() and not key:super() and not key:caps() and
        key.keycode >= 0x30 and key.keycode <= 0x39 then
      return 0
    end
    return 2
  end
  local code = key:repr()
  if code == "Control+Left" or code == "Control+Right" then
    return move_caret(ctx, code == "Control+Left" and -1 or 1)
  elseif code == "F23" then
    local click = tonumber(ctx:get_property(caret_click_prop))
    if click then return move_caret(ctx, 0, click) end
  end
  local caret_state = editable_caret(ctx) and get_caret_state(ctx) or nil
  if caret_state and caret_state.raw < #ctx.input then
    local ch
    if code:match("^[a-z]$") or code == "apostrophe" or code == "minus" or code == "underscore" then
      ch = string.char(key.keycode)
    end
    if ch then
      local a, b, insert, new_pending = edit_insert(ctx.input, caret_state.raw, caret_state.pending, ch)
      local updated = ctx.input:sub(1, a) .. insert .. ctx.input:sub(b + 1)
      if #updated <= 256 then
        set_caret_state(ctx, a + #insert, new_pending, updated)
        ctx.input = updated
      end
      return 1
    elseif code == "BackSpace" then
      if caret_state.raw == 0 then return 1 end
      local a, b, insert, new_pending = edit_backspace(ctx.input, caret_state.raw, caret_state.pending)
      if a then
        local updated = ctx.input:sub(1, a) .. insert .. ctx.input:sub(b + 1)
        set_caret_state(ctx, a + #insert, new_pending, updated)
        ctx.input = updated
      end
      return 1
    elseif code == "Delete" then
      local a, b, insert, new_pending = edit_delete(ctx.input, caret_state.raw, caret_state.pending)
      if a then
        local updated = ctx.input:sub(1, a) .. insert .. ctx.input:sub(b + 1)
        set_caret_state(ctx, a + #insert, new_pending, updated)
        ctx.input = updated
      end
      return 1
    end
    -- For uppercase/digit keys outside the mid-word caret edit set, finalize
    -- any pending_n before letting the key append at the end of composition.
    if caret_state.pending and not key:ctrl() and not key:alt() and not key:super() and
        key.keycode >= 32 and key.keycode <= 126 then
      finalize_pending_n(ctx, true)
    end
  end
  local converting = ctx:get_property(mode) == ctx.input
  local slot = history.candidate_slot(code, not direct)
  if slot then
    -- In standard Japanese mode digits type numbers and Ctrl+digit picks
    -- candidates. When direct selection is enabled, bare digits pick
    -- candidates just like Chinese, while numeric associations still use
    -- Ctrl+digit in finput_numeric.lua.
    finalize_pending_n(ctx, false)
    if history.commit_slot(ctx, env, slot) then
      ctx:set_property(mode, "")
      return 1
    end
    if direct then return 1 end
  end
  if code == "space" then
    finalize_pending_n(ctx, false)
    local seg = ctx.composition:back()
    if not seg then return 2 end
    if direct then
      ctx:commit()
      ctx:set_property(mode, "")
      return 1
    end
    -- A reading can follow a confirmed punctuation segment. Only symbols
    -- and plain numbers already preview the selected form before conversion.
    if not converting and (seg:has_tag("finput_raw") or
        (not alphabet_active(ctx) and seg:has_tag("abc"))) then
      ctx:set_property(caret_state_prop, "")
      ctx:set_property(mode, ctx.input)
      local raw = ctx.input:sub(seg.start + 1, seg._end)
      local is_plain_number = raw:match("^%d+$") or
          (raw:match("^%d+%.[0-9.]*$") and not raw:find("%.%.", 1, true))
      if not is_plain_number then
        ctx:refresh_non_confirmed_composition()
        ctx.composition:back().selected_index = 0
        return 1
      end
    end
    local next_index = seg.selected_index + 1
    seg.selected_index = seg:get_candidate_at(next_index) and next_index or 0
    return 1
  elseif code == "Tab" then
    return 1
  elseif code == "Return" or code == "KP_Enter" then
    finalize_pending_n(ctx, true)
    local seg = ctx.composition:back()
    local reading_only = not converting and ((seg and seg:has_tag("finput_raw")) or
        (not alphabet_active(ctx) and whole_reading(ctx, seg)))
    local text = reading_only and ctx:get_preedit().text
    if text and text ~= ctx:get_commit_text() then
      -- The automatically highlighted suggestion has not been selected.
      -- Commit the kana shown at the caret without learning that suggestion.
      history.interrupt(ctx)
      ctx:clear()
      env.engine:commit_text(text)
      require("finput_context").note_commit(ctx, text)
    else
      ctx:commit()
    end
    ctx:set_property(mode, "")
    return 1
  elseif code == "Up" or code == "Down" then
    -- Hosts without Finput's popup browse directly in Rime's compact list.
    finalize_pending_n(ctx, false)
    local seg = ctx.composition:back()
    if not ctx:has_menu() or not (whole_reading(ctx, seg) or seg:has_tag("finput_raw")) then return 2 end
    local target = seg.selected_index + (code == "Down" and 1 or -1)
    if target >= 0 and seg:get_candidate_at(target) then
      seg.selected_index = target
      preview_selected(ctx)
    end
    return 1
  elseif converting and (code == "Escape" or code == "BackSpace") then
    ctx:set_property(mode, "")
    ctx:refresh_non_confirmed_composition()
    return 1
  elseif code == "BackSpace" then
    local seg = ctx.composition:back()
    local caret = ctx.caret_pos
    local inline = seg and seg:has_tag("finput_raw")
    if seg and (inline or seg:has_tag("abc")) and caret > seg.start and caret <= seg._end then
      local head = ctx.input:sub(seg.start + 1, caret)
      local kana_tail
      if inline or seg:has_tag(punctuation_tag) then
        -- A mark is a single editable key; don't rewrite the romanization on
        -- its left when deleting it (e.g. nihon. must become nihon, not nihon').
        local clause = head:match("[A-Za-z0-9'_-]+$") or ""
        if inline and ctx:get_property(alphabet_mode) == ctx.input then
          return 2
        elseif not clause:find("[A-Z]") then
          kana_tail = clause
        else
          local pieces = get_ja_mixed(env).segment(clause)
          local last = pieces and pieces[#pieces]
          if last and last.kind == "jp" then kana_tail = last.raw end
        end
      elseif not alphabet_active(ctx) then
        kana_tail = head
      elseif ctx:get_property(alphabet_mode) ~= ctx.input then
        local segments = get_ja_mixed(env).segment(head)
        if segments and segments[#segments].kind == "jp" then
          local last_raw = segments[#segments].raw
          local rest = last_raw:match("[a-z'_-]+$")
          if rest and rest ~= "" then kana_tail = rest end
        end
      end
      if kana_tail then
        local erase, insert = backspace_kana(kana_tail)
        if erase and (erase > 1 or insert ~= "") then
          if not ctx:pop_input(erase) then return 2 end
          if insert ~= "" then ctx:push_input(insert) end
          return 1
        end
      end
    end
  elseif converting and not ctx.composition:back():has_tag(punctuation_tag) and (code:match("^[a-z]$") or
      (not direct and code:match("^[0-9]$")) or
      code == "minus" or code == "underscore" or code == "apostrophe" or
      (not key:ctrl() and not key:alt() and not key:super() and not key:caps() and
       key.keycode >= 65 and key.keycode <= 90)) then
    ctx:commit()
    ctx:set_property(mode, "")
  end
  return 2
end

return {reading=reading, reading_units=reading_units, backspace_kana=backspace_kana, edit_insert=edit_insert, edit_backspace=edit_backspace, edit_delete=edit_delete, finalize_pending_edit=finalize_pending_edit, finalize_pending_n=finalize_pending_n, pending_split=pending_split, kana_code=code, dictionary_code=dictionary_code, is_romaji_prefix=is_romaji_prefix, split_trailing_romaji=split_trailing_romaji, strict_syllables=strict_syllables, strict_prefixes=strict_prefixes, active_sentence_context=active_sentence_context, model_results=model_results, alphabet_forms=alphabet_forms, katakana=katakana, candidates=candidates, base_candidates=base_candidates, processor=process, segmentor=decimal_segmentor, kana_processor=kana_processor,
  digit_processor=digit_processor, translator=translator, preview_selected=preview_selected, reading_filter=reading_filter,
  split_decimal_input=split_decimal_input, clause_forms=clause_forms,
  get_caret_state=get_caret_state, set_caret_state=set_caret_state}
