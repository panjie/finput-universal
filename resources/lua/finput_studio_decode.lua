-- Clause Studio input parsing, clause decoding, surface alignment, and
-- uncertainty tagging shared by Chinese and Japanese modes.
local context = require("finput_context")
local digits = require("finput_digits")
local lexicon = require("finput_en_lexicon")
local ja = require("finput_japanese")
local ja_mixed = require("finput_ja_mixed")
local punctuation = require("finput_punctuation")
local words = require("finput_words")
local zh_mixed = require("finput_zh_mixed")
local doc = require("finput_studio_doc")
local raw = require("finput_raw")

local M = {}

M.MAX_INPUT_BYTES = 240

local ja_native, ja_native_tried = nil, false
local function get_ja_native()
  if ja_native_tried then return ja_native end
  ja_native_tried = true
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

function M.slice(text, first, last)
  return text:sub(utf8.offset(text, first), (utf8.offset(text, last + 1) or #text + 1) - 1)
end

function M.has_kanji(text)
  for _, cp in utf8.codes(text) do
    if cp >= 0x4e00 and cp <= 0x9fff then return true end
  end
  return false
end

function M.to_hiragana(text)
  local out = {}
  for _, cp in utf8.codes(text) do
    if cp >= 0x30a1 and cp <= 0x30f6 then
      out[#out + 1] = utf8.char(cp - 0x60)
    else
      out[#out + 1] = utf8.char(cp)
    end
  end
  return table.concat(out)
end

function M.to_fullwidth_ascii(text)
  local out = {}
  for _, cp in utf8.codes(text) do
    if cp >= 0x21 and cp <= 0x7e then
      out[#out + 1] = utf8.char(cp + 0xfee0)
    elseif cp == 0x20 then
      out[#out + 1] = "　"
    else
      out[#out + 1] = utf8.char(cp)
    end
  end
  return table.concat(out)
end

function M.literal_label(raw_tok, japanese, display, env)
  if display and display ~= "" then return display end
  if raw_tok and raw_tok:match("^[a-z]+$") then
    local canon = lexicon.lookup(raw_tok)
    if canon and canon ~= "" then return canon end
  end
  if japanese and raw_tok:match("^%d+$") and env and words.prefer_fullwidth_digits(env) then
    return digits.fullwidth(raw_tok)
  end
  return raw_tok
end

function M.dictionary(env, code, base)
  if env.dictionary == nil then
    env.dictionary = Component.Translator(env.engine, "", "script_translator@translator") or false
  end
  if not env.dictionary then return nil end
  local segment = Segment(0, #code)
  segment.tags = Set({"abc"})
  return (base and words.ensure_base(env) or env.dictionary):query(code, segment)
end

-- Use the engine's actual syllabification, including configured fuzzy spelling.
function M.pinyin_units(env, input, display)
  local stock
  local stream = M.dictionary(env, input)
  if stream then
    for c in stream:iter() do
      if c._end == #input and c.preedit ~= "" then display, stock = c.preedit, c end
      break
    end
  end
  return context.parse_pinyin_syllables(input, display, 1), stock
end

function M.parse_native_tail_units(env, tail_raw)
  if tail_raw == "" then return {} end
  local lower = tail_raw:lower()
  local parsed
  if env.japanese then
    parsed = ja.reading_units(lower, nil, false, false)
  else
    parsed = M.pinyin_units(env, lower, nil)
    if not parsed then
      for split = 1, #lower - 1 do
        local rest = M.pinyin_units(env, lower:sub(split + 1), nil)
        if rest and #rest > 0 then
          parsed = {{raw = lower:sub(1, split), label = lower:sub(1, split)}}
          for _, u in ipairs(rest) do parsed[#parsed + 1] = u end
          break
        end
      end
    end
  end
  if not parsed or #parsed == 0 then
    return {{raw = tail_raw, label = lower}}
  end
  -- Restore exact byte slices from tail_raw so concat(u.raw) == s.input always holds.
  local out, pos = {}, 1
  for _, u in ipairs(parsed) do
    local len = #(u.raw or "")
    if len == 0 or pos + len - 1 > #tail_raw then
      return {{raw = tail_raw, label = lower}}
    end
    out[#out + 1] = {
      raw = tail_raw:sub(pos, pos + len - 1),
      label = u.label,
      literal = u.literal,
      punct = u.punct,
    }
    pos = pos + len
  end
  if pos ~= #tail_raw + 1 then
    return {{raw = tail_raw, label = lower}}
  end
  return out
end

function M.mixed_units(env, input, japanese, allow_lowercase_mixed)
  local run_pat = japanese and "[A-Za-z0-9'_-]" or "[A-Za-z0-9']"
  local quotes = {}
  local out = {}
  local pos, n = 1, #input
  local has_editable = false
  local function push_literal(tok, display)
    if tok == "" then return end
    out[#out + 1] = {raw = tok, label = M.literal_label(tok, japanese, display, env), literal = true, punct = false}
  end
  local function push_editable(chunk)
    if chunk == "" then return end
    local sub
    if japanese then
      sub = ja.reading_units(chunk:lower(), nil, false, false)
    else
      sub = M.pinyin_units(env, chunk, nil)
      if not sub or #sub == 0 then
        local fallback = M.parse_native_tail_units(env, chunk)
        if fallback and #fallback > 0 then sub = fallback end
      end
    end
    if not sub or #sub == 0 then
      out[#out + 1] = {raw = chunk, label = chunk, literal = true, punct = false}
    else
      for _, u in ipairs(sub) do
        if not u.literal and not u.punct then has_editable = true end
        out[#out + 1] = u
      end
    end
  end
  local function push_native_with_digits(chunk)
    local i, m = 1, #chunk
    local editable_pat = japanese and "^[a-z'_-]+" or "^[a-z']+"
    while i <= m do
      local s1, e1 = chunk:find("^%d+", i)
      if s1 then
        push_literal(chunk:sub(s1, e1))
        i = e1 + 1
      else
        local s2, e2 = chunk:find(editable_pat, i)
        if s2 then
          push_editable(chunk:sub(s2, e2))
          i = e2 + 1
        else
          local s3, e3 = chunk:find("^[^A-Za-z0-9']+", i)
          if s3 then
            push_literal(chunk:sub(s3, e3))
            i = e3 + 1
          else
            push_literal(chunk:sub(i, i))
            i = i + 1
          end
        end
      end
    end
  end
  while pos <= n do
    local ch = input:sub(pos, pos)
    local dec_s, dec_e
    if ch:match("%d") then
      dec_s, dec_e = input:find("^%d+%.[0-9.]*%d", pos)
      if dec_s and input:sub(dec_s, dec_e):find("%.%.", 1, true) then
        dec_s, dec_e = nil, nil
      end
    end
    if ch == raw.open then
      -- Keep the encoded bytes for undo/splicing, but only expose the
      -- literal surface. Like punctuation, this is a fixed clause.
      local last = input:find(raw.close, pos + 1, true)
      if not last then return nil end
      out[#out + 1] = {raw = input:sub(pos, last), label = input:sub(pos + 1, last - 1),
                       literal = true, punct = true}
      pos = last + 1
    elseif dec_s then
      push_literal(input:sub(dec_s, dec_e))
      pos = dec_e + 1
    elseif ch:match(run_pat) then
      local finish = pos
      while finish < n do
        local nxt = input:sub(finish + 1, finish + 1)
        if not nxt:match(run_pat) then break end
        if nxt:match("%d") then
          local ds, de = input:find("^%d+%.[0-9.]*%d", finish + 1)
          if ds and not input:sub(ds, de):find("%.%.", 1, true) then break end
        end
        finish = finish + 1
      end
      local run = input:sub(pos, finish)
      if run:find("[A-Z]") or allow_lowercase_mixed then
        local segs = japanese and ja_mixed.segment(run) or zh_mixed.segment(run)
        if segs then
          for _, seg in ipairs(segs) do
            if seg.kind == "en" then
              push_literal(seg.raw, seg.display)
            else
              push_native_with_digits(seg.raw)
            end
          end
        elseif run:find("[A-Z]") then
          push_literal(run)
        else
          push_native_with_digits(run)
        end
      else
        push_native_with_digits(run)
      end
      pos = finish + 1
    else
      local forms = punctuation.forms_for_mark(ch, env, quotes)
      local label = (forms and forms[1]) or ch
      out[#out + 1] = {raw = ch, label = label, literal = true, punct = true}
      pos = pos + 1
    end
  end
  if not has_editable or #out == 0 then return nil end
  return out, nil
end

function M.units(ctx, env, pending_split)
  local inp = ctx.input
  if not env.japanese then
    local allow_mixed = ctx:get_option("finput_english_mixed")
    if inp:match("^[a-z']+$") then
      if allow_mixed and zh_mixed.segment(inp) then
        local mixed_u = M.mixed_units(env, inp, false, true)
        if mixed_u then return mixed_u, nil end
      end
      return M.pinyin_units(env, inp, ctx:get_preedit().text)
    end
    return M.mixed_units(env, inp, false, allow_mixed)
  end
  local allow_mixed = ctx:get_option("finput_english_mixed")
  if inp:match("^[a-z'_-]+$") or
      (inp:match("^[A-Za-z'_-]+$") and
       (ctx:get_property("finput_ja_hiragana") == inp or
        ctx:get_property("finput_ja_katakana") == inp)) then
    if allow_mixed and inp:match("^[a-z'_-]+$") and
        ctx:get_property("finput_ja_hiragana") ~= inp and
        ctx:get_property("finput_ja_katakana") ~= inp and
        ja.reading(inp):find("[ -~]") and ja_mixed.segment(inp) then
      return M.mixed_units(env, inp, true, true)
    end
    local result = ja.reading_units(inp:lower(), pending_split, false, false)
    if #result > 0 then return result end
    return nil
  end
  return M.mixed_units(env, inp, true, allow_mixed)
end

function M.is_segmentable(ctx, env)
  local inp = ctx.input
  if not inp or inp == "" or #inp > M.MAX_INPUT_BYTES then return false end
  if raw.has_raw(inp) then
    return not raw.is_active(inp) and inp:gsub(raw.open .. ".-" .. raw.close, ""):find("[a-z]") ~= nil
  end
  if inp:match("^[a-z'_-]+$") then return true end
  if env.japanese and inp:match("^[A-Za-z'_-]+$") and
      (ctx:get_property("finput_ja_hiragana") == inp or
       ctx:get_property("finput_ja_katakana") == inp) then
    return true
  end
  if inp:match("[a-z]") and inp:match("^[!-~]+$") then
    return true
  end
  return false
end

-- Keep the selected surface, including a model rerank, using the native
-- sentence's dictionary boundaries. Never index raw keys by UTF-8 offsets.
function M.sentence_plan(env, s, stock)
  local ctx = env.engine.context
  if not ctx:get_option("finput_rerank") or not stock or #s.units < 3 then return end
  local head = ctx:get_selected_candidate()
  if not head or head.start ~= 0 or head._end ~= #s.input or utf8.len(head.text) ~= #s.units then return end
  local corrected, has_override, correction = words.override_code(head)
  if has_override and not correction then return end
  local is_learned_match = head.type == "finput_word" or
      (type(head.type) == "string" and head.type:sub(1, 16) == "finput_initials:")
  if not correction and head.type ~= "sentence" and head.type ~= "phrase" and not is_learned_match then return end
  local source = s.units
  if correction and corrected then
    source, stock = M.pinyin_units(env, corrected)
    if not source or #source ~= #s.units or not stock then return end
  end
  local sentence = stock:to_sentence()
  local phrase = not sentence and stock:to_phrase()
  if not sentence and not phrase then return end
  env.reader = env.reader or Memory(env.engine, env.engine.schema, "finput_base")
  local plan, first, mixed, abbreviated_start = {}, 1, false, false
  local function add(a, b)
    local part = {last = b, text = M.slice(head.text, a, b)}
    if correction then part.code = doc.raw({units = source}, a, b) end
    plan[a] = part
  end
  for _, word in ipairs(sentence and sentence.entrys or {phrase.entry}) do
    local readings = env.reader:decode(word.code)
    local last = first + #readings - 1
    if #readings ~= utf8.len(word.text) or last > #source or last < first then return end
    local abbreviated = false
    for j, reading in ipairs(readings) do
      local label = source[first + j - 1].label
      if reading ~= label then
        if reading:sub(1, #label) ~= label then return end
        abbreviated, mixed = true, true
      end
    end
    local function attested(a, b)
      local code = table.concat(readings, "", a, b)
      local syllables = table.concat(readings, " ", a, b)
      local entries = require("finput_zh_index").find_exact(code, syllables, 16)
      local text = words.to_simplified(words.opencc_t2s(), M.slice(head.text, first + a - 1, first + b - 1))
      for i = 2, #(entries or {}), 2 do if entries[i] == text then return true end end
    end
    local cut, n = nil, #readings
    if (abbreviated or correction) and n <= 8 then
      for j = 2, n - 2 do
        if (not cut or math.abs(n - 2 * j) < math.abs(n - 2 * cut)) and
            attested(1, j) and attested(j + 1, n) then cut = j end
      end
      if phrase and n == 3 then
        if attested(1, 2) then cut = 2 elseif attested(2, 3) then cut = 1 end
      end
    end
    if cut then
      add(first, first + cut - 1)
      add(first + cut, last)
    else
      add(first, last)
    end
    if first == 1 then abbreviated_start = abbreviated end
    first = last + 1
  end
  if first ~= #source + 1 or not plan[1] or plan[1].last == #source then return end
  local p = plan[1]
  if mixed and not correction and not abbreviated_start and p.last >= 2 and p.last <= 4 and
      ctx:get_option("finput_zh_correction") and head.type == "sentence" and
      ctx.composition:back().selected_index == 0 then
    local tail = M.slice(head.text, p.last + 1, math.min(#source, p.last + 4))
    local fix = require("finput_zh_correction").opening(ctx, {table.unpack(source, 1, p.last)}, p.text, tail)
    if fix then p.text, p.code = fix.text, fix.code end
  end
  return plan, mixed or correction
end

function M.best_piece_text(env, s, first, last)
  local code = doc.raw(s, first, last)
  if code == "" then return doc.reading_joined(s, first, last, env.japanese) end
  if env.japanese then
    local dict_code = ja.dictionary_code(code) or code
    local stream = M.dictionary(env, dict_code)
    if stream then
      for c in stream:iter() do
        if c._end == #dict_code then return c.text end
        break
      end
    end
    local labels = {}
    for i = first, last do labels[#labels + 1] = s.units[i].label end
    return table.concat(labels)
  end
  local part = s.plan and s.plan[first]
  if part and part.last == last and part.text then return part.text end
  local picked
  words.lookup(env.engine.schema, code, function(text)
    if not picked then picked = text end
  end, nil, nil, env.engine.context:get_property("finput_application"))
  if picked then return picked end
  local stream = M.dictionary(env, code)
  if stream then
    for c in stream:iter() do
      if c._end == #code then return c.text end
      break
    end
  end
  local labels = {}
  for i = first, last do labels[#labels + 1] = s.units[i].label end
  return table.concat(labels)
end

function M.next_span_end(s, env, start, stop_limit, split_whole)
  local limit = stop_limit or #s.units
  if start >= limit then return start end
  local part = s.plan and s.plan[start]
  if part and part.last <= limit then return part.last end
  if split_whole and start == 1 and limit == #s.units then limit = limit - 1 end
  for i = math.min(start + 5, limit), start + 1, -1 do
    local code = doc.raw(s, start, i)
    if env.japanese then code = ja.dictionary_code(code) end
    local stream = code and M.dictionary(env, code)
    if stream then
      for c in stream:iter() do
        if c._end == #code and c.type ~= "sentence" then return i end
        break
      end
    end
  end
  return start
end

-- Decode a contiguous editable unit interval [a..b] into Clause Studio entries.
function M.decode_editable_run(env, s, a, b, split_whole)
  local out = {}
  if a > b then return out end
  if env.japanese then
    local nat = get_ja_native()
    local kana_parts, kana_end_to_unit, kpos = {}, {}, 0
    local pure_kana = true
    for i = a, b do
      local lbl = s.units[i].label
      local len = utf8.len(lbl)
      if not len or len == 0 or lbl:find("[ -~]") then pure_kana = false; break end
      kana_parts[#kana_parts + 1] = lbl
      kpos = kpos + len
      kana_end_to_unit[kpos] = i
    end
    local kana = pure_kana and table.concat(kana_parts) or nil
    if nat and kana and #kana > 0 and #kana <= 3 * 64 and (#kana % 3 == 0) then
      local _, _, _, spans = nat.sentence_spans(kana)
      if spans and #spans > 0 then
        local whole_single = (#spans == 1 and split_whole and a == 1 and b == #s.units and b > a)
        if not whole_single then
          local mapped, ok = {}, true
          local cur_u = a
          for _, sp in ipairs(spans) do
            local end_u = kana_end_to_unit[sp.finish]
            if not end_u or end_u < cur_u then ok = false; break end
            mapped[#mapped + 1] = {
              first = cur_u, last = end_u,
              text = sp.text or "",
              dependent = sp.dependent == true,
            }
            cur_u = end_u + 1
          end
          if ok and cur_u == b + 1 then
            local merge_bunsetsu = (b - a + 1) >= 7 and #mapped >= 3
            for _, m in ipairs(mapped) do
              local prev = out[#out]
              if merge_bunsetsu and prev and m.dependent and
                  (m.last - prev.first + 1) <= 7 then
                prev.last = m.last
                prev.text = prev.text .. m.text
              else
                out[#out + 1] = doc.new_clause({
                  first = m.first, last = m.last,
                  text = m.text ~= "" and m.text or M.best_piece_text(env, s, m.first, m.last),
                })
              end
            end
            return out
          end
        end
      end
    end
  end

  local pos = a
  while pos <= b do
    local part = not env.japanese and s.plan and s.plan[pos]
    local last, text, code
    if part and part.last <= b then
      last, text, code = part.last, part.text, part.code
    else
      last = M.next_span_end(s, env, pos, b, split_whole and pos == a)
      text = M.best_piece_text(env, s, pos, last)
    end
    out[#out + 1] = doc.new_clause({
      first = pos, last = last,
      text = text,
      code = code,
    })
    pos = last + 1
  end
  return out
end

-- Build clauses across [a..b], preserving literal/punctuation tokens as their own items.
function M.build_range_clauses(env, s, a, b, split_whole)
  local clauses = {}
  local i = a
  while i <= b do
    local u = s.units[i]
    if u.literal or u.punct then
      clauses[#clauses + 1] = doc.new_clause({
        first = i, last = i,
        text = u.label,
        literal = u.literal == true,
        punct = u.punct == true,
      })
      i = i + 1
    else
      local j = i
      while j < b and not s.units[j + 1].literal and not s.units[j + 1].punct do
        j = j + 1
      end
      local run = M.decode_editable_run(env, s, i, j, split_whole and i == 1 and j == #s.units)
      for _, c in ipairs(run) do clauses[#clauses + 1] = c end
      i = j + 1
    end
  end
  return clauses
end

-- Mark up to 3 multi-unit clauses that have close homophone ambiguity so the
-- user's eye can jump straight to potential errors on long sentences.
function M.mark_uncertain(env, s)
  if #s.clauses < 3 then return end
  local marked = 0
  for _, c in ipairs(s.clauses) do
    c.uncertain = false
    if marked < 3 and not doc.is_locked(c) and not c.literal and not c.punct and (c.last - c.first + 1) >= 2 then
      local code = doc.raw(s, c.first, c.last)
      if env.japanese then
        local dc = ja.dictionary_code(code)
        local stream = dc and M.dictionary(env, dc)
        if stream then
          local seen, kanji_count = {}, 0
          for cand in stream:iter() do
            if cand._end < #dc then break end
            if cand._end == #dc and not seen[cand.text] and M.has_kanji(cand.text) then
              seen[cand.text] = true
              kanji_count = kanji_count + 1
              if kanji_count >= 2 then
                c.uncertain = true
                marked = marked + 1
                break
              end
            end
          end
        end
      else
        local stream = M.dictionary(env, code)
        if stream then
          local seen, count = {}, 0
          for cand in stream:iter() do
            if cand._end < #code then break end
            if cand._end == #code and cand.type ~= "sentence" and not seen[cand.text] then
              seen[cand.text] = true
              count = count + 1
              if count >= 2 then
                c.uncertain = true
                marked = marked + 1
                break
              end
            end
          end
        end
      end
    end
  end
end

-- Align the candidate surface the user highlighted BEFORE pressing Tab onto
-- the pre-segmented clauses so entering Clause Studio never mutates #1 or #2+.
function M.apply_selected_surface(env, s, selected_text, explicit_choice)
  if not selected_text or selected_text == "" or #s.clauses == 0 then return end
  local target_status = explicit_choice and doc.STATUS.CHOSEN or doc.STATUS.SURFACE
  if not env.japanese then
    local unit_starts, total_chars = {}, 0
    for i, u in ipairs(s.units) do
      unit_starts[i] = total_chars + 1
      total_chars = total_chars + ((u.literal or u.punct) and (utf8.len(u.label) or #u.label) or 1)
    end
    if utf8.len(selected_text) == total_chars then
      for _, cl in ipairs(s.clauses) do
        if not cl.punct and not (cl.code and not explicit_choice) then
          local c_start = unit_starts[cl.first]
          local last_u = s.units[cl.last]
          local last_len = (last_u.literal or last_u.punct) and (utf8.len(last_u.label) or #last_u.label) or 1
          local c_end = unit_starts[cl.last] + last_len - 1
          local piece = M.slice(selected_text, c_start, c_end)
          if piece ~= "" then
            cl.text = piece
            cl.status = target_status
          end
        end
      end
    end
    return
  end

  local current_full = {}
  for i, cl in ipairs(s.clauses) do current_full[i] = cl.text end
  if table.concat(current_full) == selected_text then
    for _, cl in ipairs(s.clauses) do
      if not cl.punct then cl.status = target_status end
    end
    return
  end

  local n = #s.clauses
  local lo, hi = 1, n
  local s_start, s_end = 1, #selected_text
  while lo <= hi do
    local t = s.clauses[lo].text
    if t ~= "" and selected_text:sub(s_start, s_start + #t - 1) == t then
      s_start = s_start + #t
      lo = lo + 1
    else
      break
    end
  end
  while hi >= lo do
    local t = s.clauses[hi].text
    if t ~= "" and s_end - #t + 1 >= s_start and
        selected_text:sub(s_end - #t + 1, s_end) == t then
      s_end = s_end - #t
      hi = hi - 1
    else
      break
    end
  end
  local function mark_matched_edges()
    for idx = 1, lo - 1 do
      if not s.clauses[idx].punct then s.clauses[idx].status = target_status end
    end
    for idx = hi + 1, n do
      if not s.clauses[idx].punct then s.clauses[idx].status = target_status end
    end
  end
  if lo > hi or s_start > s_end then
    mark_matched_edges()
    return
  end
  local rem = selected_text:sub(s_start, s_end)
  if lo == hi then
    mark_matched_edges()
    s.clauses[lo].text = rem
    s.clauses[lo].status = doc.STATUS.CHOSEN
    return
  end

  if hi - lo + 1 > 6 then return end
  local options = {}
  for idx = lo, hi do
    local cl = s.clauses[idx]
    local forms, seen = {}, {}
    local function add(f)
      if f and f ~= "" and not seen[f] then seen[f] = true; forms[#forms + 1] = f end
    end
    add(cl.text)
    local code = doc.raw(s, cl.first, cl.last)
    if cl.literal and not cl.punct then
      add(code)
      if code:match("^%d+$") then
        add(digits.fullwidth(code))
        local grouped = digits.with_commas(code)
        if grouped then
          add(digits.fullwidth(grouped))
          add(grouped)
        end
        add(digits.circled(code))
        add(digits.kanji(code))
        add(digits.daiji(code))
        add(digits.each(code))
      else
        local canon = lexicon.lookup(code:lower())
        if canon then add(canon) end
        add(code:lower())
        add(code:upper())
        add(M.to_fullwidth_ascii(code))
        if #code >= 2 then
          add(code:sub(1, 1):upper() .. code:sub(2):lower())
        end
        add(M.to_fullwidth_ascii(code:lower()))
      end
    else
      local labels = {}
      for u = cl.first, cl.last do labels[#labels + 1] = s.units[u].label end
      local hira = M.to_hiragana(table.concat(labels))
      add(hira)
      add(ja.katakana(hira))
      add(code)
      local dc = ja.dictionary_code(code)
      local stream = dc and M.dictionary(env, dc)
      if stream then
        local count = 0
        for cand in stream:iter() do
          if cand._end < #dc then break end
          if cand._end == #dc then
            add(cand.text)
            count = count + 1
            if count >= 40 then break end
          end
        end
      end
    end
    options[idx] = forms
  end
  local chosen = {}
  local function dfs(idx, pos)
    if idx > hi then return pos == #rem + 1 end
    for _, form in ipairs(options[idx]) do
      if rem:sub(pos, pos + #form - 1) == form then
        chosen[idx] = form
        if dfs(idx + 1, pos + #form) then return true end
      end
    end
    return false
  end
  if dfs(lo, 1) then
    mark_matched_edges()
    for idx = lo, hi do
      local changed = chosen[idx] ~= s.clauses[idx].text
      s.clauses[idx].text = chosen[idx]
      s.clauses[idx].status = (changed or explicit_choice) and doc.STATUS.CHOSEN or doc.STATUS.SURFACE
    end
  end
end

return M
