local words = require("finput_words")
local pinyin = require("finput_zh_index")
local punctuation = require("finput_punctuation")
local context = require("finput_context")
local convert_sentence = require("finput_sentence")
local filter = {}
local kind = "finput_completion"
local inline = {
  finput_alphabet = true, finput_associate = true, finput_circled = true,
  finput_correction = true, finput_emoji = true,
}
local japanese_categories
local ja_native, ja_native_attempted

local function get_ja_native()
  if ja_native_attempted then return ja_native end
  ja_native_attempted = true
  local host = os.getenv("FINPUT_JA_LM_HOST")
  local loader = host and package.loadlib(host, "luaopen_finput_ja_lm")
  if loader then
    local ok, mod = pcall(loader)
    if ok and type(mod) == "table" and mod.lattice_ready and mod.sentence_spans then
      ja_native = mod
    end
  end
  return ja_native
end

local function is_han_char(cp)
  return (cp >= 0x3400 and cp <= 0x4dbf) or (cp >= 0x4e00 and cp <= 0x9fff) or cp == 0x3007
end

local function is_japanese_char(cp)
  return is_han_char(cp) or (cp >= 0x3005 and cp <= 0x3007) or
      (cp >= 0x3041 and cp <= 0x3096) or (cp >= 0x30a1 and cp <= 0x30fa) or cp == 0x30fc
end

local function split_trailing(text, match_char)
  local cut = 0
  for pos, cp in utf8.codes(text) do
    if not match_char(cp) then
      cut = pos + #utf8.char(cp) - 1
    end
  end
  return text:sub(1, cut), text:sub(cut + 1)
end

