-- Inline non-conversion ("vv") state shared by Chinese and Japanese schemas.
-- Pressing "vv" enters a literal English-like span without closing the
-- candidate window; pressing "vv" again exits and resumes normal conversion
-- inside the same composition.
local context = require("finput_context")
local lexicon = require("finput_en_lexicon")
local mixed = require("finput_mixed")
local punctuation = require("finput_punctuation")
local words = require("finput_words")

local OPEN = "\x1e"
local CLOSE = "\x1f"
local OPEN_BYTE = 0x1e
local CLOSE_BYTE = 0x1f
local TAG = "finput_raw"

local M = {
  open = OPEN,
  close = CLOSE,
  tag = TAG,
}

local function last_byte(s, target)
  for i = #s, 1, -1 do
    if s:byte(i) == target then return i end
  end
  return nil
end

function M.has_raw(input)
  return input ~= nil and input:find(OPEN, 1, true) ~= nil
end

function M.is_active(input)
  if not input or input == "" then return false end
  local open_pos = last_byte(input, OPEN_BYTE)
  if not open_pos then return false end
  local close_pos = last_byte(input, CLOSE_BYTE)
  return not close_pos or open_pos > close_pos
end

local function parse_spans(input)
  local spans = {}
  local pos, n = 1, #input
  while pos <= n do
    local open_pos = input:find(OPEN, pos, true)
    if not open_pos then
      local tail = input:sub(pos)
      if tail ~= "" then spans[#spans + 1] = {raw = false, text = tail} end
      break
    end
    if open_pos > pos then
      spans[#spans + 1] = {raw = false, text = input:sub(pos, open_pos - 1)}
    end
    local close_pos = input:find(CLOSE, open_pos + 1, true)
    if close_pos then
      spans[#spans + 1] = {raw = true, text = input:sub(open_pos + 1, close_pos - 1)}
      pos = close_pos + 1
    else
      spans[#spans + 1] = {raw = true, text = input:sub(open_pos + 1)}
      break
    end
  end
  return spans
end
M.parse_spans = parse_spans

local mode = "finput_ja_conversion"
local cursor_prop = "finput_raw_cursor"
local stops_prop = "finput_raw_stops"
local caret_prop = "finput_raw_caret"
local choice_prop = "finput_raw_choice"

function M.plain(input)
  return (input:gsub("[\x1e\x1f]", ""))
end

-- A preceding complete reading ending in n can take vv immediately. On a
-- third v, prefer the longer valid nü reading (xia-nv + vv, da-nv + vv).
local function vowel_prefix(input, env)
  local tail = input:match("[A-Za-z']+$")
  if not tail or not tail:find("[nljqxy]$") then return false end
  local pieces = env.zh_mixed.segment(tail)
  if pieces and pieces[#pieces].kind == "en" then return false end
  if not pieces and (tail:find("[A-Z]") or lexicon.lookup(tail)) then return false end
  local code = pieces and pieces[#pieces].raw or tail
  return code:sub(-1) ~= "n" or not env.zh_mixed.is_pinyin_span(code, false)
end

local function replace(ctx, input)
  if input == "" then ctx:clear() else ctx.input = input end
end

local function close_literal(ctx, base)
  if base:sub(-1) == OPEN then
    replace(ctx, base:sub(1, -2))
  else
    ctx.input = base .. CLOSE
  end
end

-- Only the unconfirmed part of the composition is translated here. Get the
-- confirmed surface from Rime, even when it differs from the first choice.
local function typed_text(ctx)
  local seg = ctx.composition:back()
  if not seg or seg.start == 0 then return M.plain(ctx.input) end
  local selected = ctx:get_selected_candidate()
  local visible = ctx:get_commit_text()
  local prefix = selected and visible:sub(1, #visible - #selected.text) or ""
  return M.plain(prefix .. ctx.input:sub(seg.start + 1))
end

local function commit_typed(ctx, env)
  local text = typed_text(ctx)
  ctx:clear()
  words.interrupt(ctx)
  if text ~= "" then
    env.engine:commit_text(text)
    context.note_commit(ctx, "")
  end
end

-- Keep Rime's physical caret at the end. Positions published by the
-- translator are boundaries between visible characters/kana, never markers.
local function cursor(ctx)
  local at, saved = ctx:get_property(cursor_prop):match("^(%d+):(.*)$")
  return saved == ctx.input and tonumber(at) or #ctx.input
end
M.cursor = cursor

local function set_cursor(ctx, at, input)
  ctx:set_property(cursor_prop, at < #input and (at .. ":" .. input) or "")
end

function M.erase_before(ctx, at, count)
  local updated = ctx.input:sub(1, at - count) .. ctx.input:sub(at + 1)
  set_cursor(ctx, at - count, updated)
  replace(ctx, updated)
end

local function edit(ctx, key, code, env)
  local input, at = ctx.input, cursor(ctx)
  local click = code == "F23" and tonumber(ctx:get_property("finput_raw_click"))
  local moving = click or code == "Control+Left" or code == "Control+Right" or
      code == "Home" or code == "End"
  local deleting = code == "BackSpace" or code == "Delete" or code == "Control+BackSpace"
  if not moving and not deleting then
    if at == #input or key:ctrl() or key.keycode < 0x21 or key.keycode > 0x7e then return false end
    -- Outside a literal only spelling keys edit in place. In particular,
    -- keep digit selection and punctuation with their normal processors.
    local spelling = code:match("^[a-z]$") or code == "apostrophe" or
        env.japanese and (code == "minus" or code == "underscore")
    if not spelling and not M.is_active(input:sub(1, at)) then return false end
  end
  local stops, index = {}, 1
  for raw, pos in ctx:get_property(stops_prop):gmatch("(%d+),(%d+)") do
    local stop = {raw=tonumber(raw), pos=tonumber(pos)}
    stops[#stops + 1] = stop
    if click and stop.pos <= click or not click and stop.raw <= at then index = #stops end
  end
  if #stops == 0 then return moving or deleting end
  if moving then
    if code == "Home" then index = 1
    elseif code == "End" then index = #stops
    elseif code == "Control+Left" then index = math.max(1, index - 1)
    elseif code == "Control+Right" then index = math.min(#stops, index + 1) end
    set_cursor(ctx, stops[index].raw, input)
    ctx:set_property(caret_prop, tostring(stops[index].pos))
    return true
  end
  local a, b, text = at, at, ""
  if deleting then
    if code == "Delete" then
      if index == #stops then return true end
      b = stops[index + 1].raw
    else
      if index == 1 then return true end
      a = stops[index - 1].raw
    end
    -- The first/last character of a literal owns its adjacent delimiter.
    -- Retain the delimiter until the final character is deleted.
    local cut = input:sub(a + 1, b)
    if cut:sub(1, 1) == OPEN and cut:sub(-1) ~= CLOSE then a = a + 1 end
    if cut:sub(-1) == CLOSE and cut:sub(1, 1) ~= OPEN then b = b - 1 end
  else
    text = string.char(key.keycode)
  end
  local updated = input:sub(1, a) .. text .. input:sub(b + 1)
  local target = a + #text
  if updated:sub(target + 1, target + 1) == CLOSE then target = target + 1 end
  if updated:sub(target, target) == OPEN then target = target - 1 end
  if env.japanese and not M.has_raw(updated) then
    env.ja.set_caret_state(ctx, target, false, updated)
    ctx:set_property(cursor_prop, "")
  else
    set_cursor(ctx, target, updated)
  end
  replace(ctx, updated)
  return true
end

local processor = {}

function processor.init(env)
  env.japanese = env.engine.schema.schema_id == "finput_ja"
  words.paging.init(env)
  if env.japanese then env.ja = require("finput_japanese")
  else env.zh_mixed = require("finput_zh_mixed") end
  env.update = env.engine.context.update_notifier:connect(function(ctx)
    if ctx.input == "" then
      -- The ordinary first v can commit a number or a converted word and
      -- start a new reading in the same keystroke. Keep it until the next key.
      env.exit, env.closed, env.ambiguous = nil, nil, nil
      for _, name in ipairs({cursor_prop, choice_prop, caret_prop, stops_prop}) do
        if ctx:get_property(name) ~= "" then ctx:set_property(name, "") end
      end
    end
  end)
end

function processor.fini(env)
  env.update:disconnect()
end

local function remember_preview(ctx, input)
  local open = last_byte(input, OPEN_BYTE)
  local seg = ctx.composition:back()
  local selected = ctx:get_selected_candidate()
  if not seg or not selected or open <= seg.start + 1 then return end
  local literal = input:sub(open + 1)
  local prefix = selected.text:sub(1, #selected.text - #literal)
  ctx:set_property(choice_prop, input:sub(seg.start + 1, open) .. "\t" .. prefix)
end

function processor.func(key, env)
  local ctx = env.engine.context
  if key:release() or ctx:get_option("ascii_mode") or
      ctx:get_property("finput_segment_layout") ~= "" then return 2 end
  local kc = key.keycode
  if kc >= 0xffe1 and kc <= 0xffee then return 2 end
  local input = ctx.input
  local enter, exit, closed, ambiguous = env.enter, env.exit, env.closed, env.ambiguous
  env.enter, env.exit, env.closed, env.ambiguous = nil, nil, nil, nil
  if key:alt() or key:super() or key:caps() then return 2 end
  local v = kc == 0x76 and not key:shift() and not key:ctrl()
  local has_raw = M.has_raw(input)
  local active = has_raw and M.is_active(input)
  local converting = env.japanese and input ~= "" and ctx:get_property(mode) == input
  -- Only gate entry. A span already being composed must remain editable
  -- and accept the exit sequence even if the option changes meanwhile.
  if v and not active and ctx:get_option("finput_vv_raw_mode") and ctx.caret_pos == #input and
      (not env.japanese or not env.ja.get_caret_state(ctx)) and
      (not has_raw or cursor(ctx) == #input) then
    if closed == input then
      -- dev + vv: on the third v move the first one back inside the span.
      ctx.input = input:sub(1, -2) .. "v" .. CLOSE
      return 1
    end
    if enter and (input == enter .. "v" or input == "v") then
      local base = input:sub(1, -2)
      if base:sub(-1) == CLOSE then
        ctx.input = base:sub(1, -2)
      else
        local can_extend_nv = false
        if not env.japanese and base:match("n$") then
          local alpha = base:match("[a-z']+$")
          local selected = ctx:get_selected_candidate()
          can_extend_nv = alpha and env.zh_mixed.is_pinyin_span(alpha .. "v", false)
              and selected and selected._end == #input and selected:get_genuine().type ~= "sentence"
        end
        ctx.input = base .. OPEN
        if can_extend_nv then env.ambiguous = ctx.input end
      end
      return 1
    end
    -- Observe the first v without overriding the normal numeric, punctuation,
    -- romaji or spelling processors. They decide whether the key starts a word.
    if env.japanese or not vowel_prefix(input, env) then env.enter = input end
    return 2
  end
  if not has_raw then return 2 end
  local code = key:repr()
  local printable = not key:ctrl() and kc >= 0x21 and kc <= 0x7e
  if active and printable then
    if converting then
      remember_preview(ctx, input)
      ctx:set_property(mode, "")
    end
    if v and ambiguous == input then
      ctx.input = input:sub(1, -2) .. "v" .. OPEN
    elseif v and exit == input then
      close_literal(ctx, input:sub(1, -2))
      if ctx.input:sub(-1) == CLOSE then env.closed = ctx.input end
    else
      ctx:push_input(string.char(kc))
      if v then env.exit = ctx.input end
    end
    return 1
  end
  if code == env.prev or code == env.next then
    if words.paging.func(key, env) == 1 then return 1 end
  end
  if active and key:ctrl() then
    local slot = words.candidate_slot(code, true)
    if slot then
      words.commit_slot(ctx, env, slot)
      return 1
    end
    if code == "Control+BackSpace" then
      local start = last_byte(input, OPEN_BYTE)
      replace(ctx, input:sub(1, start == #input and start - 1 or start))
      return 1
    end
  end
  if code == "Escape" or code == "BackSpace" then
    if converting then
      ctx:set_property(mode, "")
      ctx:refresh_non_confirmed_composition()
      return 1
    end
    if code == "Escape" then ctx:clear(); return 1 end
  end
  if code == "Tab" and active then
    close_literal(ctx, input)
    return 1
  end
  if code == "space" or kc == 0xff0d or kc == 0xff8d then
    if input == OPEN then ctx:clear(); return 1 end
    if env.japanese then return env.ja.processor(key, env) end
    if code == "space" then ctx:commit() else commit_typed(ctx, env) end
    return 1
  end
  if active then
    if code == "BackSpace" then ctx:pop_input(1); return 1 end
    if not ctx:has_menu() and (code == "Left" or code == "Right") then return 1 end
  else
    if code == "Control+k" and code ~= env.prev and code ~= env.next then
      local prop = env.japanese and "finput_ja_alphabet" or env.zh_mixed.alphabet_prop
      local alphabet = ctx:get_property(prop) == input
      local kana = env.japanese and ctx:get_property("finput_ja_katakana") == input
      ctx:set_property(mode, "")
      ctx:set_property(prop, (env.japanese and kana or not env.japanese and not alphabet) and input or "")
      if env.japanese then ctx:set_property("finput_ja_katakana", not alphabet and not kana and input or "") end
      ctx:refresh_non_confirmed_composition()
      return 1
    end
    if not converting and cursor(ctx) == #input then
      if code == "Control+BackSpace" and input:sub(-1) == CLOSE then
        replace(ctx, input:sub(1, last_byte(input, OPEN_BYTE) - 1))
        return 1
      elseif code == "BackSpace" and input:sub(-1) ~= CLOSE then
        -- The normal editor knows how to erase a kana, English letter or
        -- punctuation key. Only the boundary itself needs special handling.
        return 2
      end
    end
    if not converting and edit(ctx, key, code, env) then return 1 end
    if printable and (not ctx:get_option(punctuation.option) or ctx:get_option("ascii_punct")) then
      local ch = string.char(kc)
      if ch:match(env.japanese and "[^A-Za-z0-9'_-]" or "[^A-Za-z0-9']") then
        ctx:commit()
        return 2
      end
    end
  end
  -- No navigator or editor may place the physical caret inside a marker.
  if kc == 0xff50 or kc == 0xff57 or kc == 0xffff or code == "Control+Left" or
      code == "Control+Right" then return 1 end
  return 2
end

local segmentor = {}

function segmentor.func(segmentation, env)
  local ctx = env.engine.context
  if ctx:get_option("ascii_mode") then return true end
  local input = segmentation.input
  local start = segmentation:get_current_start_position()
  if not input:find(OPEN, start + 1, true) then return true end
  local seg = Segment(start, #input)
  seg.tags = Set({TAG})
  segmentation:add_segment(seg)
  return false
end

local function cache_signature(env)
  local ctx = env.engine.context
  local corr = env.japanese and "finput_ja_correction" or "finput_zh_correction"
  return table.concat({
    ctx:get_option("finput_english_mixed") and "1" or "0",
    ctx:get_option("finput_rerank") and "1" or "0",
    ctx:get_option("simplification") and "1" or "0",
    ctx:get_option("full_shape") and "1" or "0",
    ctx:get_option("finput_learning") and "1" or "0",
    ctx:get_option(corr) and "1" or "0",
    ctx:get_option(punctuation.option) and "1" or "0",
    tostring(words.version and words.version() or 0),
    ctx:get_property("finput_application") or "",
    ctx:get_property("finput_surrounding_context") or "",
  }, "\0")
end

local function convert_chinese_clause(raw, env, left_context)
  local ctx = env.engine.context
  local zh_mixed = env.zh_mixed
  if raw:find("[A-Z]") then
    local matched, lower, preedit = zh_mixed.mixed_forms(raw, env)
    local choices, seen = {}, {}
    local function add(t)
      if t and t ~= "" and not seen[t] and #choices < 6 then
        seen[t] = true
        choices[#choices + 1] = t
      end
    end
    for _, item in ipairs(matched) do add(item.text) end
    add(raw)
    for _, item in ipairs(lower) do add(item.text) end
    return #choices > 0 and choices or {raw}, preedit or raw
  end
  if not raw:match("^[a-z']+$") then return {raw}, raw end
  local forms, preedit = zh_mixed.convert_zh_segment(raw, env, false, left_context)
  local word = ctx:get_option("finput_english_mixed") and not ctx:get_option("ascii_mode") and
      lexicon.lookup(raw)
  if word then
    local out, seen = {}, {}
    local function add(t)
      if t and t ~= "" and not seen[t] and #out < 6 then
        seen[t] = true
        out[#out + 1] = t
      end
    end
    if not zh_mixed.is_pinyin_span(raw, false) then
      add(word)
      if word ~= raw then add(raw) end
      for _, f in ipairs(forms) do add(f) end
    else
      for _, f in ipairs(forms) do add(f) end
      add(word)
    end
    forms = out
  else
    local native_head = {}
    for i = 1, math.min(6, #forms) do
      local c = Candidate("phrase", 0, #raw, forms[i], "")
      c.preedit = preedit
      native_head[i] = c
    end
    local promoted = zh_mixed.promote_lowercase(env, raw, native_head)
    if promoted and promoted.text and promoted.text ~= "" then
      local out, seen = {promoted.text}, {[promoted.text] = true}
      for _, f in ipairs(forms) do
        if not seen[f] and #out < 6 then
          seen[f] = true
          out[#out + 1] = f
        end
      end
      forms = out
      if promoted.preedit and promoted.preedit ~= "" then preedit = promoted.preedit end
    end
  end
  return #forms > 0 and forms or {raw}, preedit or raw
end

local function convert_chinese_span(raw, env, left_context, quotes)
  local ctx = env.engine.context
  if ctx:get_option(punctuation.option) and not ctx:get_option("ascii_punct") and
      raw:find("[^A-Za-z0-9']") then
    local running = left_context
    local forms, label = punctuation.forms(raw, env, function(clause_raw)
      local cf, cp = convert_chinese_clause(clause_raw, env, running)
      if cf[1] then running = running .. cf[1] end
      return cf, cp
    end, quotes)
    return #forms > 0 and forms or {raw}, label or raw
  end
  return convert_chinese_clause(raw, env, left_context)
end

local function convert_japanese_clause(raw, env, sealed, after_en, running_ctx)
  local ctx = env.engine.context
  local ja = env.ja
  local ja_mixed = env.ja_mixed
  local use_rerank = ctx:get_option("finput_rerank")
  -- Keep the same mixed alphabet, digit and decimal forms as the regular
  -- punctuation path. Kana clauses also need the surrounding noun context.
  if not raw:match("^[a-z'_-]+$") then return ja.clause_forms(raw, env, sealed) end
  local word = ctx:get_option("finput_english_mixed") and not ctx:get_option("ascii_mode") and
      lexicon.lookup(raw)
  if word and ja.reading(raw):find("[ -~]") then
    local out = {word}
    if word ~= raw then out[2] = raw end
    return out, word
  end
  local forms, jp_kana = ja_mixed.convert_jp_segment(raw, not sealed, env, false, use_rerank, after_en, running_ctx)
  if not sealed then
    local full_kana, _, pending_n = ja.reading(raw)
    if pending_n and raw ~= "n" then
      jp_kana = full_kana:sub(1, #full_kana - #"ん") .. "n"
    end
  end
  local promoted = ja_mixed.promote_lowercase(env, raw, {})
  if promoted and promoted.text and promoted.text ~= "" then
    local out, seen = {promoted.text}, {[promoted.text] = true}
    for _, f in ipairs(forms) do
      if not seen[f] and #out < 6 then
        seen[f] = true
        out[#out + 1] = f
      end
    end
    forms = out
  end
  return #forms > 0 and forms or {raw}, jp_kana or raw
end

local function convert_japanese_span(raw, env, sealed, after_en, running_ctx, quotes)
  local ctx = env.engine.context
  if ctx:get_option(punctuation.option) and not ctx:get_option("ascii_punct") and
      raw:find(env.non_clause) and not env.ja.split_decimal_input(raw) then
    local running = running_ctx
    local first_after = after_en
    local forms, label = punctuation.forms(raw, env, function(clause_raw, _, clause_sealed)
      local cf, ck = convert_japanese_clause(clause_raw, env, sealed or clause_sealed, first_after, running)
      first_after = false
      if cf[1] then running = env.ja.active_sentence_context(running .. cf[1]) end
      return cf, ck
    end, quotes)
    return #forms > 0 and forms or {raw}, label or raw
  end
  return convert_japanese_clause(raw, env, sealed, after_en, running_ctx)
end

-- Map visible boundaries to input bytes. The first and last characters
-- of a literal own its delimiters, so the caret never lands on a marker.
local function publish_stops(ctx, env, spans, seg, cycling, alphabet)
  if cycling or M.is_active(ctx.input) then
    ctx:set_property(caret_prop, "")
    ctx:set_property(stops_prop, "")
    return
  end
  local raw, pos, caret = seg.start, 0, 0
  local at, stops = cursor(ctx), {}
  local function stop()
    stops[#stops + 1] = raw .. "," .. pos
    if raw <= at then caret = pos end
  end
  local function letters(text, label)
    local start = raw
    for _, cp in utf8.codes(label) do
      pos = pos + (cp > 0xffff and 2 or 1)
      if cp ~= 32 or text:sub(raw - start + 1, raw - start + 1) == "'" then
        raw = raw + 1
        stop()
      end
    end
  end
  stop()
  for i, sp in ipairs(spans) do
    if i > 1 and not env.japanese and not alphabet then pos = pos + 1 end
    if sp.raw then
      raw = raw + 1
      for j = 1, #sp.text do
        raw = raw + (j == #sp.text and 2 or 1)
        pos = pos + 1
        stop()
      end
    elseif sp.units then
      for _, unit in ipairs(sp.units) do
        if unit.literal and #unit.raw == utf8.len(unit.label) then
          letters(unit.raw, unit.label)
        else
          raw = raw + #unit.raw
          for _, cp in utf8.codes(unit.label) do pos = pos + (cp > 0xffff and 2 or 1) end
          stop()
        end
      end
    else
      letters(sp.text, sp.label)
    end
  end
  ctx:set_property(stops_prop, table.concat(stops, " "))
  -- A confirmed prefix has its own display offsets in Rime.
  ctx:set_property(caret_prop, seg.start == 0 and tostring(caret) or "")
end

-- Never turn an unaligned conversion into a single destructive Delete.
-- Use the same reading units as ordinary kana editing and Clause Studio.
local function editable_label(sp, label, env, pending, katakana)
  local text = sp.text
  if label:lower() == text:lower() then return label end
  if not env.japanese then
    local visible = utf8.len((label:gsub(" ", "")))
    local _, apostrophes = text:gsub("'", "")
    if visible == #text or visible + apostrophes == #text then return label end
    return text
  end
  if text:find("[A-Z]") then
    local units = require("finput_studio_decode").mixed_units(env, text, true, true)
    if not units then return text end
    local labels = {}
    for i, unit in ipairs(units) do labels[i] = unit.label end
    sp.units = units
    return table.concat(labels)
  end
  local units, reading = env.ja.reading_units(text, nil, katakana, pending)
  if utf8.len(reading) ~= utf8.len(label) then return text end
  sp.units = units
  return label
end

local translator = {}

function translator.init(env)
  env.japanese = env.engine.schema.schema_id == "finput_ja"
  punctuation.init(env)
  if env.japanese then
    env.committed = context.init(env.engine.context)
    env.dictionary = Component.Translator(env.engine, "", "script_translator@translator")
    env.base = Component.Translator(env.engine, "finput_base", "script_translator")
    env.ja = require("finput_japanese")
    env.ja_mixed = require("finput_ja_mixed")
  else
    env.zh_mixed = require("finput_zh_mixed")
  end
end

function translator.fini(env)
  if env.committed then
    context.fini(env.committed)
    env.committed = nil
  end
end

function translator.func(input, seg, env)
  if not seg:has_tag(TAG) then
    env.raw_cache = nil
    env.raw_cache_sig = nil
    return
  end
  local ctx = env.engine.context
  if ctx:get_property("finput_segment_layout") ~= "" then return end
  local spans = parse_spans(input)
  local has_content = false
  for _, sp in ipairs(spans) do
    if sp.text ~= "" then has_content = true; break end
  end
  if not has_content then
    -- Idle "vv" with no characters typed yet: yield no candidates;
    -- engine.hpp supplies the placeholder preedit so the popup stays visible.
    return
  end

  local sig = cache_signature(env)
  local prev_cache = (env.raw_cache_sig == sig and env.raw_cache) or {}
  local next_cache = {}
  local parts, preedit_parts = {}, {}

  local running_ctx = ""
  if env.japanese then
    if ctx:get_option("finput_rerank") and env.committed then
      running_ctx = env.ja.active_sentence_context(context.get(env.committed, ctx))
    end
  else
    if ctx:get_option("finput_rerank") then
      local raw_ctx = ctx:get_property("finput_surrounding_context") or ""
      if raw_ctx ~= "" and raw_ctx ~= "\1" then
        env.raw_opencc = env.raw_opencc or words.opencc_t2s()
        running_ctx = words.to_simplified(env.raw_opencc, raw_ctx):gsub("[A-Za-z]+", "某")
      end
    end
  end

  local after_raw, quotes, offset = false, {}, 0
  local chosen, surface = ctx:get_property(choice_prop):match("^(.-)\t(.*)$")
  local alphabet = ctx:get_property(env.japanese and "finput_ja_alphabet" or "finput_zh_alphabet") == ctx.input
  local kana = env.japanese and ctx:get_property("finput_ja_katakana") == ctx.input
  for idx, sp in ipairs(spans) do
    if sp.raw then
      if chosen and #chosen == offset + 1 and input:sub(1, #chosen) == chosen then
        local prefix = mixed.combine_forms(parts, 8)
        local alternatives = {surface}
        for _, form in ipairs(prefix) do
          if form ~= surface then alternatives[#alternatives + 1] = form end
        end
        parts = {alternatives}
        running_ctx = env.ja.active_sentence_context(surface)
      end
      offset = offset + #sp.text + 2
      if sp.text ~= "" then
        parts[#parts + 1] = {sp.text}
        preedit_parts[#preedit_parts + 1] = sp.text
        if not env.japanese then
          running_ctx = running_ctx .. "某"
        end
        after_raw = true
      end
    elseif sp.text ~= "" then
      offset = offset + #sp.text
      local sealed = idx < #spans
      local cache_key = (sealed and "1:" or "0:") .. (after_raw and "1:" or "0:") ..
          running_ctx .. "\0" .. sp.text
      local cached = not sp.text:find('"') and prev_cache[cache_key]
      local forms, label
      if cached then
        forms, label = cached.forms, cached.label
      elseif env.japanese then
        forms, label = convert_japanese_span(sp.text, env, sealed, after_raw, running_ctx, quotes)
      else
        forms, label = convert_chinese_span(sp.text, env, running_ctx, quotes)
      end
      if sealed then
        next_cache[cache_key] = {forms = forms, label = label}
      end
      if alphabet then label = sp.text
      elseif kana then label = env.ja.katakana(label) end
      label = editable_label(sp, label, env, not sealed, kana)
      sp.label = label
      parts[#parts + 1] = forms
      preedit_parts[#preedit_parts + 1] = label
      if forms[1] then
        if env.japanese then
          running_ctx = env.ja.active_sentence_context(running_ctx .. forms[1])
        else
          running_ctx = running_ctx .. forms[1]:gsub("[A-Za-z]+", "某")
        end
      end
      after_raw = false
    end
  end

  env.raw_cache = next_cache
  env.raw_cache_sig = sig

  local results = mixed.combine_forms(parts, 8)
  local reading_text = table.concat(preedit_parts, env.japanese and "" or " ")
  local cycling = env.japanese and ctx:get_property(mode) == ctx.input
  if alphabet or kana then
    reading_text = alphabet and M.plain(input) or reading_text
    table.insert(results, 1, reading_text)
  end
  publish_stops(ctx, env, spans, seg, cycling, alphabet)
  for _, text in ipairs(results) do
    local c = Candidate(TAG, seg.start, seg._end, text, "")
    c.preedit = cycling and text or reading_text
    yield(c)
  end
end

M.processor = processor
M.segmentor = segmentor
M.translator = translator
return M
