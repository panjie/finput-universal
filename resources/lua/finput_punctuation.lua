-- One editable composition with separately converted clauses and literal marks.
local lexicon = require("finput_en_lexicon")
local mixed = require("finput_mixed")
local memory = require("finput_memory")
local option = "finput_continuous_punctuation"
local tag = "finput_punctuation_passage"
local opening = {["("]=true, ["["]=true, ["{"]=true, ["<"]=true, ['"']=true}
local M = {tag=tag, option=option, combine_forms=mixed.combine_forms}
local function enabled(ctx)
  return ctx:get_option(option) and not ctx:get_option("ascii_mode") and not ctx:get_option("ascii_punct")
end

local function forms_for_mark(ch, env, quote_counts)
  local shape = env.engine.context:get_option("full_shape") and "full_shape" or "half_shape"
  local mappings = env.engine.schema.config:get_map("punctuator/" .. shape)
  local item = mappings and mappings:get(ch)
  if not item then return end
  local value, list, map = item:get_value(), item:get_list(), item:get_map()
  if value then return {value.value} end
  if list then
    local forms = {}
    for i = 0, list.size - 1 do forms[#forms + 1] = list:get_value_at(i).value end
    if quote_counts then require("finput_words").order_symbols(env, ch, forms) end
    return #forms > 0 and forms or nil
  end
  if map then
    local commit, pair = map:get("commit"), map:get("pair")
    if commit then return {commit:get_value().value} end
    local values = pair and pair:get_list()
    if values and values.size == 2 then
      local index = (quote_counts and quote_counts[ch] or 0) % 2
      if quote_counts then quote_counts[ch] = index + 1 end
      return {values:get_value_at(index).value}
    end
  end
end
M.forms_for_mark = forms_for_mark

local function cache_signature(env)
  local ctx = env.engine.context
  local words = require("finput_words")
  local corr = env.japanese and "finput_ja_correction" or "finput_zh_correction"
  return table.concat({
    ctx:get_option("finput_english_mixed") and "1" or "0",
    ctx:get_option("finput_rerank") and "1" or "0",
    ctx:get_option("simplification") and "1" or "0",
    ctx:get_option("full_shape") and "1" or "0",
    ctx:get_option("finput_learning") and "1" or "0",
    ctx:get_option(corr) and "1" or "0",
    tostring(words.version and words.version() or 0),
    memory.application(ctx),
    ctx:get_property("finput_surrounding_context") or "",
  }, "\0")
end

function M.forms(input, env, clause_forms, quote_counts)
  local parts, reading, quotes, start = {}, {}, quote_counts or {}, 1
  local sig = cache_signature(env)
  local previous = (env.punctuation_cache_sig == sig and env.punctuation_clauses) or {}
  local clauses = {}
  while start <= #input do
    local first, last = input:find(env.clause, start)
    local forms, label
    if first then
      local raw = input:sub(first, last)
      local sealed = last < #input
      -- A quoted first clause sees the document context. Do not share its
      -- cached conversion with the same reading later in this passage.
      local after_opening = env.japanese and first == 2 and opening[input:sub(1, 1)]
      local cache_key = (after_opening and "open:" or sealed and "1:" or "0:") .. raw
      local cached = sealed and previous[cache_key]
      if cached then forms, label = cached.forms, cached.label
      else forms, label = clause_forms(raw, env, sealed, after_opening) end
      -- Reuse the preceding translation's sealed clauses while typing the tail.
      if sealed then clauses[cache_key] = {forms=forms, label=label} end
      start = last + 1
    else
      local ch = input:sub(start, start)
      local following = input:sub(start + 1, start + 1)
      local decimal = ch == "." and start > 1 and input:sub(start - 1, start - 1):match("%d") and
          (following:match("%d") or (env.japanese and input:match("^%d+%.$") ~= nil))
      -- Treat configured bracket pairs as one span, so alternatives
      -- always replace both sides together.
      if opening[ch] and ch ~= '"' and start < #input then
        forms = forms_for_mark(input:sub(start, start + 1), env, quotes)
      end
      if forms then
        forms.paired = true
        start = start + 1
      else
        forms = decimal and (env.japanese and {"．", "."} or {"."}) or
            forms_for_mark(ch, env, quotes) or {ch}
      end
      label = forms[1]
      start = start + 1
    end
    parts[#parts + 1], reading[#reading + 1] = forms, label
  end
  env.punctuation_clauses = clauses
  env.punctuation_cache_sig = sig
  local results, _, fallbacks = M.combine_forms(parts, 8)
  return results, table.concat(reading), fallbacks
end

local function init(env)
  env.japanese = env.engine.schema.schema_id == "finput_ja"
  -- '-' and '_' remain Japanese romaji keys, but are marks in Chinese.
  env.non_clause = env.japanese and "[^A-Za-z0-9'_-]" or "[^A-Za-z0-9']"
  env.clause = env.japanese and "^[A-Za-z0-9'_-]+" or "^[A-Za-z0-9']+"
end
M.init = init

M.segmentor = {init=init, func=function(segmentation, env)
  local input = segmentation.input
  if not enabled(env.engine.context) or segmentation:get_current_start_position() ~= 0 or
      not input:match("^[!-~]+$") or not input:find(env.non_clause) or
      not (input:find("[A-Za-z0-9]") or opening[input:sub(1, 1)]) then return true end
  local seg = Segment(0, #input)
  seg.tags = env.japanese and Set({"abc", tag}) or Set({tag})
  segmentation:add_segment(seg)
  return false
end}

M.processor = {init=init, func=function(key, env)
  local ctx = env.engine.context
  if key:release() or key:ctrl() or key:alt() or key:super() or key:caps() or
      not enabled(ctx) or ctx:get_property("finput_segment_layout") ~= "" then return 2 end
  local ch = key.keycode
  if ch > 0x20 and ch < 0x7f then
    local mark = string.char(ch)
    -- Numeric shortcuts and paging run earlier. Leave other standalone marks
    -- in Rime's existing punctuation menus, and let direct symbol mode commit
    -- standalone opening marks immediately.
    if (ctx:is_composing() or (opening[mark] and not ctx:get_option("finput_direct_symbols"))) and
        mark:find(env.non_clause) and forms_for_mark(mark, env) then
      if env.japanese and ctx:is_composing() then
        local cur = ctx.input
        -- Do not discard an explicit Space-conversion or Katakana/Alphabet mode;
        -- commit the chosen candidate first so list punctuation (e.g. '.')
        -- cannot mutate ctx.input and revert the selection.
        if ctx:get_property("finput_ja_conversion") == cur or
            ctx:get_property("finput_ja_katakana") == cur or
            ctx:get_property("finput_ja_alphabet") == cur then
          ctx:commit()
          return 2
        end
        require("finput_japanese").finalize_pending_n(ctx, true)
      end
      return ctx:push_input(mark) and 1 or 2
    end
  elseif not env.japanese and not key:shift() and (ch == 0x20 or ch == 0xff0d or ch == 0xff8d) then
    local seg = ctx.composition:back()
    if seg and seg:has_tag(tag) then
      if ch == 0x20 then ctx:commit()
      else
        -- As in ordinary Chinese typing, Enter confirms the unconverted
        -- reading; retain the displayed punctuation rather than raw keys.
        -- Clear Chinese left context because raw ASCII reading interrupts prose.
        local text = ctx:get_preedit().text
        ctx:clear()
        env.engine:commit_text(text)
        require("finput_context").note_commit(ctx, "")
      end
      return 1
    end
  end
  return 2
end}

local function chinese_clause(raw, env)
  local words = require("finput_words")
  local zh_mixed = require("finput_zh_mixed")
  if raw:find("[A-Z]") then
    local matched, lower = zh_mixed.mixed_forms(raw, env)
    local choices = {}
    for _, item in ipairs(matched) do choices[#choices + 1] = item.text end
    choices[#choices + 1] = raw
    for _, item in ipairs(lower) do choices[#choices + 1] = item.text end
    return choices, raw
  end
  if not raw:match("^[a-z']+$") then return {raw}, raw end
  local schema = env.engine.schema
  local ctx = env.engine.context
  local forms, seen, native_head = {}, {}, {}
  local function add(text)
    if not text or text == "" or seen[text] or #forms >= 4 then return end
    seen[text] = true
    forms[#forms + 1] = text
  end
  local faded = words.lookup(schema, raw, function(text, kind)
    add(text)
    if #native_head < 6 then
      native_head[#native_head + 1] = Candidate(kind or "finput_word", 0, #raw, text, words.marker)
    end
  end, nil, nil, memory.application(ctx))
  if env.dictionary == nil then
    env.dictionary = Component.Translator(env.engine, "", "script_translator@translator") or false
  end
  if env.dictionary and #forms < 4 then
    local piece = Segment(0, #raw)
    piece.tags = Set({"abc"})
    local stream = (faded and words.ensure_base(env) or env.dictionary):query(raw, piece)
    if stream then
      for c in stream:iter() do
        if #native_head < 6 then native_head[#native_head + 1] = c end
        if c._end < #raw then break end
        if c._end == #raw and (c.type ~= "user_phrase" or words.native_visible(schema.schema_id, raw, c.text)) then
          add(c.text)
          if #forms == 4 then break end
        end
      end
    end
  end
  local word = ctx:get_option("finput_english_mixed") and not ctx:get_option("ascii_mode") and
      lexicon.lookup(raw)
  if word then
    if not zh_mixed.is_pinyin_span(raw, false) and
        not (native_head[1] and native_head[1].type == "finput_word") then
      local out, out_seen = {}, {}
      local function push(t)
        if t and t ~= "" and not out_seen[t] and #out < 4 then
          out_seen[t] = true
          out[#out + 1] = t
        end
      end
      push(word)
      if word ~= raw then push(raw) end
      for _, f in ipairs(forms) do push(f) end
      forms, seen = out, out_seen
    else
      add(word)
    end
  else
    local promoted = zh_mixed.promote_lowercase(env, raw, native_head)
    if promoted and promoted.text and promoted.text ~= "" then
      local out, out_seen = {promoted.text}, {[promoted.text] = true}
      for _, f in ipairs(forms) do
        if not out_seen[f] and #out < 4 then
          out_seen[f] = true
          out[#out + 1] = f
        end
      end
      forms, seen = out, out_seen
    end
  end
  if #forms > 0 and #forms < 4 and not seen[raw] then forms.fallback = #forms + 1 end
  add(raw)
  return forms, raw
end

M.chinese = {init=init, func=function(input, seg, env)
  if not seg:has_tag(tag) then
    env.punctuation_clauses = nil
    env.punctuation_cache_sig = nil
    return
  end
  local forms, reading, fallbacks = M.forms(input, env, chinese_clause)
  for _, text in ipairs(forms) do
    local kind = fallbacks[text] and "finput_punctuation_raw" or tag
    local c = Candidate(kind, seg.start, seg._end, text, "")
    c.preedit = reading
    yield(c)
  end
end}
return M
