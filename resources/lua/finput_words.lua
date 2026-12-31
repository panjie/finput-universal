-- Use one database handle for all schemas and sessions in this Rime process.
local context = require("finput_context")
local digits = require("finput_digits")
local lexicon = require("finput_en_lexicon")
local memory = require("finput_memory")
local db
local learned_version = 0
local learned_cache, learned_cache_count = {}, 0
local assembled_readings = {}
local flexible_postings = setmetatable({}, {__mode = "k"})
local chinese_prefix, japanese_prefix = "finput_zh/", "finput_ja/"
local chinese_usage = "finput_zh_usage/"
local japanese_usage = "finput_ja_usage/"
local learned_initials, indexed_readings = {}, {}
local learned_flexible, indexed_flexible = {}, {}
local configured_flexible = {}
local configured_matches = {}
local indexed_db
local reverse_pinyin
local char_readings = {}
local syllable_form_cache = {}
local initials_type = "finput_initials:"
local reading_type = "finput_reading:"
local configured_initials_type = "finput_configured_initials:"
local deleted_path = (os.getenv("FINPUT_PROFILE") or "profile") .. "/finput_deleted_words.log"
local deleted
local marker = "finput_user_word"
local learned_marker = "finput_learned_word"
local promoted_marker = "finput_promoted_word"
-- Names shared with engine.cpp; see docs/protocol.md.
local correction = "finput_correction"
local japanese_fuzzy = "finput_ja_fuzzy"
local grid_page = "finput_grid_page"
local paged = "paged"
local segment_code = "finput_segment_code"
-- Text typed outside Rime's input, such as a fullwidth character, manual
-- segmentation commit or Japanese decimal point, must not join the words on
-- either side into one learned phrase. The count tells whether anything was
-- typed between two commits.
local interruption_key = "finput_interruptions"
local function interruption_count(ctx)
  return tonumber(ctx and ctx:get_property(interruption_key)) or 0
end
local function interrupt(ctx)
  if not ctx then return end
  ctx:set_property(interruption_key, tostring(interruption_count(ctx) + 1))
end