local function utf8_offsets(text)
  local offsets = {}
  for pos in utf8.codes(text) do
    offsets[#offsets + 1] = pos
  end
  return offsets
end

local function load_japanese_categories()
  if japanese_categories then return japanese_categories end
  japanese_categories = {}
  local file = io.open((os.getenv("FINPUT_DATA") or "data") .. "/finput_completion_categories.tsv", "r")
  if file then
    for line in file:lines() do
      local text = line:match("^ja\t([^\r]+)")
      if text then japanese_categories[text] = true end
    end
    file:close()
  end
  return japanese_categories
end

local function lookup(ctx, env)
  local input = ctx.input
  local seg = ctx.composition:back()
  if not ctx:get_option(kind) or ctx:get_option("ascii_mode") or ctx.caret_pos ~= #input or
      ctx:get_property("finput_segment_layout") ~= "" or not seg or seg._end ~= #input then
    return
  end
  local seg_input = input:sub(seg.start + 1, seg._end)
  local punct_mode = seg:has_tag(punctuation.tag)
  local clause_input
  if punct_mode then
    local pattern = env.japanese and "[^A-Za-z0-9'_-]([a-z][a-z'-]*)$" or "[^A-Za-z0-9']([a-z][a-z']*)$"
    clause_input = seg_input:match(pattern)
  elseif seg:has_tag("abc") then
    local spelling = env.japanese and "^[a-z][a-z'-]*$" or "^[a-z][a-z']*$"
    if seg_input:match(spelling) then clause_input = seg_input end
  end
  if not clause_input then return end
  if not env.japanese then return clause_input, nil, seg.start, punct_mode end
  local kana, _, pending = env.japanese.reading(clause_input)
  if not pending and (utf8.len(kana) or 0) >= 3 then
    local code = env.japanese.kana_code(kana)
    if code then return kana, code, seg.start, punct_mode end
  end
end

function filter.init(env)
  if env.engine.schema.schema_id == "finput_ja" then
    env.japanese = require("finput_japanese")
    env.dictionary = Memory(env.engine, env.engine.schema, "finput_base")
    env.categories = load_japanese_categories()
    env.caret_property = "finput_ja_caret_state"
  else
    env.caret_property = "finput_zh_completion_editing"
    env.caret_editing = env.engine.context:get_property(env.caret_property) == "1"
    env.caret = env.engine.context.property_update_notifier:connect(function(ctx, name)
      if name ~= env.caret_property then return end
      local editing = ctx:get_property(env.caret_property) == "1"
      if editing == env.caret_editing then return end
      env.caret_editing = editing
      if lookup(ctx, env) then ctx:refresh_non_confirmed_composition() end
    end)
  end
end

function filter.fini(env)
  if env.caret then env.caret:disconnect() end
  if env.dictionary then env.dictionary:disconnect() end
end

local function chinese_unit_input(units, from)
  local parts = {}
  for i = from, #units do parts[#parts + 1] = units[i].raw end
  return (table.concat(parts):gsub("^'+", ""))
end

local function chinese_is_word(units, head, head_off, a, b)
  local labels = {}
  for i = a, b do labels[#labels + 1] = units[i].label end
  local flat = table.concat(labels)
  if #flat < 4 then return false end
  local rows = pinyin.find_exact(flat, table.concat(labels, " "), 8)
  if not rows then return false end
  local sub = head:sub(head_off[a], (head_off[b + 1] or (#head + 1)) - 1)
  for i = 2, #rows, 2 do
    if rows[i] == sub then return true end
  end
  return false
end

local function chinese_splits_word(units, head, head_off, k)
  local m = #units
  for a = math.max(1, k - 5), k - 1 do
    local max_b = math.min(m, a + 5)
    for b = k, max_b do
      local span_len = b - a + 1
      if span_len >= 3 and chinese_is_word(units, head, head_off, a, b) then
        return true
      elseif span_len == 2 and chinese_is_word(units, head, head_off, a, b) and
          not chinese_is_word(units, head, head_off, k, m) then
        return true
      end
    end
  end
  return false
end

local function chinese_completions(input, first, simplified, punct_mode, env, emit)
  local clause_prefix, clause_text
  if punct_mode then
    clause_prefix, clause_text = split_trailing(first.text, is_han_char)
    if clause_text == "" then return end
  else
    clause_prefix, clause_text = "", first.text
  end
  local head = simplified and clause_text or words.to_simplified(words.opencc_t2s(), clause_text)
  local converter = not simplified and words.opencc_s2t()
  local found = false
  local function emit_with_prefix(prefix, text, weight, remaining, categorized)
    if emit(prefix .. (converter and words.convert_opencc(converter, text) or text),
        weight, remaining, categorized) then
      found = true
    end
  end
  pinyin.completions(input, head, function(text, weight, remaining, categorized)
    emit_with_prefix(clause_prefix, text, weight, remaining, categorized)
  end)
  if found then return end

  local source = first:get_genuine()
  local preedit = first.preedit
  if punct_mode then
    if env.zh_base == nil then
      env.zh_base = Component.Translator(env.engine, "finput_base", "script_translator") or false
    end
    if not env.zh_base then return end
    local piece = Segment(0, #input)
    piece.tags = Set({"abc"})
    local stream = env.zh_base:query(input, piece)
    if not stream then return end
    source, preedit = nil, nil
    local scanned = 0
    for c in stream:iter() do
      scanned = scanned + 1
      if c._end < #input or scanned > 8 then break end
      if c._end == #input then
        local c_head = simplified and c.text or words.to_simplified(words.opencc_t2s(), c.text)
        if c_head == head then
          source = c:get_genuine()
          preedit = c.preedit
          break
        end
      end
    end
    if not source then return end
  end

  if source.type ~= "sentence" then return end
  local units = context.parse_pinyin_syllables(input, preedit, 3)
  if not units then return end
  local last_label = units[#units].label
  if #last_label == 1 and last_label ~= "a" and last_label ~= "e" and last_label ~= "o" then return end
  local head_off = utf8_offsets(head)
  local text_off = simplified and head_off or utf8_offsets(clause_text)
  if #head_off ~= #units or #text_off ~= #units then return end

  local sentence = source:to_sentence()
  if sentence then
    local starts, pos, last_start, last_len = {}, 1, 1, 0
    for _, entry in ipairs(sentence.entrys) do
      if pos > 1 and pos <= #units - 1 then
        starts[#starts + 1] = pos
      end
      local wlen = utf8.len(entry.text)
      if not wlen or wlen < 1 then starts = nil; break end
      last_start, last_len = pos, wlen
      pos = pos + wlen
    end
    if starts and pos == #units + 1 then
      for _, k in ipairs(starts) do
        local tail_input = chinese_unit_input(units, k)
        local tail_head = head:sub(head_off[k])
        local prefix = clause_prefix .. clause_text:sub(1, text_off[k] - 1)
        pinyin.completions(tail_input, tail_head, function(text, weight, remaining, categorized)
          emit_with_prefix(prefix, text, weight, remaining, categorized)
        end)
        if found then return end
      end
      -- Wanxiang sometimes packs a multi-word collocation into the last entry
      -- (e.g. 我 + 爱中华, 我 + 想去北京, 今天 + 去中华). Split inside it only
      -- at a clean boundary where no 2-char word crosses the split and a real
      -- word ends right before it, leaving compounds like 东京都 / 老百姓 intact.
      if last_len >= 3 and last_start >= 2 then
        for k = last_start + 1, #units - 1 do
          if not chinese_is_word(units, head, head_off, k - 1, k) then
            local preceded_by_word = false
            for a = math.max(1, k - 3), k - 2 do
              if chinese_is_word(units, head, head_off, a, k - 1) then
                preceded_by_word = true
                break
              end
            end
            if preceded_by_word then
              local tail_input = chinese_unit_input(units, k)
              local tail_head = head:sub(head_off[k])
              local prefix = clause_prefix .. clause_text:sub(1, text_off[k] - 1)
              pinyin.completions(tail_input, tail_head, function(text, weight, remaining, categorized)
                emit_with_prefix(prefix, text, weight, remaining, categorized)
              end)
              if found then return end
            end
          end
        end
      end
      return
    end
  end

  -- Synthetic neural-reranked sentence candidates have no Rime Sentence wrapper;
  -- try longest-first suffixes that do not cut through a dictionary word.
  for k = 2, #units - 1 do
    local tail_input = chinese_unit_input(units, k)
    local tail_head = head:sub(head_off[k])
    local rows
    pinyin.completions(tail_input, tail_head, function(text, weight, remaining, categorized)
      if not rows then rows = {} end
      rows[#rows + 1] = {text, weight, remaining, categorized}
    end)
    if rows and not chinese_splits_word(units, head, head_off, k) then
      local prefix = clause_prefix .. clause_text:sub(1, text_off[k] - 1)
      for _, row in ipairs(rows) do
        emit_with_prefix(prefix, row[1], row[2], row[3], row[4])
      end
      if found then return end
    end
  end
end

local function japanese_dict_completions(kana, code, tail_text, prefix, env, emit)
  if not env.dictionary or not env.dictionary:dict_lookup(code, true, 128) then return false end
  local checked, found = 0, false
  for entry in env.dictionary:iter_dict() do
    local text = entry.text
    if entry.remaining_code_length > 0 and #text > #tail_text and text:sub(1, #tail_text) == tail_text and
        not text:find("%d") then
      -- Verify the entire kana prefix: a romaji prefix can end inside a syllable.
      local full_code = env.dictionary:decode(entry.code)[1]
      local reading = full_code and env.japanese.reading(full_code)
      if reading and #reading > #kana and reading:sub(1, #kana) == kana and not reading:find("[ -~]") then
        emit(prefix .. text, entry.weight, #full_code - #code, env.categories[text])
        found = true
      end
    end
    checked = checked + 1
    if checked >= 256 then break end
  end
  return found
end

local function japanese_spans(kana, total_kana, first, punct_mode, env)
  local norm_kana = kana:gsub("こかいしゃ", "こがいしゃ"):gsub("おやかいしゃ", "おやがいしゃ")
      :gsub("かぶしきかいしゃ", "かぶしきがいしゃ")
  local window_offset = 0
  local query_kana = norm_kana
  if total_kana > 64 then
    window_offset = total_kana - 64
    query_kana = norm_kana:sub(window_offset * 3 + 1)
  end
  local nat = get_ja_native()
  if nat and nat.lattice_ready() then
    local _, _, _, spans = nat.sentence_spans(query_kana)
    if spans and #spans > 1 then return spans, window_offset end
    return nil, 0
  end
  env.sentence_cache = env.sentence_cache or {}
  local _, _, _, _, lua_spans = convert_sentence(query_kana, env.sentence_cache)
  if lua_spans then
    if #lua_spans > 1 then return lua_spans, window_offset end
    return nil, 0
  end
  if punct_mode or window_offset ~= 0 or not env.dictionary then return nil, 0 end
  local sentence = first:get_genuine():to_sentence()
  if not sentence then return nil, 0 end
  local spans, kpos = {}, 0
  for _, entry in ipairs(sentence.entrys) do
    local codes = env.dictionary:decode(entry.code)
    local raw = codes and codes[1]
    local reading = raw and env.japanese.reading(raw)
    local klen = reading and utf8.len(reading)
    if not klen or klen == 0 then return nil, 0 end
    spans[#spans + 1] = {start = kpos + 1, finish = kpos + klen, text = entry.text}
    kpos = kpos + klen
  end
  if kpos == total_kana and #spans > 1 then return spans, 0 end
  return nil, 0
end

local function japanese_completions(kana, code, first, punct_mode, env, emit)
  local clause_prefix, clause_text
  if punct_mode then
    clause_prefix, clause_text = split_trailing(first.text, is_japanese_char)
    if clause_text == "" then return end
  else
    clause_prefix, clause_text = "", first.text
  end
  if japanese_dict_completions(kana, code, clause_text, clause_prefix, env, emit) then return end

  if (#kana % 3) ~= 0 then return end
  local total_kana = #kana // 3
  if total_kana <= 3 then return end
  local spans, window_offset = japanese_spans(kana, total_kana, first, punct_mode, env)
  if not spans then return end

  local prefix_texts, suffix_texts = {""}, {}
  for i = 1, #spans do
    prefix_texts[i + 1] = prefix_texts[i] .. (spans[i].text or "")
  end
  suffix_texts[#spans + 1] = ""
  for i = #spans, 1, -1 do
    suffix_texts[i] = (spans[i].text or "") .. suffix_texts[i + 1]
  end

  for i = 2, #spans do
    local kana_start = window_offset + spans[i].start
    if total_kana - kana_start + 1 < 3 then break end
    local st, pt = suffix_texts[i], prefix_texts[i]
    local sub_prefix, tail_text
    if #st > 0 and #clause_text > #st and clause_text:sub(-#st) == st then
      sub_prefix = clause_text:sub(1, #clause_text - #st)
      tail_text = st
    elseif window_offset == 0 and #pt > 0 and #clause_text > #pt and clause_text:sub(1, #pt) == pt then
      sub_prefix = pt
      tail_text = clause_text:sub(#pt + 1)
    end
    if tail_text then
      local tail_kana = kana:sub((kana_start - 1) * 3 + 1)
      local tail_code = env.japanese.kana_code(tail_kana)
      if tail_code and japanese_dict_completions(tail_kana, tail_code, tail_text,
          clause_prefix .. sub_prefix, env, emit) then
        return
      end
    end
  end
end

-- Avoid tiny tails on long candidates: the added suffix must contribute at
-- least three characters and at least 40% of the complete candidate.
local function extension_is_useful(base, candidate)
  if not candidate or #candidate <= #base or candidate:sub(1, #base) ~= base then
    return false
  end
  local added = utf8.len(candidate, #base + 1)
  local total = utf8.len(candidate)
  return added ~= nil and total ~= nil and added >= 3 and added * 5 >= total * 2
end

local function frequency_order(a, b)
  if a.weight ~= b.weight then return a.weight > b.weight end
  if a.remaining ~= b.remaining then return a.remaining < b.remaining end
  return a.text < b.text
end

local function offer(first, second, reading, code, punct_mode, ctx, env)
  local matches, emitted = {}, {}
  local function collect(text, weight, remaining, categorized)
    if text == first.text or text == second or not weight or
        not extension_is_useful(first.text, text) then return false end
    local row = {text = text, weight = weight, remaining = remaining, categorized = categorized}
    local previous = matches[text]
    if not previous or frequency_order(row, previous) then matches[text] = row end
    return true
  end
  if env.japanese then
    japanese_completions(reading, code, first, punct_mode, env, collect)
  else
    chinese_completions(reading, first, ctx:get_option("simplification"), punct_mode, env, collect)
  end
  local frequent
  for _, row in pairs(matches) do
    if not frequent or frequency_order(row, frequent) then frequent = row end
  end
  if not frequent then return emitted end
  matches[frequent.text] = nil
  local fallback, useful
  for _, row in pairs(matches) do
    if not fallback or frequency_order(row, fallback) then fallback = row end
    if row.categorized and (not useful or row.remaining > useful.remaining or
        (row.remaining == useful.remaining and frequency_order(row, useful))) then
      useful = row
    end
  end

  local preedit = first.preedit
  local cycling = env.japanese and ctx:get_property("finput_ja_conversion") == ctx.input
  local function emit(text)
    local candidate = Candidate(kind, first.start, first._end, text, kind)
    candidate.preedit = cycling and text or preedit
    yield(candidate)
    emitted[text] = true
  end
  local next_match = useful or fallback
  if useful and env.engine.schema.page_size == 3 then
    -- The smallest page has only one slot after the two ordinary candidates.
    emit(useful.text)
    emit(frequent.text)
  else
    emit(frequent.text)
    if next_match then emit(next_match.text) end
  end
  return emitted
end

function filter.func(stream, env)
  local ctx = env.engine.context
  local edit = ctx:get_property(env.caret_property)
  local editing = edit == "1" or (env.japanese and edit:match("^%d+:[01]:(.*)$") == ctx.input)
  local reading, code, seg_start, punct_mode
  if not editing then reading, code, seg_start, punct_mode = lookup(ctx, env) end
  local head, second, emitted
  for candidate in stream:iter() do
    if reading and second and not inline[candidate.type] then
      -- Keep the original two shortcuts and candidates already inserted inline.
      emitted = offer(head, second, reading, code, punct_mode, ctx, env)
      reading = nil
    end
    if not emitted or not emitted[candidate.text] then yield(candidate) end
    if reading then
      if head then
        if not second and candidate.text ~= head.text then second = candidate.text end
      elseif candidate.start == seg_start and candidate._end == #ctx.input then
        head = candidate
      else
        reading = nil
      end
    end
  end
  if reading and head then offer(head, second, reading, code, punct_mode, ctx, env) end
end

return {filter = filter}
