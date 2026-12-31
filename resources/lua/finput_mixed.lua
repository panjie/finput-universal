-- Language-agnostic mixed English + native segmentation, cross-segment phrase
-- recall, and candidate form combination shared by Chinese and Japanese.
local lexicon = require("finput_en_lexicon")
local M = {}

function M.combine_forms(parts, limit)
  local results, seen, best = {}, {}, {}
  local fallbacks = {}
  local function add(fallback)
    local text = table.concat(best)
    if text == "" or seen[text] then return end
    seen[text] = true
    if fallback then fallbacks[text] = true end
    results[#results + 1] = text
  end
  for i, forms in ipairs(parts) do best[i] = forms[1] end
  add()
  -- Offer alternatives one span at a time, starting near the caret.
  for i = #parts, 1, -1 do
    for j = 2, math.min(#parts[i], parts[i].paired and limit or 4) do
      if #results >= limit then return results, seen, fallbacks end
      best[i] = parts[i][j]
      add(parts[i].fallback == j)
    end
    best[i] = parts[i][1]
  end
  return results, seen, fallbacks
end

-- Symmetric DP segmenter for lowercase runs without case boundaries.
-- Finds a complete path through native spans (supplied by lower_spec) and full
-- lexicon English words, preferring the fewest English tokens; on a tie prefers
-- the longer (more specific) dictionary word.
--
-- lower_spec = {
--   is_native_span = function(s, at_end) -> boolean,
--   reachable_native = function(s, start, at_end) -> { [pos] = true },
--   pattern = "^[a-z']+$", -- optional
-- }
function M.segment_lowercase(input, kind, lower_spec, at_end, allow_pure_en)
  if not input or not lower_spec then return nil end
  local n = #input
  local pattern = lower_spec.pattern or "^[a-z']+$"
  if n < 2 or n > 128 or not input:match(pattern) then return nil end
  if lower_spec.is_native_span(input, false) then return nil end
  -- If the run is only a valid native span because of an unfinished trailing
  -- prefix (e.g. "helinux" -> "he li nu" + "x"), still allow a complete English
  -- word to explain the ending, but do not allow another trailing prefix to
  -- sneak an English word into an unfinished native sentence (e.g. "...name...h").
  local effective_at_end = at_end and not lower_spec.is_native_span(input, true)

  local INF = 1e9
  local dp, back = {[0] = 0}, {}
  local function relax(from, to, cost, seg_kind, display)
    local value = dp[from] + cost
    if value < (dp[to] or INF) then
      dp[to] = value
      back[to] = {from = from, kind = seg_kind, display = display}
    end
  end

  for i = 0, n - 1 do
    if dp[i] then
      local reachable = lower_spec.reachable_native(input, i, effective_at_end)
      if reachable then
        for pos in pairs(reachable) do
          if pos > i then relax(i, pos, 0, kind, nil) end
        end
      end
      if input:sub(i + 1, i + 1):match("[a-z]") then
        for j = i + 3, math.min(n, i + 32) do
          if not input:sub(j, j):match("[a-z]") then break end
          local word = input:sub(i + 1, j)
          local display = lexicon.lookup(word)
          -- Fewest foreign tokens first; when token counts tie, prefer the
          -- longer (more specific) dictionary word over a shorter prefix that
          -- leaves readable but unintended native syllables behind.
          if display then relax(i, j, 1000 - #word, "en", display) end
        end
      end
    end
  end
  if not dp[n] then return nil end

  local path, cur = {}, n
  while cur > 0 do
    local edge = back[cur]
    if not edge then return nil end
    path[#path + 1] = {from = edge.from, to = cur, kind = edge.kind, display = edge.display}
    cur = edge.from
  end
  local segments, has_native, has_en = {}, false, false
  for k = #path, 1, -1 do
    local edge = path[k]
    local raw = input:sub(edge.from + 1, edge.to)
    if edge.kind == "en" then
      has_en = true
      segments[#segments + 1] = {kind = "en", raw = raw, display = edge.display, explicit = false}
    else
      has_native = true
      local last = segments[#segments]
      if last and last.kind == kind then
        last.raw = last.raw .. raw
      else
        segments[#segments + 1] = {kind = kind, raw = raw}
      end
    end
  end
  if not has_en or (not allow_pure_en and not has_native) then return nil end
  return segments
end

local function starts_with_native_mixed(run, at_end, spec)
  if not spec.lowercase then return false end
  local sub = M.segment_lowercase(run, spec.kind, spec.lowercase, at_end, false)
  return sub ~= nil and sub[1] and sub[1].kind == spec.kind
end

local function valid_after_english(input, next_pos, spec)
  if next_pos > #input then return true end
  local c = input:sub(next_pos, next_pos)
  if c:match("[A-Z0-9_-]") then return true end
  local boundary = input:find("[A-Z0-9]", next_pos) or (#input + 1)
  local run = input:sub(next_pos, boundary - 1)
  if run == "" then return true end
  local at_end = boundary > #input
  if spec.analyze(run, at_end).last_invalid_end == 0 then return true end
  return starts_with_native_mixed(run, at_end, spec)
end

local function match_known_english(input, pos, exact_only, spec)
  local max_end = math.min(#input, pos + 31)
  for k = max_end, pos + 2, -1 do
    local cand = input:sub(pos, k)
    if cand:match("^[A-Za-z]+$") and cand:find("[A-Z]") and cand:find("[a-z]") then
      local canon = lexicon.lookup(cand:lower())
      if canon and (cand == canon or (not exact_only and cand:match("^[A-Z][a-z]+$"))) then
        -- Keep version digits glued to known product names (e.g. Windows11de, iPhone16wo).
        local finish = k
        local num_s, num_e = input:find("^[0-9]+", k + 1)
        if num_s then finish = num_e end
        if valid_after_english(input, finish + 1, spec) then
          return finish
        end
      end
    end
  end
  return nil
end

function M.segment(input, spec)
  if not input or #input < 2 or #input > 128 or not input:find("[A-Z]") then return nil end
  if not input:match("^[A-Za-z0-9'_-]+$") then return nil end
  local analyze = spec.analyze
  local native_kind = spec.kind
  local segments = {}
  local function push(kind, raw)
    if raw == "" then return end
    local last = segments[#segments]
    if last and last.kind == kind then
      last.raw = last.raw .. raw
    elseif kind == "en" then
      segments[#segments + 1] = {kind = kind, raw = raw, explicit = true}
    else
      segments[#segments + 1] = {kind = kind, raw = raw}
    end
  end
  local pos = 1
  while pos <= #input do
    local ch = input:sub(pos, pos)
    if not ch:match("[A-Z]") then
      local u = input:find("[A-Z]", pos) or (#input + 1)
      -- Detect known camelCase brands starting with lowercase (e.g. iPhone, macOS).
      local brand_start, brand_end
      if u <= #input then
        for s = math.max(pos, u - 6), u - 1 do
          if input:sub(s, u - 1):match("^[a-z]+$") then
            local finish = match_known_english(input, s, true, spec)
            if finish and spec.valid_before_brand(input:sub(pos, s - 1)) then
              brand_start, brand_end = s, finish
              break
            end
          end
        end
      end
      if brand_start then
        if brand_start > pos then push(native_kind, input:sub(pos, brand_start - 1)) end
        push("en", input:sub(brand_start, brand_end))
        pos = brand_end + 1
      else
        local chunk = input:sub(pos, u - 1)
        local prefix_start
        if u <= #input and chunk ~= "" then
          local chunk_info = analyze(chunk, false)
          if chunk_info.last_invalid_end > 0 then
            -- Detect unknown camelCase prefixes (e.g. iPod, xAI, vLLM) only when
            -- the trailing lowercase bytes themselves contain the invalid span, so
            -- earlier digits (e.g. 1gatsuhiraharasangaF) do not swallow valid kana/pinyin.
            for s = u - 1, math.max(pos, u - 3), -1 do
              if (s - pos + 1) <= chunk_info.last_invalid_end and
                  input:sub(s, u - 1):match("^[a-z]+$") and
                  spec.valid_before_brand(input:sub(pos, s - 1)) then
                prefix_start = s
                break
              end
            end
          end
        end
        if prefix_start then
          if prefix_start > pos then push(native_kind, input:sub(pos, prefix_start - 1)) end
          push("en", input:sub(prefix_start, u - 1))
        elseif spec.digits and u <= #input then
          -- Attach digits immediately preceding uppercase to the English token (e.g. 3D, 5G, 4K).
          local num_s = chunk:find("[0-9]+$")
          if num_s then
            if num_s > 1 then push(native_kind, chunk:sub(1, num_s - 1)) end
            push("en", chunk:sub(num_s))
          else
            push(native_kind, chunk)
          end
        else
          push(native_kind, chunk)
        end
        pos = u
      end
    else
      local known_end = match_known_english(input, pos, false, spec)
      if known_end then
        push("en", input:sub(pos, known_end))
        pos = known_end + 1
      else
        -- Consume maximal uppercase/alphanumeric code run (e.g. FNST, AI, GPT-4, USB-C, F).
        local head_end = pos
        while head_end < #input do
          local nxt = input:sub(head_end + 1, head_end + 1)
          if nxt:match("[A-Z0-9]") then
            head_end = head_end + 1
          elseif (nxt == "-" or nxt == "_") and head_end + 2 <= #input and
              input:sub(head_end + 2, head_end + 2):match("[A-Z0-9]") then
            head_end = head_end + 2
          else
            break
          end
        end
        local head = input:sub(pos, head_end)
        local tail_start = head_end + 1
        local next_upper = input:find("[A-Z]", tail_start) or (#input + 1)
        local lower_end = next_upper - 1
        if spec.digits and next_upper <= #input and lower_end >= tail_start then
          -- Leave trailing digits before a following uppercase for the next token (e.g. 3D).
          local ds = input:sub(tail_start, lower_end):find("[0-9]+$")
          if ds then lower_end = tail_start + ds - 2 end
        end
        local lower_run = input:sub(tail_start, lower_end)
        if spec.digits then
          local digit_pos = lower_run:find("%d")
          if digit_pos then
            -- A number can follow native text after an acronym (AI + に + 1月).
            local before_digit = lower_run:sub(1, digit_pos - 1)
            if analyze(before_digit, false).last_invalid_end == 0 then
              lower_run = before_digit
              lower_end = tail_start + #lower_run - 1
            end
          end
        end
        local at_end = lower_end == #input
        if lower_run == "" then
          push("en", head)
          pos = tail_start
        elseif #head >= 2 or (segments[#segments] and segments[#segments].kind == "en") then
          local info = analyze(lower_run, at_end)
          if info.last_invalid_end > 0 and not starts_with_native_mixed(lower_run, at_end, spec) then
            push("en", head .. lower_run:sub(1, info.last_invalid_end))
            pos = tail_start + info.last_invalid_end
          elseif info.last_invalid_end == 0 and not info.has_syllable and not info.pending_n and info.has_trailing_prefix then
            -- Bare unfinished consonant after an acronym (e.g. APIs, PDFs, USBc): keep attached.
            push("en", head .. lower_run)
            pos = lower_end + 1
          else
            push("en", head)
            pos = tail_start
          end
        else
          local info = analyze(lower_run, at_end)
          local take = spec.split_single_upper(head, lower_run, pos == 1 and at_end, at_end, info)
          if take > 0 then
            push("en", head .. lower_run:sub(1, take))
            pos = tail_start + take
          else
            push("en", head)
            pos = tail_start
          end
        end
      end
    end
  end
  local has_native, has_en = false, false
  for _, seg in ipairs(segments) do
    if seg.kind == native_kind then has_native = true
    elseif seg.kind == "en" then has_en = true end
  end
  if not (has_native and has_en) then return nil end
  return segments
end

-- Two-stage unified segmentation shared by Chinese and Japanese:
-- Stage 1 splits explicit uppercase/camelCase/acronym spans;
-- Stage 2 refines any remaining non-native lowercase spans with lexicon words
-- when spec.lowercase is provided, enabling same-sentence mixed casing
-- (e.g. woshiWindowshedockeryonghu, woshiAIhegithubyonghu).
function M.segment_two_stage(input, spec)
  local stage1 = M.segment(input, spec)
  if not stage1 then
    if spec.lowercase then
      return M.segment_lowercase(input, spec.kind, spec.lowercase, true, false)
    end
    return nil
  end
  if not spec.lowercase then return stage1 end
  local out, changed = {}, false
  for idx, seg in ipairs(stage1) do
    if seg.kind == spec.kind then
      local sub = M.segment_lowercase(seg.raw, spec.kind, spec.lowercase, idx == #stage1, true)
      if sub then
        changed = true
        for _, piece in ipairs(sub) do out[#out + 1] = piece end
      else
        out[#out + 1] = seg
      end
    else
      out[#out + 1] = seg
    end
  end
  if not changed then return stage1 end
  local has_native, has_en = false, false
  for _, seg in ipairs(out) do
    if seg.kind == spec.kind then has_native = true
    elseif seg.kind == "en" then has_en = true end
  end
  return (has_native and has_en) and out or stage1
end

function M.has_implicit_en(segments)
  if not segments then return false end
  for _, seg in ipairs(segments) do
    if seg.kind == "en" and not seg.explicit then return true end
  end
  return false
end

function M.resolve_spans(segments, native_kind, lookup_fn, split_fn)
  if not segments or #segments < 2 then return nil end
  local function run(explicit_only, allow_subsplit)
    local work = {}
    for i, seg in ipairs(segments) do
      work[i] = {kind = seg.kind, raw = seg.raw, display = seg.display, explicit = seg.explicit}
    end
    local function span_has_both(a, b)
      local has_en, has_native = false, false
      for k = a, b do
        if work[k].kind == "en" then has_en = true
        elseif work[k].kind == native_kind then has_native = true end
        if has_en and has_native then return true end
      end
      return false
    end
    local function concat_raw(a, b)
      if a > b then return "" end
      local parts = {}
      for k = a, b do parts[#parts + 1] = work[k].raw end
      return table.concat(parts)
    end
    local resolved, matched_any, pos = {}, false, 1
    while pos <= #work do
      local hit = false
      -- A. Full start of work[pos].
      for j = #work, pos + 1, -1 do
        if span_has_both(pos, j) then
          local mid_raw = concat_raw(pos, j - 1)
          local tail = work[j]
          if not (not matched_any and pos == 1 and j == #work) then
            local cand_raw = mid_raw .. tail.raw
            if #cand_raw <= 80 then
              local forms = lookup_fn(cand_raw, explicit_only)
              if forms and #forms > 0 then
                resolved[#resolved + 1] = {kind = "matched", raw = cand_raw, forms = forms}
                matched_any = true
                pos = j + 1
                hit = true
                break
              end
            end
          end
          if allow_subsplit and tail.kind == native_kind and split_fn then
            local splits = split_fn(tail.raw, j == #work)
            for k = #splits, 1, -1 do
              local sp = splits[k]
              if sp.left_units >= 2 then
                local cand_raw = mid_raw .. sp.left
                if #cand_raw <= 80 then
                  local forms = lookup_fn(cand_raw, true)
                  if forms and #forms > 0 then
                    resolved[#resolved + 1] = {kind = "matched", raw = cand_raw, forms = forms}
                    work[j] = {kind = native_kind, raw = sp.right}
                    matched_any = true
                    pos = j
                    hit = true
                    break
                  end
                end
              end
            end
            if hit then break end
          end
        end
      end
      -- B. Leading sub-segment split of work[pos].
      if not hit and allow_subsplit and work[pos].kind == native_kind and pos < #work and split_fn then
        local left_splits = split_fn(work[pos].raw, false)
        if #left_splits > 0 then
          for j = #work, pos + 1, -1 do
            if span_has_both(pos, j) then
              local between_raw = concat_raw(pos + 1, j - 1)
              local tail = work[j]
              for _, ls in ipairs(left_splits) do
                if ls.right_units >= 2 then
                  local cand_raw = ls.right .. between_raw .. tail.raw
                  if #cand_raw <= 80 then
                    local forms = lookup_fn(cand_raw, true)
                    if forms and #forms > 0 then
                      resolved[#resolved + 1] = {kind = native_kind, raw = ls.left}
                      resolved[#resolved + 1] = {kind = "matched", raw = cand_raw, forms = forms}
                      matched_any = true
                      pos = j + 1
                      hit = true
                      break
                    end
                  end
                end
              end
              if hit then break end
              if tail.kind == native_kind then
                local right_splits = split_fn(tail.raw, j == #work)
                if #left_splits * #right_splits <= 64 then
                  for _, ls in ipairs(left_splits) do
                    if ls.right_units >= 2 then
                      for k = #right_splits, 1, -1 do
                        local rs = right_splits[k]
                        if rs.left_units >= 2 then
                          local cand_raw = ls.right .. between_raw .. rs.left
                          if #cand_raw <= 80 then
                            local forms = lookup_fn(cand_raw, true)
                            if forms and #forms > 0 then
                              resolved[#resolved + 1] = {kind = native_kind, raw = ls.left}
                              resolved[#resolved + 1] = {kind = "matched", raw = cand_raw, forms = forms}
                              work[j] = {kind = native_kind, raw = rs.right}
                              matched_any = true
                              pos = j
                              hit = true
                              break
                            end
                          end
                        end
                      end
                      if hit then break end
                    end
                  end
                  if hit then break end
                end
              end
            end
          end
        end
      end
      -- C. No match at pos.
      if not hit then
        resolved[#resolved + 1] = work[pos]
        pos = pos + 1
      end
    end
    return matched_any and resolved or nil
  end
  return run(true, true) or run(false, false)
end

function M.merge_with_fallback(matched_results, fallback_results, limit)
  local merged, seen = {}, {}
  local function push(text)
    if text and text ~= "" and not seen[text] and #merged < limit then
      seen[text] = true
      merged[#merged + 1] = text
    end
  end
  local cap = math.min(4, limit)
  for _, text in ipairs(matched_results) do
    push(text)
    if #merged >= cap then break end
  end
  for _, text in ipairs(fallback_results) do
    push(text)
    if #merged >= limit then return merged, seen end
  end
  for _, text in ipairs(matched_results) do
    push(text)
    if #merged >= limit then break end
  end
  return merged, seen
end

return M