local bracket_pairs = {["("]="()", ["["]="[]", ["{"]="{}", ["<"]="<>"}
local function complete_symbol_pair(env, ctx, text)
  if not ctx:get_option("finput_auto_pair_symbols") or ctx:get_option("ascii_mode") or
      ctx:get_option("ascii_punct") or ctx:get_property("finput_commit_caret_supported") ~= "1" or
      ctx:get_property("finput_segment_layout") ~= "" then return end
  local seg = ctx.composition:back()
  if not seg or seg._end ~= #ctx.input then return end
  local key = ctx.input:sub(seg.start + 1, seg._end)
  local pair_key = bracket_pairs[key]
  if not pair_key and key ~= "'" and key ~= '"' then return end
  local shape = ctx:get_option("full_shape") and "full_shape" or "half_shape"
  local mappings = env.engine.schema.config:get_map("punctuator/" .. shape)
  local item = mappings and mappings:get(pair_key or key)
  if not item then return end

  local function match(opener, closer)
    if opener == "" or closer == "" or text:sub(-#opener) ~= opener then return false end
    -- Rime owns the left symbol and its learning. The engine adds the right
    -- symbol to the actual commit and tells TSF where to leave the caret.
    ctx:set_property("finput_commit_pair", opener .. "\t" .. closer)
    return true
  end
  if pair_key then
    local forms = item:get_list()
    if not forms then return end
    for i = 0, forms.size - 1 do
      local pair = forms:get_value_at(i).value
      if utf8.len(pair) == 2 then
        local right = utf8.offset(pair, 2)
        if match(pair:sub(1, right - 1), pair:sub(right)) then return end
      end
    end
  else
    local map = item:get_map()
    local definition = map and map:get("pair")
    local forms = definition and definition:get_list()
    if forms and forms.size == 2 then match(forms:get_value_at(0).value, forms:get_value_at(1).value) end
  end
end

-- Direct symbols and Enter on an unbrowsed Chinese symbol accept the preview
-- without recording the default as an explicit symbol preference.
local function commit_symbol_preview(env)
  local ctx = env.engine.context
  local text = ctx:get_preedit().text
  complete_symbol_pair(env, ctx, text)
  ctx:clear()
  interrupt(ctx)
  env.engine:commit_text(text)
  context.note_commit(ctx, text)
end
local function candidate_slot(code, ctrl)
  local digit = code:match(ctrl and "^Control%+(%d)$" or "^(%d)$")
  return digit and (tonumber(digit) + 9) % 10
end
local function commit_slot(ctx, env, slot)
  local seg = ctx.composition:back()
  local size = tonumber(ctx:get_property(grid_page)) or env.engine.schema.page_size
  if not seg or slot >= size then return false end
  local index = seg.selected_index - seg.selected_index % size + slot
  if not seg:get_candidate_at(index) then return false end
  seg.selected_index = index
  ctx:commit()
  return true
end
-- A symbol has no reading. Keep its preference outside the word indexes,
-- scoped to the language, width mode and exact key or bracket pair.
-- Three of the last five choices change the default. Until then keep the
-- previous default, so one occasional alternative never moves the menu.
local function symbol_preference(env, input, choice)
  if not db or #input == 0 or #input > 2 or input:find("[^%p]") then return end
  local ctx = env.engine.context
  if ctx:get_option("ascii_mode") or ctx:get_option("ascii_punct") then return end
  local shape = ctx:get_option("full_shape") and "full_shape" or "half_shape"
  local schema = env.engine.schema
  local key = "symbol_usage/" .. schema.schema_id .. "/" .. shape .. "/" .. input
  local value = db:fetch(key) or ""
  local preferred, history = value:match("^([^\t]*)\t(.*)$")
  if not choice then return preferred end
  local mapping = schema.config:get_map("punctuator/" .. shape)
  local item = mapping and mapping:get(input)
  local list = item and item:get_list()
  if not list then return end
  for i = 0, list.size - 1 do
    if list:get_value_at(i).value == choice then
      local recent, hits = {choice}, 1
      for old in (history or ""):gmatch("[^\t]+") do
        if #recent == 5 then break end
        recent[#recent + 1] = old
        if old == choice then hits = hits + 1 end
      end
      if hits >= 3 then preferred = choice end
      local updated = (preferred or "") .. "\t" .. table.concat(recent, "\t")
      if updated ~= value then db:update(key, updated) end
      return
    end
  end
end

local function order_symbols(env, input, forms)
  local preferred = symbol_preference(env, input)
  if not preferred or preferred == "" then return end
  for i = 2, #forms do
    if forms[i] == preferred then
      table.insert(forms, 1, table.remove(forms, i))
      return
    end
  end
end

-- Japanese digits default to halfwidth. Keep one global width preference
-- scoped to the Japanese schema: three of the last five numeric commits with
-- halfwidth or fullwidth digits switch the default across all Japanese digit
-- menus (plain numbers, decimals, mixed readings, numeric associations, and
-- Clause Studio).
local function digit_width_preference(env, choice)
  if not db then return nil end
  local schema = env.engine.schema
  if schema.schema_id ~= "finput_ja" then return nil end
  local ctx = env.engine.context
  if ctx:get_option("ascii_mode") then return nil end
  local key = "digit_width/" .. schema.schema_id
  local value = db:fetch(key) or ""
  local preferred, history = value:match("^([^\t]*)\t(.*)$")
  if not choice then return preferred end
  if choice ~= "half" and choice ~= "full" then return nil end
  local recent, hits = {choice}, 1
  for old in (history or ""):gmatch("[^\t]+") do
    if #recent == 5 then break end
    recent[#recent + 1] = old
    if old == choice then hits = hits + 1 end
  end
  if hits >= 3 then preferred = choice end
  local updated = (preferred or "") .. "\t" .. table.concat(recent, "\t")
  if updated ~= value then db:update(key, updated) end
end

local function prefer_fullwidth_digits(env)
  return digit_width_preference(env) == "full"
end

local function classify_digit_width(raw, text)
  if not raw or not text or #raw == 0 or #text == 0 then return nil end
  local pure_int = raw:match("^%d+$") ~= nil
  local pure_dec = not pure_int and raw:match("^%d+%.[0-9.]*$") ~= nil and
      not raw:find("%.%.", 1, true)
  if pure_int or pure_dec then
    if text:find("%d") and text:match("^[0-9,.]+$") then return "half" end
    if text:find("\239\188[\144-\153]") and
        text:gsub("\239\188[\144-\153]", ""):gsub("，", ""):gsub("．", "") == "" then
      return "full"
    end
    return nil
  end
  local mixed_int = raw:match("^[0-9a-z'_-]+$") ~= nil and raw:find("%d") ~= nil and
      raw:find("[a-z]") ~= nil
  local mixed_dec = not mixed_int and raw:match("^%d+%.[0-9.]*%d[a-z'_-]+$") ~= nil and
      not raw:find("%.%.", 1, true)
  if mixed_int or mixed_dec then
    local has_half = text:find("[0-9]") ~= nil
    local has_full = text:find("\239\188[\144-\153]") ~= nil
    if has_half and not has_full then return "half" end
    if has_full and not has_half then return "full" end
    return nil
  end
  return nil
end

local function record_digit_width(env, raw, text)
  local choice = classify_digit_width(raw, text)
  if choice then digit_width_preference(env, choice) end
end
local function code_for(input, allow_upper)
  -- Japanese symbol readings such as maru1 contain digits, and mixed
  -- English+Japanese readings such as FNSTnohandesu preserve uppercase tokens.
  -- Requiring a letter keeps pure digit menus from creating unused entries.
  if not input or #input > 80 then return end
  if allow_upper then
    if input:match("^[A-Za-z0-9'_-]+$") and input:match("[A-Za-z]") then
      return input
    end
  elseif input:match("^[a-z0-9'_-]+$") and input:match("[a-z]") then
    return input
  end
end
local function decode_entry(entry)
  local lead = entry:sub(1, 1)
  if lead == "\t" then return entry:sub(2), true, false
  elseif lead == "\f" then return entry:sub(2), false, true end
  return entry, false, false
end
local function deleted_words()
  if not deleted then
    deleted = {}
    local file = io.open(deleted_path, "rb")
    if file then
      for line in file:lines() do deleted[line] = true end
      file:close()
    end
  end
  return deleted
end
local function configured(schema, input, visit)
  local path = "finput_words/" .. input
  local list = schema.config:get_list(path)
  if not list then return end
  local versions = schema.config:get_list("finput_word_versions/" .. input)
  for i=0,list.size-1 do
    local text = list:get_value_at(i).value
    local version = versions and versions:get_value_at(i)
    local key = (version and version.value or "0") .. "\t" .. schema.schema_id:sub(-2) ..
        "\t" .. input .. "\t" .. text
    if not deleted_words()[key] then visit(text, key) end
  end
end
local opencc_t2s, opencc_s2t, convert_opencc
local all_fuzzy = {retroflex = true, initial_nl = true, nasal = true, key = "111"}
local default_fuzzy = {retroflex = false, initial_nl = false, nasal = false, key = "000"}
local fuzzy_flags_cache = setmetatable({}, {__mode = "k"})
local function read_fuzzy_flags(schema)
  if schema and fuzzy_flags_cache[schema] then return fuzzy_flags_cache[schema] end
  local retroflex, initial_nl, nasal = false, false, false
  local list = schema and schema.config and schema.config:get_list("speller/algebra")
  if list then
    for i = 0, list.size - 1 do
      local rule = list:get_value_at(i).value
      if rule == "derive/^([zcs])h/$1/" then retroflex = true
      elseif rule == "derive/^n/l/" then initial_nl = true
      elseif rule == "derive/([ei])n$/$1ng/" then nasal = true
      end
    end
  end
  local key = (retroflex and "1" or "0") .. (initial_nl and "1" or "0") .. (nasal and "1" or "0")
  local flags = {retroflex = retroflex, initial_nl = initial_nl, nasal = nasal, key = key}
  if schema then fuzzy_flags_cache[schema] = flags end
  return flags
end
local function syllable_forms(syl, fuzzy)
  fuzzy = fuzzy or default_fuzzy
  local by_flag = syllable_form_cache[fuzzy.key]
  if not by_flag then
    by_flag = {}
    syllable_form_cache[fuzzy.key] = by_flag
  end
  local cached = by_flag[syl]
  if cached then return cached end
  local base_set, base_list = {[syl] = true}, {syl}
  local function add_base(form)
    if form and form ~= "" and not base_set[form] then
      base_set[form] = true
      base_list[#base_list + 1] = form
    end
  end
  local function expand_base(fn)
    local count = #base_list
    for i = 1, count do
      local form = fn(base_list[i])
      if form then add_base(form) end
    end
  end
  if fuzzy.retroflex then
    expand_base(function(f)
      local d, n = f:gsub("^([zcs])h(.+)$", "%1%2")
      if n > 0 then return d end
      d, n = f:gsub("^([zcs])([^h].*)$", "%1h%2")
      if n > 0 then return d end
    end)
  end
  if fuzzy.initial_nl then
    expand_base(function(f)
      local d, n = f:gsub("^n(.+)$", "l%1")
      if n > 0 then return d end
      d, n = f:gsub("^l(.+)$", "n%1")
      if n > 0 then return d end
    end)
  end
  if fuzzy.nasal then
    expand_base(function(f)
      local d, n = f:gsub("([ei])n$", "%1ng")
      if n > 0 then return d end
      d, n = f:gsub("([ei])ng$", "%1n")
      if n > 0 then return d end
    end)
  end
  local exact, corrected, abbrev, prefix = {}, {}, {}, {}
  local max_len = #syl
  local function record_exact(f)
    if f and f ~= "" and not exact[f] then
      exact[f] = true
      if #f > max_len then max_len = #f end
      for k = 1, #f do prefix[f:sub(1, k)] = true end
    end
  end
  local function record_corrected(f)
    if f and f ~= "" and not exact[f] and not corrected[f] then
      corrected[f] = true
      prefix[f] = true
      if #f > max_len then max_len = #f end
    end
  end
  for _, f in ipairs(base_list) do
    record_exact(f)
    abbrev[f:sub(1, 1)] = true
    if f:match("^[zcs]h") then abbrev[f:sub(1, 2)] = true end
    local d, n = f:gsub("^([nl])ve$", "%1ue")
    if n > 0 then record_exact(d) end
    d, n = f:gsub("^([jqxy])u", "%1v")
    if n > 0 then record_exact(d) end
    d, n = f:gsub("un$", "uen")
    if n > 0 then record_exact(d) end
    d, n = f:gsub("ui$", "uei")
    if n > 0 then record_exact(d) end
    d, n = f:gsub("iu$", "iou")
    if n > 0 then record_exact(d) end
  end
  for _, f in ipairs(base_list) do
    local d, n = f:gsub("([aeiou])ng$", "%1gn")
    if n > 0 then record_corrected(d) end
    d, n = f:gsub("([dtngkhrzcs])ou$", "%1o")
    if n > 0 then record_corrected(d) end
    d, n = f:gsub("([dtngkhrzcs])ong$", "%1o")
    if n > 0 then record_corrected(d) end
    d, n = f:gsub("ong$", "on")
    if n > 0 then record_corrected(d) end
    d, n = f:gsub("ao$", "oa")
    if n > 0 then record_corrected(d) end
    d, n = f:gsub("([iu])ao$", "a%1o")
    if n > 0 then record_corrected(d) end
    d, n = f:gsub("([iu])ang$", "a%1ng")
    if n > 0 then record_corrected(d) end
    d, n = f:gsub("([iu])an$", "a%1n")
    if n > 0 then record_corrected(d) end
  end
  local initials = {}
  for f in pairs(prefix) do initials[f:sub(1, 1)] = true end
  cached = {exact = exact, corrected = corrected, abbrev = abbrev, prefix = prefix,
            initials = initials, max_len = max_len}
  by_flag[syl] = cached
  return cached
end
local function lookup_char_readings(char)
  local readings = char_readings[char]
  if readings ~= nil then return readings end
  reverse_pinyin = reverse_pinyin or ReverseLookup("finput_zh")
  if not reverse_pinyin then return {} end
  readings = {}
  local seen = {}
  local function collect(target)
    if not target or target == "" then return end
    for reading in (reverse_pinyin:lookup(target) or ""):gmatch("[a-z]+") do
      if not seen[reading] then
        seen[reading] = true
        readings[#readings + 1] = reading
      end
    end
  end
  collect(char)
  if #readings == 0 then
    collect(convert_opencc(opencc_s2t(), char))
    if #readings == 0 then collect(convert_opencc(opencc_t2s(), char)) end
  end
  char_readings[char] = readings
  return readings
end
-- Align a spelling with the word's character readings. Strict mode matches
-- exact full syllables (disambiguating xin gan vs xing an); flexible mode also
-- recovers canonical full syllables when a coined word was saved with partial,
-- abbreviated, or fuzzy pinyin.
local function align_syllables(input, text, allow_partial)
  local count = utf8.len(text)
  if not count or count < 2 or not input:match("^[a-z][a-z']*[a-z]$") then return end
  local clean_len = #input:gsub("'", "")
  if clean_len < count then return end
  local syllables = {}
  for _, point in utf8.codes(text) do
    local readings = lookup_char_readings(utf8.char(point))
    if #readings == 0 then return end
    syllables[#syllables + 1] = readings
  end
  local failed = {}
  local function match_exact(i, pos)
    if i > count then return pos > #input and {} or nil end
    local state = i * 128 + pos
    if failed[state] then return end
    for _, reading in ipairs(syllables[i]) do
      local next_pos = pos + #reading
      if input:sub(pos, next_pos - 1) == reading then
        if i < count then
          while next_pos <= #input and input:sub(next_pos, next_pos) == "'" do next_pos = next_pos + 1 end
        end
        local rest = match_exact(i + 1, next_pos)
        if rest then
          rest[i] = reading
          return rest
        end
      end
    end
    failed[state] = true
  end
  local exact = match_exact(1, 1)
  if exact then return exact end
  if not allow_partial then return end
  local memo = {}
  local has_sep = input:find("'", 1, true) ~= nil
  local function match_flex(i, pos)
    if i > count then return pos > #input and {score = 0, syls = {}} or false end
    if pos > #input then return false end
    local state = i * 128 + pos
    local hit = memo[state]
    if hit ~= nil then return hit end
    local sep_pos = has_sep and input:find("'", pos, true) or (#input + 1)
    local best = false
    local start_e, end_e
    if i == count then
      if sep_pos <= #input then
        memo[state] = false
        return false
      end
      start_e, end_e = #input, #input
    else
      start_e = pos
      end_e = math.min(sep_pos - 1, #input - (count - i), pos + 7)
    end
    for e = end_e, start_e, -1 do
      local piece = input:sub(pos, e)
      local next_pos = e + 1
      if i < count and has_sep then
        while next_pos <= #input and input:sub(next_pos, next_pos) == "'" do next_pos = next_pos + 1 end
      end
      if i == count or next_pos <= #input then
        local chosen_reading, chosen_score
        for idx, reading in ipairs(syllables[i]) do
          local s
          if piece == reading then
            s = 40
          else
            local forms = syllable_forms(reading, all_fuzzy)
            if forms.exact[piece] then
              s = 30
            elseif forms.corrected[piece] then
              s = 25
            elseif i == count and forms.prefix[piece] then
              s = 15 + #piece
            elseif i < count and forms.abbrev[piece] then
              s = 10 + #piece
            elseif reading:sub(1, #piece) == piece then
              s = 5 + #piece
            end
          end
          if s then
            s = s - idx * 0.01 - #reading * 0.001
            if not chosen_score or s > chosen_score then
              chosen_score, chosen_reading = s, reading
            end
          end
        end
        if chosen_reading then
          local rest = match_flex(i + 1, next_pos)
          if rest then
            local total = chosen_score + rest.score
            if not best or total > best.score then
              local syls = {}
              for k = i + 1, count do syls[k] = rest.syls[k] end
              syls[i] = chosen_reading
              best = {score = total, syls = syls}
            end
          end
        end
      end
    end
    memo[state] = best
    return best
  end
  local matched = match_flex(1, 1)
  return matched and matched.syls or nil
end
local function syllables_short(syls)
  local chars = {}
  for i = 1, #syls do chars[i] = syls[i]:sub(1, 1) end
  return table.concat(chars)
end
local function pinyin_initials(input, text)
  local syls = align_syllables(input, text, false)
  if syls then
    local short = syllables_short(syls)
    if short ~= input:gsub("'", "") then return short end
  end
end
local function match_syllables(input, syls, fuzzy, max_len, clean_len, has_sep, single_syl)
  local n = #syls
  if clean_len < n or clean_len > max_len then return nil end
  local memo = {}
  local function dfs(i, pos)
    if pos > #input then return false end
    local state = i * 128 + pos
    local hit = memo[state]
    if hit ~= nil then return hit end
    local forms = syllable_forms(syls[i], fuzzy)
    if i == n then
      if has_sep and input:find("'", pos, true) then
        memo[state] = false
        return false
      end
      local piece = input:sub(pos)
      local res = false
      if forms.exact[piece] then
        res = {full = true, pure_initial = #piece == 1, full_count = 1}
      elseif forms.corrected[piece] or forms.prefix[piece] then
        res = {full = false, pure_initial = #piece == 1, full_count = 0}
      end
      memo[state] = res
      return res
    end
    local sep_pos = has_sep and input:find("'", pos, true) or (#input + 1)
    local limit = math.min(sep_pos - 1, #input - (n - i), pos + forms.max_len - 1)
    local best = false
    for e = limit, pos, -1 do
      local piece = input:sub(pos, e)
      local kind = forms.exact[piece] and 3 or (forms.corrected[piece] and 2 or (forms.abbrev[piece] and 1 or nil))
      if kind then
        local next_pos = e + 1
        if has_sep then
          while next_pos <= #input and input:sub(next_pos, next_pos) == "'" do next_pos = next_pos + 1 end
        end
        if next_pos <= #input then
          local rest = dfs(i + 1, next_pos)
          if rest then
            local cand_full = kind == 3 and rest.full
            local cand_fc = (kind == 3 and 1 or 0) + rest.full_count
            local cand_pi = #piece == 1 and rest.pure_initial
            if not best or (cand_full and not best.full) or
                (cand_full == best.full and cand_fc > best.full_count) then
              best = {full = cand_full, pure_initial = cand_pi, full_count = cand_fc}
              if cand_full then break end
            end
          end
        end
      end
    end
    memo[state] = best
    return best
  end
  local res = dfs(1, 1)
  if not res then return nil end
  if single_syl and not res.pure_initial then return nil end
  return res
end
-- Keep the long-lived index compact: librime-lua traverses live Lua tables
-- during collection. Decode only readings shortlisted by the prefix index.
local function flexible_entries(packed)
  local pos = 1
  return function()
    if pos > #packed then return end
    local text, key, labels
    text, key, labels, pos = string.unpack("s4s4s2", packed, pos)
    local syls = {}
    for s in labels:gmatch("[a-z]+") do syls[#syls+1] = s end
    local canonical = table.concat(syls)
    return {text=text, key=key ~= "" and key or nil, syls=syls, canonical=canonical,
            max_len=#canonical + #syls * 2}
  end
end
-- Every flexible word has at least two syllables. Index each spelling of
-- the first plus the next initial; the matcher resolves the rest.
local function add_postings(index, reading, syls, fuzzy)
  local first = syllable_forms(syls[1], fuzzy)
  local second = syllable_forms(syls[2], fuzzy)
  local function include(spellings)
    for spelling in pairs(spellings) do
      index.max = math.max(index.max, #spelling)
      for initial in pairs(second.initials) do
        local key = spelling .. initial
        local list = index.lists[key]
        if not list then list = {}; index.lists[key] = list end
        if list[#list] ~= reading then list[#list+1] = reading end
      end
    end
  end
  include(first.exact)
  include(first.corrected)
  include(first.abbrev)
end
local function add_flexible(index, input, text, key, syls, fuzzy)
  if not syls then return end
  local first = syls[1]:sub(1, 1)
  local bucket = index[first] or {}
  index[first] = bucket
  bucket[input] = (bucket[input] or "") .. string.pack("s4s4s2", text, key or "", table.concat(syls, " "))
  if fuzzy then
    local postings = flexible_postings[bucket] or {flags = fuzzy.key, max = 0, lists = {}}
    flexible_postings[bucket] = postings
    add_postings(postings, input, syls, fuzzy)
  else
    flexible_postings[bucket] = nil
  end
  return first
end
local function add_initial(index, input, text, key, segmented, syls)
  syls = syls or align_syllables(input, text, false)
  if not syls then return end
  local short = syllables_short(syls)
  if short == input:gsub("'", "") then return end
  local bucket = index[short] or {}
  index[short] = bucket
  local entries = bucket[input] or {}
  bucket[input] = entries
  entries[#entries + 1] = {text = text, key = key, segmented = segmented}
  return short
end
local function index_learned(input, value)
  for short in pairs(indexed_readings[input] or {}) do
    local bucket = learned_initials[short]
    bucket[input] = nil
    if not next(bucket) then learned_initials[short] = nil end
  end
  for first in pairs(indexed_flexible[input] or {}) do
    local bucket = learned_flexible[first]
    bucket[input] = nil
    flexible_postings[bucket] = nil
    if not next(bucket) then learned_flexible[first] = nil end
  end
  local codes, flex = {}, {}
  for entry in value:gmatch("[^\n]+") do
    local text, segmented = decode_entry(entry)
    local syls = align_syllables(input, text, segmented)
    if syls then
      local short = add_initial(learned_initials, input, text, nil, segmented, syls)
      if short then codes[short] = true end
      if segmented then
        local first = add_flexible(learned_flexible, input, text, nil, syls)
        if first then flex[first] = true end
      end
    end
  end
  indexed_readings[input] = next(codes) and codes or nil
  indexed_flexible[input] = next(flex) and flex or nil
end
-- Partial spellings can cross the n/l boundary. A transposed vowel
-- (ao/oa, iao/aio) can also differ from the canonical first letter.
local related_initial = {n="nl", l="nl", a="v", o="v", i="v", u="v"}
local function initial_group(input)
  local first = input:sub(1, 1)
  return related_initial[first] or first
end
-- Freeze a large read-only bucket as two contiguous strings. Keep the
-- lookup interface of ordinary buckets, including iteration for a fuzzy
-- setting change. Learned words remain mutable.
local function freeze_bucket(bucket)
  local readings = {}
  for reading in pairs(bucket) do readings[#readings+1] = reading end
  if #readings < 256 then return bucket end
  table.sort(readings)
  local offsets, records, pos = {}, {}, 1
  for i, reading in ipairs(readings) do
    offsets[i] = string.pack("I4", pos)
    records[i] = string.pack("s2s4", reading, bucket[reading])
    pos = pos + #records[i]
  end
  local data, directory = table.concat(records), table.concat(offsets)
  local n = #readings
  local function offset(i)
    return (string.unpack("I4", directory, 4 * i - 3))
  end
  local result = setmetatable({}, {
    __index = function(_, key)
      local lo, hi = 1, n
      while lo <= hi do
        local mid = (lo + hi) // 2
        local reading, at = string.unpack("s2", data, offset(mid))
        if key == reading then return (string.unpack("s4", data, at)) end
        if key < reading then hi = mid - 1 else lo = mid + 1 end
      end
    end,
    __pairs = function()
      local i = 0
      return function()
        i = i + 1
        if i <= n then return string.unpack("s2s4", data, offset(i)) end
      end
    end,
  })
  local index = flexible_postings[bucket]
  for key, list in pairs(index.lists) do index.lists[key] = table.concat(list, "\n") end
  flexible_postings[result] = index
  return result
end
local empty_index = {}
local function ensure_configured_index(schema, input)
  -- A flexible word needs at least two syllables.
  if #input < 2 then return empty_index end
  local id = schema.schema_id
  local index = configured_flexible[id]
  if not index then
    index = {pending={}, flex={}}
    local entries = schema.config:get_map("finput_words")
    if entries then
      for _, reading in ipairs(entries:keys()) do
        local group = initial_group(reading)
        local keys = index.pending[group] or {}
        index.pending[group] = keys
        keys[#keys+1] = reading
      end
      -- Keep a compact directory. Do not keep a Lua table per spelling.
      for group, keys in pairs(index.pending) do
        index.pending[group] = table.concat(keys, "\n")
      end
    end
    configured_flexible[id] = index
  end
  local group = initial_group(input)
  local keys = index.pending[group]
  if keys then
    local fuzzy = read_fuzzy_flags(schema)
    for reading in keys:gmatch("[^\n]+") do
      configured(schema, reading, function(text, key)
        local syls = align_syllables(reading, text, true)
        if syls then add_flexible(index.flex, reading, text, key, syls, fuzzy) end
      end)
    end
    for first, bucket in pairs(index.flex) do
      if initial_group(first) == group then index.flex[first] = freeze_bucket(bucket) end
    end
    index.pending[group] = nil
    char_readings = {}
  end
  return index.flex
end
local function init_initials(schema, env)
  if db and indexed_db ~= db then
    -- Older learning records already contain the full reading. Build the
    -- index in memory rather than adding independent records to the database.
    local assembled = {}
    for key, value in db:query(chinese_prefix):iter() do
      local input = key:sub(#chinese_prefix + 1)
      if code_for(input) then index_learned(input, value) end
      if value:find("\t", 1, true) and code_for(input, true) then assembled[#assembled+1] = input end
    end
    table.sort(assembled)
    assembled_readings[chinese_prefix] = assembled
    indexed_db = db
  end
  env.fuzzy = read_fuzzy_flags(schema)
end
local function canonical_zh_usage_text(text)
  local conv = opencc_t2s and opencc_t2s()
  return conv and convert_opencc(conv, text) or text
end
local function chinese_usage_key(reading, typed, text)
  return chinese_usage .. reading .. "/" .. typed .. "/" .. canonical_zh_usage_text(text)
end
local function chinese_history(reading, typed, text)
  if not db then return nil end
  local canonical = canonical_zh_usage_text(text)
  local raw = db:fetch(chinese_usage .. reading .. "/" .. typed .. "/" .. canonical)
  if not raw and canonical ~= text then
    raw = db:fetch(chinese_usage .. reading .. "/" .. typed .. "/" .. text)
  end
  return memory.decode(raw)
end
local function chinese_selections(reading, typed, text, now)
  return memory.score(chinese_history(reading, typed, text), now or os.time())
end
local function record_chinese_selection(reading, typed, text, weight, app)
  local now = os.time()
  local old = chinese_history(reading, typed, text)
  -- A first initials choice must not displace an exact syllable (de -> 第二 / 的).
  if reading ~= typed and (not old or memory.faded(old, now)) then weight = math.min(1, weight) end
  local item = memory.observe(old, weight, now, app)
  db:update(chinese_usage_key(reading, typed, text), memory.encode(item))
end
local function usage_for(input)
  local raw = db:fetch(japanese_usage .. input) or ""
  local usage = {}
  for record, text in raw:gmatch("([^\t\n]+\t%d+)\t([^\n]+)") do
    usage[text] = memory.decode(record)
  end
  return usage, raw
end
local function update_usage(input, value, text, observed, old, app)
  local usage, raw = usage_for(input)
  if text and observed then
    usage[text] = memory.observe(usage[text], observed, os.time(), app)
  elseif text and observed == false and not usage[text] and
      not ("\n" .. old .. "\n"):find("\n" .. text .. "\n", 1, true) and
      not ("\n" .. old .. "\n"):find("\n\t" .. text .. "\n", 1, true) and
      not ("\n" .. old .. "\n"):find("\n\f" .. text .. "\n", 1, true) then
    -- Automatically joined words are not the same as a selection of the whole phrase.
    usage[text] = {recent=0, time=0}
  end
  local rows = {}
  for entry in value:gmatch("[^\n]+") do
    local word = decode_entry(entry)
    local item = usage[word]
    if item then rows[#rows+1] = memory.encode(item) .. "\t" .. word end
  end
  local updated = table.concat(rows, "\n")
  if updated ~= raw then
    if updated == "" then db:erase(japanese_usage .. input)
    else db:update(japanese_usage .. input, updated) end
  end
end
local function update_learned(key, value, text, observed, old, app)
  if not db:update(key, value) then return false end
  -- Ordinary selections and reordering do not change the set of reading
  -- keys. Avoid rebuilding the list between pages while someone is typing.
  if not old or (old:find("\t", 1, true) == nil) ~= (value:find("\t", 1, true) == nil) then
    assembled_readings[key:match("^[^/]+/")] = nil
  end
  learned_version = learned_version + 1
  learned_cache[key] = nil
  if key:sub(1, #chinese_prefix) == chinese_prefix then
    if value ~= old then index_learned(key:sub(#chinese_prefix + 1), value) end
  elseif key:sub(1, #japanese_prefix) == japanese_prefix then
    local input = key:sub(#japanese_prefix + 1)
    update_usage(input, value, text, observed, old, app)
  end
  return true
end
local function learned_initial_reading(candidate)
  return candidate.type:match("^" .. initials_type .. "(.+)$")
end
local function full_reading(candidate)
  return learned_initial_reading(candidate) or
      candidate.type:match("^" .. reading_type .. "(.+)$") or
      candidate.type:match("^" .. configured_initials_type .. "(.+)$")
end
local function first_buckets(index, input, fuzzy)
  if not index or #input == 0 then return {} end
  local first = input:sub(1, 1)
  local buckets = {}
  if index[first] then buckets[#buckets + 1] = index[first] end
  if fuzzy and fuzzy.initial_nl then
    local alt = first == "n" and "l" or (first == "l" and "n" or nil)
    if alt and index[alt] then buckets[#buckets + 1] = index[alt] end
  end
  return buckets
end
local function flexible_query_meta(input)
  local has_sep = input:find("'", 1, true) ~= nil
  local clean_len = has_sep and #input:gsub("'", "") or #input
  local single_syl = not has_sep and context.valid_pinyin_syllables[input] == true
  return clean_len, has_sep, single_syl
end
local function flexible_readings(bucket, input, fuzzy)
  local index = flexible_postings[bucket]
  if not index or index.flags ~= fuzzy.key then
    index = {flags = fuzzy.key, max = 0, lists = {}}
    flexible_postings[bucket] = index
    for reading, entries in pairs(bucket) do
      for entry in flexible_entries(entries) do
        add_postings(index, reading, entry.syls, fuzzy)
      end
    end
  end
  local readings, seen = {}, {}
  local sep = input:find("'", 1, true)
  for n = 1, math.min(index.max, (sep or #input) - 1) do
    local next_pos = n + 1
    if next_pos == sep then next_pos = input:find("[a-z]", sep + 1) end
    local list = index.lists[input:sub(1, n) .. input:sub(next_pos, next_pos)]
    if type(list) == "string" then
      for reading in list:gmatch("[^\n]+") do
        if not seen[reading] then
          seen[reading] = true
          readings[#readings+1] = reading
        end
      end
    elseif list then
      for _, reading in ipairs(list) do
        if not seen[reading] then
          seen[reading] = true
          readings[#readings+1] = reading
        end
      end
    end
  end
  return readings
end
local function for_each_flexible(index, input, fuzzy, skip_exact, visit, unordered)
  if not input:match("^[a-z][a-z']*[a-z]$") then return end
  local buckets = first_buckets(index, input, fuzzy)
  if #buckets == 0 then return end
  local clean_len, has_sep, single_syl = flexible_query_meta(input)
  for _, bucket in ipairs(buckets) do
    local readings = flexible_readings(bucket, input, fuzzy or default_fuzzy)
    if not unordered then table.sort(readings) end
    for _, reading in ipairs(readings) do
      if not skip_exact or reading ~= input then
        for entry in flexible_entries(bucket[reading]) do
          if not entry.key or not deleted_words()[entry.key] then
            local m = match_syllables(input, entry.syls, fuzzy, entry.max_len, clean_len, has_sep, single_syl)
            if m and visit(reading, entry, m) then return end
          end
        end
      end
    end
  end
end
local function has_learned_initials(input, schema)
  if learned_initials[input] ~= nil then return true end
  local found = false
  local fuzzy = schema and read_fuzzy_flags(schema) or default_fuzzy
  for_each_flexible(learned_flexible, input, fuzzy, true, function(_, _, m)
    if not m.full then
      found = true
      return true
    end
  end, true)
  return found
end
local function canonical_for_entry(schema, reading, text)
  local function scan(index)
    if not index then return end
    for _, bucket in pairs(index) do
      local entries = bucket[reading]
      if entries then
        for entry in flexible_entries(entries) do
          if entry.text == text and (not entry.key or not deleted_words()[entry.key]) then
            return entry.canonical
          end
        end
      end
    end
  end
  return scan(learned_flexible) or scan(ensure_configured_index(schema, reading))
end
local function match_novel_word(schema, input, text, fuzzy)
  if not code_for(input) then return end
  fuzzy = fuzzy or read_fuzzy_flags(schema)
  local matched_reading, matched_canonical
  local function check(index)
    for_each_flexible(index, input, fuzzy, false, function(reading, entry)
      if entry.text == text then
        matched_reading, matched_canonical = reading, entry.canonical
        return true
      end
    end)
  end
  local flex = ensure_configured_index(schema, input)
  check(flex)
  if not matched_reading then check(learned_flexible) end
  return matched_reading, matched_canonical
end
local function native_key(schema, input, text)
  return schema .. "/" .. input .. "/" .. text
end
local function history_for(schema, input)
  if schema == "finput_ja" then
    local usage = usage_for(input)
    return function(text) return usage[text] end
  end
  return function(text) return chinese_history(input, input, text) end
end
local function native_visible(schema, input, text)
  return not db or db:fetch(native_key(schema, input, text)) ~= "deleted"
end
-- Native user_phrase copies can otherwise keep promoting an expired
-- preference. This guard must never filter the base dictionary candidate.
local function native_preference(schema, input, text)
  if not native_visible(schema, input, text) then return false end
  return not db or not memory.faded(history_for(schema, input)(text), os.time())
end
-- Keep only one reversible selection per session. Snapshot the handful of
-- affected rows, including any entries displaced from the 12-word list.
local function watch(change, key)
  change.rows[key] = {before=db:fetch(key)}
end
local function watch_word(change, key, text)
  watch(change, key)
  watch(change, key .. "/" .. text)
  if key:sub(1, #japanese_prefix) == japanese_prefix then
    watch(change, japanese_usage .. key:sub(#japanese_prefix + 1))
  end
end
local restore_native
local last_writer
local function restore(change, env)
  -- A settings edit or a newer selection in another session takes precedence.
  for key, row in pairs(change.rows) do
    if db:fetch(key) ~= row.after then return end
  end
  -- A native Phrase may have been saved separately by script_translator.
  -- Only reset a brand-new entry. Never delete a pre-existing native history.
  if change.native and last_writer == change.token then
    restore_native(env, change.typed, change.text, true)
  end
  for key, row in pairs(change.rows) do
    if row.before ~= row.after then
      if row.before then db:update(key, row.before) else db:erase(key) end
    end
  end
  for key, row in pairs(change.rows) do
    learned_cache[key] = nil
    assembled_readings[key:match("^[^/]+/")] = nil
    local code = key:match("^finput_zh/([^/]+)$")
    if code then index_learned(code, row.before or "") end
  end
  if change.pairs then
    for i = #change.pairs, 1, -1 do
      local item = change.pairs[i]
      change.pending[item.code] = item.old
    end
  end
  learned_version = learned_version + 1
end

local function remember(key, text, segmented, observed, weight, app, joined)
  local prefix_tag = segmented and "\t" or (joined and "\f" or "")
  local values = {prefix_tag .. text}
  local previous = db:fetch(key) or ""
  for old in previous:gmatch("[^\n]+") do
    local old_text, old_seg, old_joined = decode_entry(old)
    if old_text == text then
      if old_seg then values[1] = old
      elseif old_joined and not segmented then values[1] = old end
    elseif #values < 12 then
      values[#values+1] = old
    end
  end
  if #values > 1 and not segmented and weight then
    -- Prefer the latest choice on ties. Cap the advantage of older entries
    -- so a deliberate choice can overturn even a long-standing habit.
    local zh = key:match("^finput_zh/(.+)$")
    local usage = not zh and usage_for(key:sub(#japanese_prefix + 1))
    local function score(word)
      if zh then return chinese_selections(zh, zh, word) end
      return memory.score(usage[word], os.time())
    end
    local target = score(text) + weight
    local position = 1
    while position < #values do
      local other = decode_entry(values[position + 1])
      if math.min(2, score(other)) <= target then break end
      position = position + 1
    end
    if position > 1 then table.insert(values, position, table.remove(values, 1)) end
  end
  if not update_learned(key, table.concat(values, "\n"), text, observed, previous, app) then return false end
  if db:fetch(key .. "/" .. text) == "deleted" then db:erase(key .. "/" .. text) end
  return true
end
local is_learned
local words = {}
-- The second result prevents an invalid reading override from falling
-- back to learning the user's partial input.
local function candidate_override_code(candidate)
  if not candidate then return end
  for _, genuine in ipairs(candidate:get_genuines()) do
    local comment = genuine.comment or ""
    local corr = comment:match("^" .. correction .. ":(.+)$")
    if corr then return code_for(corr), true, true end
  end
end
local function is_model_marked(comment)
  return (comment or ""):sub(1, 18) == "finput_model_word/"
end
local function strip_model_mark(comment)
  return (comment or ""):gsub("^finput_model_word/", "")
end
local function japanese_fuzzy_code(candidate)
  local genuine = candidate and candidate:get_genuine()
  local full = genuine and (genuine.comment or ""):match("^" .. japanese_fuzzy .. ":(.+)$")
  return full and code_for(full)
end
local named_options = {
  {"finput/learning", "finput_learning", true},
  {"finput/rerank", "finput_rerank", true},
  {"finput/associate", "finput_associate", true},
  {"finput/completion", "finput_completion", true},
  {"finput/english_mixed", "finput_english_mixed", true},
  {"finput/uppercase_conversion", "finput_uppercase_conversion", true},
  {"finput/numeric", "finput_numeric", false},
  {"finput/zh_correction", "finput_zh_correction", true, chinese=true},
  {"finput/ja_correction", "finput_ja_correction", true, japanese=true},
  {"finput/ja_fuzzy_voicing", "finput_ja_fuzzy_voicing", false, japanese=true},
  {"finput/ja_fuzzy_long_vowel", "finput_ja_fuzzy_long_vowel", false, japanese=true},
  {"finput/ja_fuzzy_geminate", "finput_ja_fuzzy_geminate", false, japanese=true},
  {"finput/ja_fuzzy_yoon", "finput_ja_fuzzy_yoon", false, japanese=true},
  {"finput/ja_direct_select", "finput_ja_direct_select", false, japanese=true},
  {"finput/vv_raw_mode", "finput_vv_raw_mode", true},
  {"finput/continuous_punctuation", "finput_continuous_punctuation", true},
  {"finput/direct_symbols", "finput_direct_symbols", true, chinese=true},
  {"finput/direct_symbols", "finput_direct_symbols", false, japanese=true},
  {"finput/auto_pair_symbols", "finput_auto_pair_symbols", false},
}
-- A first encounter is session-local. Never write a list of one-off
-- combinations to disk. Bound both the lifetime and size of this cache.
local pending_by_session, next_session = {}, 0
local function is_circled_number(text)
  return digits.is_variant(text)
end
local function observe_pair(env, change, prev_input, prev_text, input, text, now)
  local code, phrase = prev_input .. input, prev_text .. text
  if #code > 64 or #phrase > 60 or not code_for(code, true) or
      not phrase:find("[\128-\255]") then return end
  for _, cp in utf8.codes(phrase) do
    local ch = utf8.char(cp)
    if (cp >= 0x3000 and cp <= 0x303f) or (cp >= 0xff01 and cp <= 0xff0f) or
        (cp >= 0xff1a and cp <= 0xff20) or digits.is_variant(ch) then return end
  end
  local pending, size, oldest = env.pending, 0, nil
  for k, v in pairs(pending) do
    if now - v.time > 600 then pending[k] = nil
    else
      size = size + 1
      if not oldest or v.time < pending[oldest].time then oldest = k end
    end
  end
  local key = env.prefix .. code
  local old = pending[code]
  change.pending = pending
  change.pairs = change.pairs or {}
  change.pairs[#change.pairs + 1] = {code=code, old=old}
  if old and old.text == phrase then
    if old.sequence + 1 >= env.sequence then return end
    watch_word(change, key, phrase)
    remember(key, phrase, nil, false, 0.3, nil, true)
    pending[code] = nil
  else
    if size >= 64 and not old then pending[oldest] = nil end
    pending[code] = {text=phrase, time=now, sequence=env.sequence}
  end
  learned_version = learned_version + 1
end
local function temporary(ctx, code)
  local pending = pending_by_session[ctx:get_property("finput_pair_session")]
  local item = pending and pending[code]
  if item and os.time() - item.time <= 600 and ctx:get_option("finput_learning") then return item.text end
end
local function selection_weight(c, schema, assembled, override)
  if assembled then return 5 end
  if override then return 1.5 end
  local seg = c.composition:back()
  local index = seg and seg.selected_index or 0
  if index >= schema.page_size then return 3 end
  return index > 0 and 2 or 0.2
end
local function resolve_assembled_reading(env, ctx, text, typed)
  local total_chars = utf8.len(text)
  if not total_chars or total_chars < 2 then return end
  if ctx.composition and ctx.composition.toSegmentation then
    local segs = ctx.composition:toSegmentation()
    if segs and segs.size >= 2 then
      local parts, count = {}, 0
      local ok = true
      for i = 0, segs.size - 1 do
        local part = segs:get_at(i)
        local chosen = part and part:get_selected_candidate()
        if not chosen or not chosen.text or chosen.text == "" then
          ok = false
          break
        end
        local chars = utf8.len(chosen.text)
        if not chars or chars < 1 then
          ok = false
          break
        end
        local g = chosen:get_genuine() or chosen
        local piece_syls
        local existing = full_reading(g)
        if existing then
          piece_syls = align_syllables(existing, chosen.text, true)
        end
        if not piece_syls then
          local phrase = g:to_phrase()
          local sentence = not phrase and g:to_sentence() or nil
          local entry = phrase and phrase.entry or (sentence and sentence.entry)
          if entry and entry.code then
            env.reader = env.reader or Memory(env.engine, env.engine.schema, "finput_base")
            local decoded = env.reader and env.reader:decode(entry.code)
            if decoded and #decoded == chars then
              local valid = true
              for j = 1, #decoded do
                if not decoded[j]:match("^[a-z]+$") then valid = false; break end
              end
              if valid then piece_syls = decoded end
            end
          end
        end
        if not piece_syls then
          local seg_code = ctx.input:sub(part.start + 1, part._end)
          if chars == 1 then
            local readings = lookup_char_readings(chosen.text)
            for _, r in ipairs(readings) do
              local forms = syllable_forms(r, all_fuzzy)
              if r == seg_code or forms.exact[seg_code] or forms.corrected[seg_code] or forms.prefix[seg_code] then
                piece_syls = {r}
                break
              end
            end
          else
            piece_syls = align_syllables(seg_code, chosen.text, true)
          end
        end
        if not piece_syls or #piece_syls ~= chars then
          ok = false
          break
        end
        for _, s in ipairs(piece_syls) do
          parts[#parts + 1] = s
          count = count + 1
        end
      end
      if ok and count == total_chars then
        local canonical = code_for(table.concat(parts))
        if canonical then return canonical end
      end
    end
  end
  local syls = align_syllables(typed, text, true)
  return syls and code_for(table.concat(syls)) or nil
end
local manage_words
-- Classify a committed candidate into one of four learning dispositions:
-- "skip" (discard and break pairing), "chain_only" (verbatim uppercase token
-- kept only in the rolling multi-commit chain), "pure_alphabet" (Japanese
-- case/width variant learned without usage decay or pairing), or "normal".
local function classify_commit(env, c, input, text, genuine)
  if not db or not input or c:get_option("ascii_mode") then return "skip" end
  local kind = genuine and genuine.type or nil
  if kind == "finput_emoji" or kind == "finput_associate" then return "skip" end
  local ascii = not text:find("[\128-\255]")
  if env.japanese then
    local alphabet = kind == "finput_alphabet"
    local ja_mod = env.ja or require("finput_japanese")
    local ja_mixed = env.ja_mixed or require("finput_ja_mixed")
    local mixed_jp = alphabet and not ascii and ja_mixed.is_mixed(input)
    local pure_alphabet = alphabet and not mixed_jp
    local latin_word = text ~= input and text:match("^[A-Za-z]+$") ~= nil
    if pure_alphabet and input:match("^[a-z]+$") and lexicon.lookup(input) == text then
      return "skip"
    end
    if pure_alphabet and text == input then
      if ascii and input:find("[A-Z]") and not text:find("[%c%s]") then return "chain_only" end
      return "skip"
    end
    if mixed_jp then
      if ja_mixed.has_incomplete_mixed(input) or text:find("[%c%s]") then return "skip" end
      return "normal"
    end
    if pure_alphabet then return "pure_alphabet" end
    if not latin_word and ja_mod.reading(input):find("[A-Za-z]") then return "skip" end
    if not latin_word and (ascii or text:find("[%c%s%p]")) then return "skip" end
    return ascii and "pure_alphabet" or "normal"
  end
  if kind == "finput_alphabet" and text == input and ascii and
      input:find("[A-Z]") and not text:find("[%c%s]") then
    return "chain_only"
  end
  if ascii then return "skip" end
  if input:find("[A-Z]") or text:find("[A-Za-z]") then
    if not (env.zh_mixed and env.zh_mixed.is_learnable_commit(input, text, kind)) then
      return "skip"
    end
    return "normal"
  end
  if text:find("[%c%s%p]") then return "skip" end
  return "normal"
end
function words.init(env)
  local schema = env.engine.schema
  env.japanese = schema.schema_id == "finput_ja"
  env.prefix = schema.schema_id .. "/"
  if not db then
    local store = LevelDb("finput_words")
    if store:open() then db = store end
  end
  if env.japanese then
    env.ja = require("finput_japanese")
    env.ja_mixed = require("finput_ja_mixed")
  else
    init_initials(schema, env)
    env.zh_mixed = require("finput_zh_mixed")
  end
  local ctx = env.engine.context
  env.pending, env.sequence = {}, 0
  next_session = next_session + 1
  env.pair_session = tostring(next_session)
  pending_by_session[env.pair_session] = env.pending
  ctx:set_property("finput_pair_session", env.pair_session)
  env.management = ctx.property_update_notifier:connect(function(c, name)
    if name == "finput_cancel_seq" and c:get_property("finput_replace_seq") ~= c:get_property(name) then
      env.last = nil
    end
    if name == "finput_manage_words" and db then manage_words(c, env) end
  end)
  for _, item in ipairs(named_options) do
    if (not item.japanese or env.japanese) and (not item.chinese or not env.japanese) then
      local value = schema.config:get_bool(item[1])
      if value == nil and item.fallback then value = schema.config:get_bool(item.fallback) end
      if value == nil then value = item[3] end
      ctx:set_option(item[2], value)
    end
  end
  -- A break in typing ends phrase pairing.
  env.chain = {}
  local function forget()
    env.chain = {}
  end
  local function observe_chain(change, input, text, now, count, cancel_seq)
    local chain = env.chain
    local last_item = chain[#chain]
    if not last_item or last_item.cancel_seq ~= cancel_seq or
        last_item.interruptions ~= count or now - last_item.time > 5 then
      chain = {}
      env.chain = chain
    end
    env.sequence = env.sequence + 1
    local acc_input, acc_text = "", ""
    for i = #chain, 1, -1 do
      acc_input = chain[i].input .. acc_input
      acc_text = chain[i].text .. acc_text
      if #acc_input + #input > 64 or #acc_text + #text > 60 then break end
      observe_pair(env, change, acc_input, acc_text, input, text, now)
    end
    chain[#chain + 1] = {input=input, text=text, time=now, interruptions=count, cancel_seq=cancel_seq}
    while #chain > 4 do table.remove(chain, 1) end
  end
  env.commit = ctx.commit_notifier:connect(function(c)
    local last = env.last
    env.last = nil
    local override, has_override = candidate_override_code(c:get_selected_candidate())
    local input, text = override, c:get_commit_text()
    complete_symbol_pair(env, c, text)
    if not c:get_option("finput_learning") then
      forget()
      return
    end
    local selected = c:get_selected_candidate()
    local genuine = selected and selected:get_genuine()
    if genuine and genuine.type == "finput_completion" then
      forget()
      return
    end
    if selected then
      local raw = c.input:sub(selected.start + 1, selected._end)
      if #raw <= 2 and raw:match("^%p+$") then
        symbol_preference(env, raw, selected.text)
      elseif env.japanese and not (genuine and genuine.type == "finput_raw") then
        record_digit_width(env, raw, selected.text)
      end
    end
    local typed = code_for(c.input, true)
    local initial_reading = not env.japanese and selected and selected.start == 0 and
        selected._end == #c.input and genuine and full_reading(genuine)
    local fuzzy_code = env.japanese and japanese_fuzzy_code(selected)
    -- In a multi-segment composition (e.g. "[" + "ari" -> "「ありがとう"), a
    -- correction/fuzzy code covers only the final segment, not the
    -- full commit text; skip learning so prefixed punctuation cannot corrupt userdb.
    if selected and selected.start > 0 and (override or fuzzy_code) then
      forget(c)
      return
    end
    if not input and not has_override then
      -- Learn a fuzzy selection under the dictionary reading so the typed
      -- variant cannot become an exact match after its switch is turned off.
      input = initial_reading or fuzzy_code or typed
    end
    local disposition = classify_commit(env, c, input, text, genuine)
    if disposition == "skip" then
      forget(c)
      return
    elseif disposition == "chain_only" then
      local now = os.time()
      local cancel_seq = c:get_property("finput_cancel_seq")
      local count = interruption_count(c)
      local change = {rows={}, typed=typed, text=text, time=now, cancel_seq=cancel_seq,
                      interruptions=count}
      observe_chain(change, input, text, now, count, cancel_seq)
      for key, row in pairs(change.rows) do row.after = db:fetch(key) end
      env.last = change
      return
    end
    -- A partial pick followed by another pick commits multiple Rime segments.
    -- A single sentence candidate can contain many words but covers the whole input.
    local assembled = selected and selected.start > 0
    if not env.japanese and not selected then
      -- Raw Enter discards the unconfirmed segment. Rime leaves an empty
      -- segment at the end of the confirmed prefix and commits the tail verbatim.
      local seg = c.composition:back()
      if seg and seg.start > 0 and seg.start == seg._end then
        local tail = c.input:sub(seg.start + 1)
        assembled = tail:match("^[a-zA-Z]+$") and text:sub(-#tail) == tail
      end
    end
    local canonical
    if not env.japanese and assembled and typed and not override and not initial_reading then
      canonical = resolve_assembled_reading(env, c, text, typed)
      if canonical then input = canonical end
    end
    local now = os.time()
    local cancel_seq = c:get_property("finput_cancel_seq")
    if last and last.typed == typed and typed and last.text ~= text and
        last.interruptions == interruption_count(c) and now - last.time <= 5 and
        last.cancel_seq ~= cancel_seq and c:get_property("finput_replace_seq") == cancel_seq then
      restore(last, env)
    end
    local change = {rows={}, typed=typed, text=text, time=now, cancel_seq=cancel_seq,
                    interruptions=interruption_count(c)}
    local weight = selection_weight(c, schema, assembled, override)
    watch_word(change, env.prefix .. input, text)
    change.token = {}
    change.native = genuine and (genuine.type == "phrase" or genuine.type == "sentence") and
                    typed == input and not assembled and not is_learned(schema, input, text)
    local normal = disposition == "normal"
    local observed = env.japanese and normal and weight
    local app = c:get_property("finput_application")
    local saved = remember(env.prefix .. input, text, assembled, observed,
                           normal and typed == input and weight, app)
    if saved and not env.japanese and typed and (typed == input or initial_reading == input or override or canonical == input) then
      local usage_typed = (override or canonical == input) and input or typed
      watch(change, chinese_usage_key(input, usage_typed, text))
      record_chinese_selection(input, usage_typed, text, weight, app)
    end
    if not normal then
      forget()
      return
    end
    observe_chain(change, input, text, now, interruption_count(c), cancel_seq)
    for key, row in pairs(change.rows) do row.after = db:fetch(key) end
    env.last, last_writer = change, change.token
  end)
  env.boundary = ctx.unhandled_key_notifier:connect(function(c, key)
    local modifier = key.keycode >= 0xffe1 and key.keycode <= 0xffee
    if not key:release() and not modifier then forget() end
  end)
  env.option = ctx.option_update_notifier:connect(function(c)
    forget()
    env.last = nil
    if not c:get_option("finput_learning") then
      for code in pairs(env.pending) do env.pending[code] = nil end
    end
  end)
end
function words.fini(env)
  pending_by_session[env.pair_session] = nil
  env.management:disconnect()
  env.commit:disconnect()
  env.boundary:disconnect()
  env.option:disconnect()
  if env.reader then env.reader:disconnect() end
end
local function learned_entries(schema, input)
  local key = schema.schema_id .. "/" .. input
  local entries = learned_cache[key]
  if not entries then
    if learned_cache_count >= 512 then
      learned_cache, learned_cache_count = {}, 0
    end
    entries = {}
    if db then
      for entry in (db:fetch(key) or ""):gmatch("[^\n]+") do entries[entry] = true end
    end
    learned_cache[key] = entries
    learned_cache_count = learned_cache_count + 1
  end
  return entries
end
is_learned = function(schema, input, text)
  local entries = learned_entries(schema, input)
  return entries["\t" .. text] == true or
      ((entries[text] == true or entries["\f" .. text] == true) and
       not memory.faded(history_for(schema.schema_id, input)(text), os.time()))
end
local function lookup_learned(schema, input, visit, app)
  if not db then return end
  local raw = db:fetch(schema.schema_id .. "/" .. input)
  if not raw or raw == "" then return end
  local history, now = history_for(schema.schema_id, input), os.time()
  local choices, faded = {}, false
  for entry in raw:gmatch("[^\n]+") do
    local text, segmented, joined = decode_entry(entry)
    local item = history(text)
    if segmented or not memory.faded(item, now) then
      choices[#choices+1] = {text=text, segmented=segmented, joined=joined, order=#choices+1,
        priority=segmented and 1000 or memory.priority(item, now, app)}
    else
      faded = true
    end
  end
  table.sort(choices, function(a, b)
    if a.priority ~= b.priority then return a.priority > b.priority end
    return a.order < b.order
  end)
  for _, item in ipairs(choices) do visit(item.text, item.segmented, item.joined) end
  return faded
end
local function configured_words(schema, input, normalize)
  local texts = {}
  normalize = normalize or function(text) return text end
  configured(schema, input, function(text) texts[normalize(text)] = true end)
  return texts
end
local function initial_readings(bucket)
  local readings = {}
  for reading in pairs(bucket) do readings[#readings+1] = reading end
  table.sort(readings)
  return readings
end
local function lookup(schema, input, emit, supported, include_learned, app)
  configured(schema, input, function(text) emit(text, "finput_word") end)
  return lookup_learned(schema, input, function(text, segmented, joined)
    if (not include_learned or include_learned(text)) and
        (segmented or joined or not supported or supported(text)) then
      emit(text, "finput_word")
    end
  end, app)
end
local function ensure_base(env)
  if env.base == nil then
    -- A translator without a user dictionary tells new words apart from base
    -- dictionary words whose frequency was raised by selecting them.
    env.base = Component.Translator(env.engine, "finput_base", "script_translator") or
               Component.Translator(env.engine, "", "script_translator@translator") or false
  end
  return env.base or nil
end
local collect_configured_matches, collect_learned_matches
collect_configured_matches = function(schema, input, fuzzy)
  local flex = ensure_configured_index(schema, input)
  local cache_key = schema.schema_id .. ":" .. (fuzzy or default_fuzzy).key .. ":" .. input
  if configured_matches[cache_key] then return configured_matches[cache_key] end
  local matches, seen = {}, {}
  for_each_flexible(flex, input, fuzzy, true, function(reading, entry, m)
    if not seen[entry.text] then
      seen[entry.text] = true
      matches[#matches + 1] = {
        text = entry.text, reading = reading, full = m.full,
        full_count = m.full_count, span = #entry.canonical, order = #matches + 1,
      }
    end
  end)
  table.sort(matches, function(a, b)
    if a.full ~= b.full then return a.full end
    if a.full_count ~= b.full_count then return a.full_count > b.full_count end
    if a.span ~= b.span then return a.span < b.span end
    return a.order < b.order
  end)
  if #matches <= 256 then
    if (configured_matches.count or 0) >= 32 then configured_matches = {} end
    configured_matches[cache_key] = matches
    configured_matches.count = (configured_matches.count or 0) + 1
  end
  return matches
end
collect_learned_matches = function(input, fuzzy)
  local matches, seen = {}, {}
  local now = os.time()
  for_each_flexible(learned_flexible, input, fuzzy, true, function(reading, entry, m)
    local typed = chinese_history(reading, input, entry.text)
    local base = chinese_history(reading, reading, entry.text)
    local prev = seen[entry.text]
    local item = {
      text = entry.text, reading = reading, segmented = true, full = m.full,
      full_count = m.full_count, span = #entry.canonical,
      count = memory.score(typed, now), base = memory.score(base, now),
      order = #matches + 1,
    }
    if not prev then
      seen[entry.text] = item
      matches[#matches + 1] = item
    elseif (item.full and not prev.full) or
        (item.full == prev.full and item.count > prev.count) or
        (item.full == prev.full and item.count == prev.count and item.full_count > prev.full_count) then
      for k, v in pairs(item) do if k ~= "order" then prev[k] = v end end
    end
  end)
  local bucket = learned_initials[input]
  if bucket then
    for _, reading in ipairs(initial_readings(bucket)) do
      if reading ~= input then
        for _, entry in ipairs(bucket[reading]) do
          if not seen[entry.text] then
            local typed = chinese_history(reading, input, entry.text)
            local base = chinese_history(reading, reading, entry.text)
            local expired = not entry.segmented and
                (not typed or memory.faded(typed, now)) and
                memory.faded(base or typed, now)
            if not expired then
              local item = {
                text = entry.text, reading = reading, segmented = entry.segmented,
                full = false, full_count = 0, span = #reading,
                count = memory.score(typed, now), base = memory.score(base, now),
                order = #matches + 1,
              }
              seen[entry.text] = item
              matches[#matches + 1] = item
            end
          end
        end
      end
    end
  end
  table.sort(matches, function(a, b)
    if a.full ~= b.full then return a.full end
    if a.count ~= b.count then return a.count > b.count end
    if a.segmented ~= b.segmented then return a.segmented end
    if a.full_count ~= b.full_count then return a.full_count > b.full_count end
    if a.span ~= b.span then return a.span < b.span end
    if a.base ~= b.base then return a.base > b.base end
    return a.order < b.order
  end)
  return matches
end
local function lookup_flexible(schema, input, emit)
  if not code_for(input) then return end
  local fuzzy = read_fuzzy_flags(schema)
  for _, item in ipairs(collect_configured_matches(schema, input, fuzzy)) do
    emit(item.text, "finput_word")
  end
  for _, item in ipairs(collect_learned_matches(input, fuzzy)) do
    if item.segmented then emit(item.text, "finput_word") end
  end
end
function words.func(input, seg, env)
  -- The Japanese translator checks learned candidates against the same model
  -- it uses to generate the base menu.
  if env.japanese or not seg:has_tag("abc") then return end
  if input:find("[A-Z]") then return end
  if not code_for(input) then return end
  local seen = {}
  local mixed_preedit
  local function spaced_preedit(text)
    if mixed_preedit == nil and text:find("[A-Za-z]") and env.zh_mixed then
      mixed_preedit = env.zh_mixed.display_preedit(env, env.zh_mixed.segment(input)) or false
    end
    return mixed_preedit or nil
  end
  local function emit(text, kind)
    if seen[text] then return end
    seen[text] = true
    local word = Candidate(kind or "finput_word", seg.start, seg._end, text, marker)
    local display = spaced_preedit(text)
    if display then word.preedit = display end
    word.quality = 10000
    yield(word)
  end
  local allow_learned = not env.engine.context:get_option("finput_associate") and
      function(text) return not is_circled_number(text) end or nil
  lookup(env.engine.schema, input, function(text) emit(text) end, nil, allow_learned, env.engine.context:get_property("finput_application"))
  local pair = temporary(env.engine.context, input)
  if pair then emit(pair) end
  if seg._end ~= #env.engine.context.input then return end
  local fuzzy = env.fuzzy or read_fuzzy_flags(env.engine.schema)
  for _, item in ipairs(collect_configured_matches(env.engine.schema, input, fuzzy)) do
    emit(item.text, configured_initials_type .. item.reading)
  end
  for _, item in ipairs(collect_learned_matches(input, fuzzy)) do
    emit(item.text, (item.full and reading_type or initials_type) .. item.reading)
  end
end
local function remove(schema, input, text, keep_native, learned_only, typed_input)
  if not code_for(input, true) then return false end
  if db then
    local key = schema.schema_id .. "/" .. input
    learned_cache[key] = nil
    local old = db:fetch(key) or ""
    local kept = {}
    for entry in old:gmatch("[^\n]+") do
      if decode_entry(entry) ~= text then kept[#kept+1] = entry end
    end
    local value = table.concat(kept, "\n")
    if value ~= old and not update_learned(key, value) then return false end
    learned_version = learned_version + 1
    if keep_native then
      db:erase(native_key(schema.schema_id, input, text))
    elseif not db:update(native_key(schema.schema_id, input, text), "deleted") then
      return false
    end
    if schema.schema_id == "finput_zh" then
      db:erase(chinese_usage_key(input, input, text))
      local syls = align_syllables(input, text, true)
      local short = syls and syllables_short(syls)
      if short and short ~= input then db:erase(chinese_usage_key(input, short, text)) end
      if typed_input and typed_input ~= input then
        db:erase(chinese_usage_key(input, typed_input, text))
      end
    end
  end
  if learned_only then return db ~= nil end
  local records = {}
  configured(schema, input, function(word, key)
    if word == text then records[#records+1] = key end
  end)
  if #records == 0 then return db ~= nil end
  local file = io.open(deleted_path, "ab")
  if not file then return false end
  local written = file:write(table.concat(records, "\n"), "\n")
  local closed = file:close()
  if not written or not closed then return false end
  for _, key in ipairs(records) do deleted[key] = true end
  configured_matches = {}
  return true
end
local function native_entry(ud, input, text, env)
  local variants = {input}
  local zh = env.engine.schema.schema_id == "finput_zh"
  local t2s = zh and opencc_t2s() or nil
  local normalized_text = t2s and convert_opencc(t2s, text) or text
  if env.engine.schema.schema_id == "finput_ja" then
    local ok, module = pcall(require, "finput_japanese")
    if ok and module and module.reading then
      local canonical = module.dictionary_code(input)
      if canonical and canonical ~= input then variants[#variants + 1] = canonical end
      local kana = module.reading(input)
      if kana and kana ~= input then variants[#variants + 1] = kana end
    end
  end
  local function find(prefix, normalized, code)
    local rows = ud:lookup_words(prefix, true, 1000)
    if not rows then return end
    for entry in rows:iter() do
      local entry_code = (entry.custom_code or ""):gsub("%s+", ""):gsub("'", "")
      local same_text = entry.text == text or (t2s and convert_opencc(t2s, entry.text) == normalized_text)
      if same_text and (entry_code == normalized or entry.custom_code == code) then
        return entry
      end
    end
  end
  for _, code in ipairs(variants) do
    local normalized = code:gsub("%s+", ""):gsub("'", "")
    local entry = find(code, normalized, code)
    if entry then return entry end
    -- Japanese user dictionaries can separate kana syllables with spaces.
    local count = utf8.len(code) or #code
    for length = 1, math.min(count - 1, 6) do
      local finish = utf8.offset(code, length + 1)
      if not finish then break end
      entry = find(code:sub(1, finish - 1), normalized, code)
      if entry then return entry end
    end
  end
end
restore_native = function(env, input, text, only_new)
  if not code_for(input) then return false end
  local memory
  local ok, restored = pcall(function()
    memory = Memory(env.engine, env.engine.schema)
    local ud = memory.user_dict
    if not ud then return false end
    local entry = native_entry(ud, input, text, env)
    if not entry or not entry.commit_count or entry.commit_count <= 0 then return false end
    if only_new and entry.commit_count ~= 1 then return false end
    return ud:update_entry(entry, -1, "", ud.name)
  end)
  if memory then pcall(function() memory:disconnect() end) end
  return ok and restored or false
end
local function delete_selected(key, env)
  if key ~= "Control+d" then return false end
  local ctx = env.engine.context
  if not ctx:has_menu() then return false end
  local grid = tonumber(ctx:get_property(grid_page)) ~= nil
  -- An explicitly configured compact paging key keeps its existing meaning.
  if not grid and (key == env.prev or key == env.next) then return false end
  local selected = ctx:get_selected_candidate()
  if selected then
    local code = ctx:get_property(segment_code)
    local input = code ~= "" and code or ctx.input:sub(selected.start + 1, selected._end)
    local index = ctx.composition:back().selected_index
    local removed, restored, seen = false, false, {}
    if temporary(ctx, input) == selected.text then
      pending_by_session[ctx:get_property("finput_pair_session")][input] = nil
      learned_version = learned_version + 1
      removed = true
    end
    for _, word in ipairs(selected:get_genuines()) do
      if word.start == selected.start and word._end == selected._end and not seen[word.text] and
          (word.comment == marker or word.comment == learned_marker) then
        seen[word.text] = true
        local learned = word.comment == learned_marker
        local reading = full_reading(word)
        local canonical
        if not reading and env.engine.schema.schema_id == "finput_zh" and not learned then
          reading, canonical = match_novel_word(env.engine.schema, input, word.text, env.fuzzy)
        end
        reading = reading or input
        if not canonical and env.engine.schema.schema_id == "finput_zh" then
          canonical = canonical_for_entry(env.engine.schema, reading, word.text)
        end
        removed = remove(env.engine.schema, reading, word.text, learned, false, input) or removed
        if learned or not env.japanese then
          restored = restore_native(env, reading, word.text) or restored
          if canonical and canonical ~= reading then
            restored = restore_native(env, canonical, word.text) or restored
          end
        end
      end
    end
    if removed or restored then
      ctx:refresh_non_confirmed_composition()
      if ctx:has_menu() then
        local seg = ctx.composition:back()
        while index > 0 and not seg:get_candidate_at(index) do index = index - 1 end
        seg.selected_index = index
      end
    end
  end
  if grid then ctx:set_property(grid_page, paged) end
  return true
end
-- Share one OpenCC instance per config across all schemas, filters, and
-- sessions in this single-threaded Rime process, loading s2t.json lazily.
local shared_opencc = {}
local function get_opencc(config)
  local cached = shared_opencc[config]
  if cached ~= nil then return cached or nil end
  local ok, cc = pcall(Opencc, config)
  shared_opencc[config] = ok and cc or false
  return ok and cc or nil
end
opencc_t2s = function() return get_opencc("t2s.json") end
opencc_s2t = function() return get_opencc("s2t.json") end

-- Normalize Chinese text with an OpenCC instance (t2s or s2t).
-- Cache the resolved method and recent results per OpenCC instance to avoid
-- allocating closures and re-crossing Lua/C++ on every candidate.
local opencc_cache = setmetatable({}, {__mode = "k"})
convert_opencc = function(env_or_opencc, text)
  local opencc = type(env_or_opencc) == "table" and env_or_opencc.opencc or env_or_opencc
  if not text or text == "" or not opencc or not text:find("[\128-\255]") then return text end
  local slot = opencc_cache[opencc]
  if not slot then
    local fn, kind
    if opencc.convert then fn, kind = opencc.convert, 1
    elseif opencc.convert_text then fn, kind = opencc.convert_text, 1
    elseif opencc.convert_word then fn, kind = opencc.convert_word, 2
    end
    slot = {fn = fn, kind = kind, map = {}, count = 0}
    opencc_cache[opencc] = slot
  end
  if not slot.fn then return text end
  local hit = slot.map[text]
  if hit ~= nil then return hit end
  local out = text
  local ok, res = pcall(slot.fn, opencc, text)
  if ok then
    if slot.kind == 1 and type(res) == "string" and res ~= "" then
      out = res
    elseif slot.kind == 2 and type(res) == "table" and res[1] then
      out = res[1]
    end
  end
  if slot.count >= 2048 then
    slot.map = {}
    slot.count = 0
  end
  slot.map[text] = out
  slot.count = slot.count + 1
  return out
end
local to_simplified = convert_opencc
-- Only cache the immutable dictionary. Each filter belongs to one schema
-- instance and drops the bounded cache when that instance is redeployed.
local function base_words(env, code, limit)
  local cache = env.base_cache
  if cache and cache[code] then
    local hit = cache[code]
    return hit.entries, hit.order
  end
  local entries, order = {}, {}
  local ok = pcall(function()
    local base = ensure_base(env)
    if not base then return end
    local segment = Segment(0, #code)
    segment.tags = Set({"abc"})
    local results = base:query(code, segment)
    if results then
      for c in results:iter() do
        if c._end < #code then break end
        if c._end == #code and c.type ~= "user_phrase" then
          order[#order + 1] = c.text
          if c.type ~= "sentence" then entries[to_simplified(env, c.text)] = true end
          if limit and #order >= limit then break end
        end
      end
    end
  end)
  if not ok then return {}, {} end
  -- A partial ranking must never be used for word membership tests.
  if (not limit or #order < limit) and #order <= 2048 then
    if not cache or cache[0] >= 64 then
      cache = {[0]=0}
      env.base_cache = cache
    end
    cache[code] = {entries=entries, order=order}
    cache[0] = cache[0] + 1
  end
  return entries, order
end
local novel = {}
function novel.init(env)
  if env.engine.schema.schema_id == "finput_ja" then
    env.dictionary_code = require("finput_japanese").dictionary_code
  else
    env.opencc = opencc_t2s()
    env.fuzzy = read_fuzzy_flags(env.engine.schema)
  end
end
-- Snapshot only the reading keys. Never keep a DB iterator or a Rime
-- session alive between settings calls. Resume by key even after a write.
local function assembled_page(prefix, cursor)
  local keys = assembled_readings[prefix]
  if not keys then
    keys = {}
    for key, value in db:query(prefix):iter() do
      local input = key:sub(#prefix + 1)
      if value:find("\t", 1, true) and code_for(input, true) then keys[#keys+1] = input end
    end
    table.sort(keys)
    assembled_readings[prefix] = keys
  end
  if not cursor then return keys, 1, #keys end
  local lo, hi = 1, #keys + 1
  while lo < hi do
    local mid = (lo + hi) // 2
    if keys[mid] <= cursor then lo = mid + 1 else hi = mid end
  end
  return keys, lo, math.min(lo + 63, #keys)
end

-- The settings window uses a private session. Apply the same base-dictionary
-- check as the candidate dot, yielding the broker between bounded pages.
manage_words = function(ctx, env)
  local request = ctx:get_property("finput_manage_words")
  local schema = env.engine.schema
  local rows = {}
  local cursor = request:match("^list\t([A-Za-z0-9'_-]*)$")
  if request == "list" or cursor then
    novel.init(env)
    local keys, first, last = assembled_page(env.prefix, cursor)
    for i = first, last do
      local input = keys[i]
      local value = db:fetch(env.prefix .. input)
      if value then
        local base
        for text in ("\n" .. value):gmatch("\n\t([^\n]+)") do
          local check_code = not env.dictionary_code and canonical_for_entry(schema, input, text) or input
          if check_code == input then
            if not base then
              local code = input
              if env.dictionary_code then code = env.dictionary_code(input)
              elseif code:find("[A-Z]") then code = code:lower() end
              base = code and base_words(env, code) or {}
            end
            if not base[to_simplified(env, text)] then rows[#rows+1] = input .. "\t" .. text end
          else
            local canonical_base = base_words(env, check_code) or {}
            if not canonical_base[to_simplified(env, text)] then rows[#rows+1] = input .. "\t" .. text end
          end
        end
      end
    end
    table.sort(rows)
    if cursor then table.insert(rows, 1, last < #keys and keys[last] or "") end
  else
    local batch = request:match("^delete_batch\n(.+)$")
    local single = request:match("^delete\t([^\n]+)$")
    if not batch and not single then return end
    local targets = {}
    for row in ((batch or single) .. "\n"):gmatch("([^\n]*)\n") do
      local input, text = row:match("^([^\t]+)\t([^\t\r\n]+)$")
      if not code_for(input, true) or #targets >= 64 then return end
      targets[#targets+1] = {input, text}
    end
    local removed = 0
    for _, target in ipairs(targets) do
      local input, text = target[1], target[2]
      local value = "\n" .. (db:fetch(env.prefix .. input) or "") .. "\n"
      if value:find("\n\t" .. text .. "\n", 1, true) then
        local canonical = not env.japanese and canonical_for_entry(schema, input, text)
        if not remove(schema, input, text, false, true) then return end
        removed = removed + 1
        if not env.japanese then
          restore_native(env, input, text)
          if canonical and canonical ~= input then restore_native(env, canonical, text) end
        end
      end
    end
    rows[1] = tostring(removed)
  end
  ctx:set_property("finput_managed_words", "ok\n" .. table.concat(rows, "\n"))
end
function novel.func(stream, env)
  local ctx = env.engine.context
  local schema = env.engine.schema
  local custom = {}
  local segmented = ctx:get_property(segment_code)
  local cache = {}
  local function in_base_dictionary(code, text)
    if env.dictionary_code then code = env.dictionary_code(code)
    elseif code and code:find("[A-Z]") then code = code:lower() end
    if not code then return false end
    local entries = cache[code]
    if not entries then
      entries = base_words(env, code)
      cache[code] = entries
    end
    return entries[to_simplified(env, text)]
  end
  for c in stream:iter() do
    if c.comment == marker then
      local reading = full_reading(c)
      local code = reading or (segmented ~= "" and segmented or ctx.input:sub(c.start + 1, c._end))
      if code_for(code, true) then
        -- A directly selected sentence need not be a standalone dictionary entry.
        -- Only explicit registrations and assembled phrases can be novel words.
        custom[code] = custom[code] or configured_words(schema, code)
        local manual = custom[code][c.text] or learned_entries(schema, code)["\t" .. c.text]
        local dict_code = code
        if not manual and not env.dictionary_code and not reading then
          local matched_reading, matched_canonical = match_novel_word(schema, code, c.text, env.fuzzy)
          if matched_reading then
            manual = true
            dict_code = matched_canonical or matched_reading
          end
        elseif manual and not env.dictionary_code then
          dict_code = canonical_for_entry(schema, code, c.text) or code
        end
        if not manual or in_base_dictionary(dict_code, c.text) then c.comment = learned_marker end
      end
    end
    yield(c)
  end
end

local promoted = {}
function promoted.init(env)
  novel.init(env)
  if env.dictionary_code then
    env.japanese = require("finput_japanese")
  else
    env.zh_mixed = require("finput_zh_mixed")
  end
end
local function base_ranks(env, code, segmented, whole, normalize)
  local ranks, fixed, count = {}, {}, 0
  local function add_normalized(text)
    if not ranks[text] then
      count = count + 1
      ranks[text] = count
    end
  end
  local function add(text)
    add_normalized(normalize(text))
  end
  local function add_configured(text)
    text = normalize(text)
    fixed[text] = true
    add_normalized(text)
  end
  local schema, ctx = env.engine.schema, env.engine.context
  local piece = Segment(0, #code)
  piece.tags = Set({"abc"})
  if env.japanese then
    -- The built-in Japanese converter's POS-ranked results can differ from
    -- the raw script translator. Reuse its candidate order without history,
    -- and cache the ranked baseline order across keystrokes/previews.
    ensure_base(env)
    fixed = configured_words(schema, code, normalize)
    local cache = env.ja_base_cache
    local cached = cache and cache[code]
    if cached then
      return cached, fixed
    end
    env.japanese.base_candidates(code, piece, env, add)
    if not cache or cache[0] >= 32 then
      cache = {[0] = 0}
      env.ja_base_cache = cache
    end
    cache[code] = ranks
    cache[0] = cache[0] + 1
  else
    configured(schema, code, add_configured)
    if code:find("[A-Z]") then
      local matched_mixed, lowered_results = env.zh_mixed.mixed_forms(code, env, true)
      for _, entry in ipairs(matched_mixed) do add(entry.text) end
      add(code)
      for _, entry in ipairs(lowered_results) do add(entry.text) end
    else
      if whole and not segmented then
        for _, item in ipairs(collect_configured_matches(schema, code, env.fuzzy)) do
          add_configured(item.text)
        end
        if ctx:get_option("finput_english_mixed") and env.zh_mixed and env.zh_mixed.segment(code) then
          local matched_mixed = env.zh_mixed.mixed_forms(code, env, true)
          for _, entry in ipairs(matched_mixed) do add(entry.text) end
        end
      end
      local _, order = base_words(env, code)
      for _, text in ipairs(order) do add(text) end
    end
  end
  return ranks, fixed
end
function promoted.func(stream, env)
  local ctx = env.engine.context
  local segmented = ctx:get_property(segment_code)
  local function normalize(text)
    return env.opencc and to_simplified(env, text) or text
  end
  -- Count visible positions after reranking. The final Chinese uniquifier
  -- merges candidates with the same text, even if they cover different spans.
  local spans, seen = {}, {}
  for candidate in stream:iter() do
    local c = candidate
    local key = c.start .. ":" .. c._end
    local span = spans[key]
    if not span then
      span = {position=0}
      spans[key] = span
    end
    local first = not seen[c.text]
    if first then
      seen[c.text] = true
      span.position = span.position + 1
    end
    -- Configured shortcuts are fixed by definition. Computing base_ranks
    -- just to rediscover that fact can enumerate thousands of homophones.
    if first and c.comment == learned_marker and
        not (segmented == "" and c._end == #ctx.input and
             (c:get_genuine() or c).type:sub(1, #configured_initials_type) == configured_initials_type) then
      local code = segmented ~= "" and segmented or ctx.input:sub(c.start + 1, c._end)
      if code_for(code, true) then
        if not span.ranks then
          span.ranks, span.fixed = base_ranks(env, code, segmented ~= "",
            c._end == #ctx.input, normalize)
        end
        local text = normalize(c.text)
        local rank = span.ranks[text]
        -- Learning a full spelling can make a phrase available under initials
        -- where it previously did not appear at all.
        local new_initial = not rank and learned_initial_reading(c:get_genuine() or c)
        if not span.fixed[text] and (new_initial or (rank and span.position < rank)) then
          -- Keep the genuine learned comment for deletion and ranking.
          c = ShadowCandidate(c, c.type, "", promoted_marker)
        end
      end
    end
    yield(c)
  end
end
local paging = {}
function paging.init(env)
  local schema = env.engine.schema
  env.prev = schema.config:get_string("finput_page/prev") or "bracketleft"
  env.next = schema.config:get_string("finput_page/next") or "bracketright"
  if schema.schema_id == "finput_ja" then
    -- Resolve at initialization, since the Japanese module uses this module for learning.
    env.preview_japanese = require("finput_japanese").preview_selected
  end
end
local function set_highlight(ctx, seg, target, env)
  if target == seg.selected_index then return end
  seg.selected_index = target
  if env.preview_japanese then env.preview_japanese(ctx) end
end
function paging.func(key, env)
  local ctx = env.engine.context
  if key:release() or ctx:get_option("ascii_mode") or not ctx:has_menu() then return 2 end
  local k = key:repr()
  if k == "Left" or k == "Right" then
    local seg = ctx.composition:back()
    local target = seg.selected_index + (k == "Right" and 1 or -1)
    if target >= 0 and seg:get_candidate_at(target) then
      set_highlight(ctx, seg, target, env)
    end
    return 1
  end
  if k ~= env.prev and k ~= env.next then return 2 end
  local seg = ctx.composition:back()
  local grid_size = tonumber(ctx:get_property(grid_page))
  local size = grid_size or env.engine.schema.page_size
  local start = seg.selected_index - seg.selected_index % size
  local target = start + (k == env.next and size or -size)
  if target >= 0 and seg:get_candidate_at(target) then
    set_highlight(ctx, seg, target, env)
    if grid_size then ctx:set_property(grid_page, paged) end
    return 1
  end
  return 2
end
local function commit_literal(env, ctx, text)
  if ctx:is_composing() then ctx:commit() end
  interrupt(ctx)
  env.engine:commit_text(text)
  context.note_commit(ctx, text)
end
local function uppercase(key, env)
  local ctx = env.engine.context
  if ctx:get_option("ascii_mode") or key:release() or
      key:ctrl() or key:alt() or key:super() or key:caps() or
      key.keycode < 65 or key.keycode > 90 then
    return 2
  end
  local letter = string.char(key.keycode)
  if env.engine.schema.schema_id == "finput_ja" or
      ctx:get_option("finput_uppercase_conversion") or ctx:is_composing() then
    ctx:push_input(letter)
  else
    -- In Japanese, a key claimed by TSF's probe may not produce WM_CHAR
    -- even when the editor later declines it. Commit the letter explicitly.
    commit_literal(env, ctx, letter)
  end
  return 1
end
-- tip.hpp holds Caps Lock with Shift and marks each printable key with Rime's
-- Caps Lock modifier. The key types its fullwidth form, and a pending reading
-- is committed first like Enter. In the schemas this follows ascii_composer,
-- so the key also cancels librime's pending Shift toggle.
local function fullwidth(key, env)
  local ctx = env.engine.context
  if key:release() or not key:caps() or ctx:get_option("ascii_mode") or
      key.keycode < 0x21 or key.keycode > 0x7e then
    return 2
  end
  commit_literal(env, ctx, utf8.char(key.keycode + 0xfee0))
  return 1
end
local function learn(schema, input, text, ctx, assembled)
  interrupt(ctx)
  local japanese = schema == "finput_ja"
  if db and ctx:get_option("finput_learning") and code_for(input, true) then
    if not japanese and assembled then
      local syls = align_syllables(input, text, true)
      local canonical = syls and code_for(table.concat(syls))
      if canonical then input = canonical end
    end
    local weight = assembled and 5 or 2
    local app = ctx:get_property("finput_application")
    if remember(schema .. "/" .. input, text, assembled, japanese and weight, nil, app) and not japanese then
      record_chinese_selection(input, input, text, weight, app)
    end
  end
end
return {native_preference=native_preference, history_for=history_for, temporary=temporary, ensure_base=ensure_base,
  collect_configured_matches=collect_configured_matches, collect_learned_matches=collect_learned_matches,
  read_fuzzy_flags=read_fuzzy_flags, lookup=lookup, lookup_flexible=lookup_flexible, configured=configured, lookup_learned=lookup_learned, learn=learn, interrupt=interrupt,
  version=function() return learned_version end,
  order_symbols=order_symbols, commit_symbol_preview=commit_symbol_preview,
  prefer_fullwidth_digits=prefer_fullwidth_digits, record_digit_width=record_digit_width,
  configured_words=configured_words, full_reading=full_reading, learned_initial_reading=learned_initial_reading,
  has_learned_initials=has_learned_initials, chinese_selections=chinese_selections,
  override_code=candidate_override_code,
  is_model_marked=is_model_marked, strip_model_mark=strip_model_mark, is_circled_number=is_circled_number,
  marker=marker, correction=correction, to_simplified=to_simplified,
  convert_opencc=convert_opencc, opencc_t2s=opencc_t2s, opencc_s2t=opencc_s2t,
  japanese_fuzzy=japanese_fuzzy, japanese_fuzzy_code=japanese_fuzzy_code,
  grid_page=grid_page, candidate_slot=candidate_slot, commit_slot=commit_slot,
  native_visible=native_visible, base_words=base_words,
  delete_selected=delete_selected, novel=novel, promoted=promoted, translator=words, paging=paging, uppercase=uppercase,
  fullwidth=fullwidth}
