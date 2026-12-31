-- Sentence decisions use plain tables, independent of Rime and candidate construction.
local M = {homophone_gap = 1.0, cross_boundary_margin = 0.15}

-- Compare the whole-sentence lead, not the average per syllable. Ask for
-- stronger evidence if the alternative sacrifices dictionary word frequency
-- or splits a dictionary word.
local function protect_original(winner, original, first_score, m)
  local deficit = original.dict_logq - winner.dict_logq
  if m < 5 then return false end
  -- A last-word substitution has no following words to corroborate it.
  -- Preserve the dictionary sentence when both priors are nearly tied.
  if math.abs(deficit) <= 0.5 and winner.words == original.words and
      utf8.len(winner.text) == m and utf8.len(original.text) == m and
      winner.text:sub(1, utf8.offset(winner.text, m - 1) - 1) ==
      original.text:sub(1, utf8.offset(original.text, m - 1) - 1) and
      (winner.combined - first_score) * m <= 1 then return true end
  if deficit < 0 then return false end
  -- Relax the prior only for one internal dictionary word. The intact
  -- words on either side provide context, including at least two trailing
  -- characters. Do not extend this exception to isolated homophones.
  if winner.same_boundary and winner.words == original.words and deficit <= 2 then
    local changed
    for i, part in ipairs(original.parts) do
      local start = utf8.offset(winner.text, part.start)
      local stop = utf8.offset(winner.text, part.finish + 1)
      if not start or not stop then
        changed = false
        break
      end
      if winner.text:sub(start, stop - 1) ~= part.text then
        if changed or i == 1 or i == original.words or part.start == part.finish or
            part.start < 3 or m - part.finish < 2 then
          changed = false
          break
        end
        changed = true
      end
    end
    if changed then return (winner.combined - first_score) * m <= 0.15 end
  end
  local margin = 0.35 + math.min(1.5, math.max(0, deficit - 1) * 0.3)
  if winner.words > original.words then margin = margin + 2.5 end
  return (winner.combined - first_score) * m <= margin
end

-- Eligibility controls which paths may enter the ranked list, not who wins.
function M.eligible(base, item, standalone)
  local first_info, first_combined, m = base.info, base.score, base.size
  local has_context, contextual_phrase = base.context, base.phrase
  local function standalone_split_ok(item)
    local neutral = standalone(item)
    return neutral and neutral[2] and (neutral[1] - neutral[2]) > 0.35 and
        (neutral[1] - neutral[2]) * m > 1.8
  end
  local function complete_single_tail(item, gain)
    return (item.end_score or -1e9) >= -4.0 and gain > 0.50 and gain * m > 3.0 and
        (not has_context or standalone_split_ok(item))
  end
  local admit = false
  local gain = item.combined - first_combined
  local normal_tail = item.tail_len >= 2 or first_info.tail_len == 1
  if item.same_boundary then
    admit = (first_info.best_dict_logq - item.dict_logq) <= M.homophone_gap or gain > 0
  elseif contextual_phrase then
    admit = gain > 0.35
  elseif item.words <= first_info.words then
    admit = gain > M.cross_boundary_margin and
        (normal_tail or complete_single_tail(item, gain))
  elseif m >= 4 and item.words == first_info.words + 1 then
    -- Splitting a spurious dictionary match costs an extra word
    -- prior. Only override the stock path with strong evidence.
    if normal_tail then
      local strong_split = (m >= 5 and gain > 0.20 and gain * m > 1.8) or
          (gain > 0.50 and gain * m > 3.0)
      admit = strong_split and (not has_context or standalone_split_ok(item))
    else
      admit = complete_single_tail(item, gain)
    end
  end
  return admit
end

local function span(text, part)
  local a, b = utf8.offset(text, part.start), utf8.offset(text, part.finish + 1)
  if a and b then return text:sub(a, b - 1) end
end

-- Measure disagreement over the rewritten span, ignoring variants that
-- agree on the replacement but differ elsewhere in the sentence.
function M.features(base, item, decoded)
  local info, m = base.info, base.size
  local longest, margin = 0, nil
  for _, part in ipairs(info.parts) do
    local replacement = span(item.text, part)
    if replacement ~= part.text then
      local length = part.finish - part.start + 1
      longest = math.max(longest, length)
      if length >= 3 then
        for _, other in ipairs(decoded) do
          if other.text ~= info.text and span(other.text, part) ~= replacement then
            local gap = (item.combined - other.combined) * m
            margin = math.min(margin or gap, gap)
            break
          end
        end
      end
    end
  end
  return {
    gain = (item.combined - base.score) * m, lm_gain = (item.lm - base.lm) * m,
    dict_gain = item.dict_logq - info.dict_logq, extra_words = item.words - info.words,
    longest_change = longest, rival_gap = margin,
  }
end

function M.choose(base, text, item, decoded, generated)
  if text == base.info.text then return false, "baseline" end
  if not generated then return true, "stock" end
  if not item or not base.lm then return false, "missing_score" end
  local f = M.features(base, item, decoded)
  if f.gain <= 0 then return false, "baseline" end
  -- Splitting a long dictionary word needs a clear winner among competing
  -- readings. A large lead over the dictionary alone is insufficient.
  if f.extra_words > 0 and f.longest_change >= 3 and f.rival_gap and f.rival_gap < 1 then
    return false, "ambiguous_split", true
  end
  if not base.context and protect_original(item, base.info, base.score, base.size) then
    return false, "prior"
  end
  return true, "promote"
end

function M.contextual(winner, original, first_info, m, has_context, score_neutral)
  if not has_context then
    local gain = winner.combined - original.combined
    -- With unchanged word boundaries, extra fully typed words should
    -- not dilute the evidence for the abbreviated word.
    local same = winner.same_boundary and winner.words == first_info.words
    local confident = (same and gain * m > 0.75 and winner.dict_logq >= first_info.dict_logq - 1)
        or (gain * m > 1.0)
    if confident and
        (winner.tail_len >= 2 or original.tail_len == 1) and
        winner.words <= first_info.words + 1 then
      return true
    end
    return
  end

  local neutral = score_neutral({winner, original})
  if not neutral or not neutral[2] then return end
  local w_pmi = winner.lm - neutral[1]
  local o_pmi = original.lm - neutral[2]
  local ctx_shift_total = (w_pmi - o_pmi) * m
  -- Use a whole-sentence lead floor so longer intact prefixes/suffixes do not
  -- dilute a single contextual disambiguation, while still requiring extra
  -- evidence when the winner is weaker standalone.
  local lead_total = (winner.combined - original.combined) * m
  local standalone_deficit_total = 0.5 * math.max(0, (neutral[2] - neutral[1]) * m)
  local min_lead = math.min(M.cross_boundary_margin * m, 0.35)
  if lead_total <= min_lead + standalone_deficit_total then
    return
  end
  if winner.tail_len < 2 and original.tail_len > 1 and ctx_shift_total <= 1.2 then return end
  -- Require either strong contextual shift (> 1.2 nats) or, for abbreviated
  -- mixed-pinyin, an unambiguous standalone improvement over a Stage-1 blunder.
  local strong_ctx = ctx_shift_total > 1.2
  local strong_abbrev_fix = first_info.abbreviated and
      winner.combined > original.combined + 0.30 and
      neutral[1] > neutral[2] + 0.25 and
      winner.words <= first_info.words + 1 and
      (winner.tail_len >= 2 or original.tail_len == 1)
  if strong_ctx or strong_abbrev_fix then
    return true
  end
end

function M.resegmented(alt_winner, ref, alt_m, has_context, score_neutral)
  local wins = false
  if ref.combined then
    local base_lead = alt_winner.combined > ref.combined + 0.30 and
        alt_winner.lm > ref.lm
    if not has_context then
      wins = base_lead and (alt_winner.combined - ref.combined) * alt_m > 1.2
    elseif base_lead then
      local neutral = score_neutral({alt_winner, ref})
      if neutral and neutral[2] then
        local w_pmi = alt_winner.lm - neutral[1]
        local o_pmi = ref.lm - neutral[2]
        wins = neutral[1] > neutral[2] + 0.15 or
            ((w_pmi - o_pmi) * alt_m > 1.2 and neutral[1] >= neutral[2] - 0.15)
      end
    end
  else
    local lm_lead = alt_winner.lm > ref.lm + 0.50 and
        (alt_winner.lm - ref.lm) * alt_m > 2.0
    if not has_context then
      wins = lm_lead
    elseif lm_lead then
      local neutral = score_neutral({alt_winner, ref})
      wins = neutral and neutral[2] and neutral[1] > neutral[2] + 0.35
    end
  end
  return wins
end

-- Second-stage menu refinement for non-lattice sentence paths (mixed-pinyin,
-- typo, and nbest fallback). Only overturn rank 1 on a clear 8x448 lead.
function M.refine_menu(candidates, scores)
  if not candidates or not scores or #candidates < 2 or #scores ~= #candidates then
    return nil
  end
  local base = scores[1]
  local best_idx, best_lead = nil, 2.0
  for i = 2, #candidates do
    local lead = scores[i] - base
    if lead > best_lead then
      best_lead = lead
      best_idx = i
    end
  end
  return best_idx
end

return M
