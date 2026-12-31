-- Offline associations for a whole number-first composition, not for prose.
local digits = require("finput_digits")
local words = require("finput_words")
local option, tag = "finput_numeric", "finput_numeric"
local max_input = 96
local processor, segmentor, translator = {}, {}, {}

local function enabled(ctx)
  return ctx:get_option(option) and ctx:get_option("finput_associate") and
      not ctx:get_option("ascii_mode") and ctx:get_property("finput_segment_layout") == ""
end

local function numeric(input)
  return input:match("^[0-9][0-9.+*/%-]*$") ~= nil
end

local min_int, max_int = math.mininteger, math.maxinteger
local powers = {[0] = 1}
for i = 1, 18 do powers[i] = powers[i - 1] * 10 end

local function add(a, b)
  if b > 0 and a > max_int - b or b < 0 and a < min_int - b then return end
  return a + b
end

local function subtract(a, b)
  if b > 0 and a < min_int + b or b < 0 and a > max_int + b then return end
  return a - b
end

local function multiply(a, b)
  if b == 0 then return 0 end
  if a == min_int and b == -1 or a == -1 and b == min_int then return end
  -- Lua integer multiplication wraps. The quotient can recover a only if
  -- the product fit (the min_int / -1 wrap was handled above).
  local product = a * b
  if product // b == a then return product end
end

local function decimal(n, places)
  while places > 0 and n % 10 == 0 do
    n, places = n // 10, places - 1
  end
  return n, places
end

local function divide(a, b)
  local n, remainder = a // b, a % b
  for places = 0, 18 do
    if remainder == 0 then return n, places end
    local digits, next_n = multiply(remainder, 10), multiply(n, 10)
    if not digits or not next_n then return end
    n, remainder = add(next_n, digits // b), digits % b
    if not n then return end
  end
end

-- An exact value is a signed integer coefficient and a decimal scale;
-- nil scale denotes a binary float. Keep ordinary decimal arithmetic exact
-- when it fits, so e.g. 0.1+.2 doesn't need display rounding to show 0.3.
local function binary(op, a, p, b, q)
  if op == "/" and b == 0 then return end
  if p and q then
    if op == "*" then
      local n = multiply(a, b)
      if n and p + q <= 18 then return decimal(n, p + q) end
    else
      local places = math.max(p, q)
      local x = multiply(a, powers[places - p])
      local y = multiply(b, powers[places - q])
      if x and y then
        if op == "/" then
          if x == min_int and y == -1 then
            if p == 0 and q == 0 then return end
          else
            local n, scale = divide(x, y)
            if n then return n, scale end
            return x / y
          end
        else
          local n
          if op == "+" then n = add(x, y) else n = subtract(x, y) end
          if n then return decimal(n, places) end
        end
      end
    end
    if p == 0 and q == 0 then return end -- do not disguise integer overflow
  end
  if p then a = a / powers[p] end
  if q then b = b / powers[q] end
  if op == "+" then return a + b end
  if op == "-" then return a - b end
  if op == "*" then return a * b end
  return a / b
end

local function calculate(input)
  -- Restricted arithmetic parser. No Lua evaluation, identifiers,
  -- parentheses, scientific literals or implicit multiplication.
  local pos, has_operator = 1, false
  local function at() return input:sub(pos, pos) end
  local function operand()
    local sign = 1
    while at() == "+" or at() == "-" do
      if at() == "-" then sign = -sign end
      pos = pos + 1
    end
    local text = input:match("^%d*%.%d+", pos) or input:match("^%d+", pos)
    if not text then return end
    pos = pos + #text
    if sign == -1 then text = "-" .. text end
    local whole, fraction = text:match("^(%-?%d*)%.(%d+)$")
    if fraction then
      fraction = fraction:gsub("0+$", "")
      local digits = whole .. fraction
      local coefficient = tonumber((digits == "" or digits == "-") and "0" or digits)
      if math.type(coefficient) == "integer" and #fraction <= 18 then
        return coefficient, #fraction
      end
      return tonumber(text)
    end
    local value = tonumber(text)
    if math.type(value) == "integer" then return value, 0 end
  end
  local function product()
    local value, places = operand()
    while value and (at() == "*" or at() == "/") do
      local op = at()
      has_operator, pos = true, pos + 1
      local rhs, scale = operand()
      if not rhs then return end
      value, places = binary(op, value, places, rhs, scale)
    end
    return value, places
  end
  local function expression()
    local value, places = product()
    while value and (at() == "+" or at() == "-") do
      local op = at()
      has_operator, pos = true, pos + 1
      local rhs, scale = product()
      if not rhs then return end
      value, places = binary(op, value, places, rhs, scale)
    end
    return value, places
  end
  local value, places = expression()
  if not has_operator or pos <= #input or not value or value ~= value or
      value == math.huge or value == -math.huge then return end
  if places == 0 or value == 0 then return tostring(value == 0 and 0 or value) end
  if places then
    local sign = value < 0 and "-" or ""
    local digits = tostring(value):gsub("^-", "")
    digits = string.rep("0", math.max(0, places + 1 - #digits)) .. digits
    return sign .. digits:sub(1, -places - 1) .. "." .. digits:sub(-places)
  end
  for precision = 15, 17 do
    local text = string.format("%." .. precision .. "g", value)
    if tonumber(text) == value then return text end
  end
end

local weekdays_zh = { "日", "一", "二", "三", "四", "五", "六" }
local weekdays_ja = { "日", "月", "火", "水", "木", "金", "土" }
local month_days = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 }
local function weekday(year, month, day)
  if year < 1 or not month_days[month] or day < 1 then return end
  local leap = year % 4 == 0 and (year % 100 ~= 0 or year % 400 == 0)
  local function days(m) return month_days[m] + (m == 2 and leap and 1 or 0) end
  if day > days(month) then return end
  -- Proleptic Gregorian calendar: 0001-01-01 was a Monday. No time zone
  -- conversion, including on Windows where os.time has a limited year range.
  local y = year - 1
  local n = y * 365 + y // 4 - y // 100 + y // 400 + day
  for m = 1, month - 1 do n = n + days(m) end
  return n % 7 + 1
end

function processor.init(env)
  env.japanese = env.engine.schema.schema_id == "finput_ja"
  words.paging.init(env)
end

function processor.func(key, env)
  local ctx = env.engine.context
  if key:release() or key:alt() or key:super() or key:caps() or not enabled(ctx) then return 2 end
  local input = ctx.input
  if input ~= "" and not numeric(input) then return 2 end
  local symbol = key.keycode
  local char = symbol >= 32 and symbol <= 126 and string.char(symbol) or ""
  if not key:ctrl() then
    if (input == "" and char:match("^%d$")) or
        (input ~= "" and char:match("^[0-9.+*/%-]$")) then
      if #input < max_input then return ctx:push_input(char) and 1 or 2 end
      -- Leave the size limit without dropping the new key.
      ctx:commit()
      if char:match("^%d$") then return ctx:push_input(char) and 1 or 2 end
      return 2
    end
  end
  if input == "" then return 2 end
  if env.japanese and input:match("^%d+$") and not key:ctrl() and
      char:match("%p") and not char:match("^[.+*/%-]$") and
      ctx:get_option("finput_direct_symbols") then
    ctx:commit()
    return 2
  end
  local seg = ctx.composition:back()
  -- Japanese plain integers still use the standard digit candidates and can
  -- become ordinary kana compounds (e.g. 2024nen).
  if not seg or not seg:has_tag(tag) then return 2 end
  local code = key:repr()
  if code == "Escape" then
    ctx:clear()
    return 1
  elseif code == "BackSpace" then
    return ctx:pop_input(1) and 1 or 2
  elseif code == "space" and (not env.japanese or ctx:get_option("finput_ja_direct_select")) then
    ctx:commit()
    return 1
  elseif code == "Return" or code == "KP_Enter" then
    ctx:commit()
    return 1
  elseif code == "Tab" then
    return 1
  elseif code == env.prev or code == env.next then
    if words.paging.func(key, env) == 1 then return 1 end
  elseif key:ctrl() and (not env.japanese or ctx:get_option("finput_ja_direct_select")) then
    local slot = words.candidate_slot(code, true)
    return slot and words.commit_slot(ctx, env, slot) and 1 or 2
  end
  if key:ctrl() or char == "" or char == " " then return 2 end
  -- Preserve Chinese halfwidth time/percent notation after a digit. Clear the
  -- numeric composition before other printable keys so the regular pipeline
  -- sees them as fresh prose or punctuation.
  if not env.japanese and input:match("%d$") and (char == ":" or char == "%") and
      not ctx:get_option("full_shape") and not ctx:get_option("ascii_punct") then
    local c = ctx:get_selected_candidate()
    local text = (c and c.text or input) .. char
    ctx:clear()
    words.interrupt(ctx)
    env.engine:commit_text(text)
    require("finput_context").note_commit(ctx, text)
    return 1
  end
  if env.japanese and input:match("^%d+%.%d+$") and char:match("^[a-z]$") then
    -- A decimal is an ordinary editable part of a Japanese reading. Hand the
    -- following romaji to the normal mixed candidate path (3.14ha → ３．１４は)
    -- instead of committing the number and starting a second composition.
    local selected = ctx:get_selected_candidate()
    local chosen = selected and selected.text or input
    ctx:set_property("finput_decimal_width", chosen:match("^[%d,.]+$") and "half" or "full")
    if not ctx:push_input(char) then
      ctx:set_property("finput_decimal_width", "")
      return 2
    end
    return 1
  end
  ctx:commit()
  return 2
end

function segmentor.init(env)
  env.japanese = env.engine.schema.schema_id == "finput_ja"
end

function segmentor.func(segmentation, env)
  local input = segmentation.input
  if not enabled(env.engine.context) or segmentation:get_current_start_position() ~= 0 or
      #input > max_input or not numeric(input) or
      (env.japanese and not env.engine.context:get_option("finput_ja_direct_select") and input:match("^%d+$")) then return true end
  local seg = Segment(0, #input)
  seg.tags = Set({tag})
  segmentation:add_segment(seg)
  return false
end

function translator.init(env)
  env.japanese = env.engine.schema.schema_id == "finput_ja"
end

local function weekday_label(w, ctx, japanese)
  if japanese then return weekdays_ja[w] end
  return (ctx:get_option("simplification") and "周" or "週") .. weekdays_zh[w]
end

local function numeric_forms(input, ctx, japanese)
  local forms = {input}

  local year, month, day = input:match("^(%d%d%d%d)/(%d%d?)/(%d%d?)$")
  if year then
    year, month, day = tonumber(year), tonumber(month), tonumber(day)
    local w = weekday(year, month, day)
    if w then
      forms[#forms + 1] = string.format("%d年%d月%d日", year, month, day)
      forms[#forms + 1] = string.format("%04d-%02d-%02d", year, month, day)
      forms[#forms + 1] = string.format(japanese and "%s(%s)" or "%s（%s）", input, weekday_label(w, ctx, japanese))
    end
    return forms
  end
  local result = calculate(input)
  if result then forms[#forms + 1] = result end
  month, day = input:match("^(%d%d?)/(%d%d?)$")
  if not month then return forms end
  month, day = tonumber(month), tonumber(day)
  local w = weekday(os.date("*t").year, month, day)
  if not w then return forms end
  forms[#forms + 1] = string.format(japanese and "%d/%d(%s)" or "%d/%d（%s）", month, day, weekday_label(w, ctx, japanese))
  forms[#forms + 1] = string.format("%d月%d日", month, day)
  return forms
end

local function fullwidth_ascii(char)
  return utf8.char(char:byte() + 0xfee0)
end

local function plain_number_parts(input)
  local whole, frac = input:match("^(%d+)(%.%d+)$")
  if whole then return whole, frac end
  if input:match("^%d+$") then return input, "" end
end

function translator.func(input, seg, env)
  if not seg:has_tag(tag) then return end
  local ctx = env.engine.context
  local forms = numeric_forms(input, ctx, env.japanese)
  local seen = {}
  local function emit(text)
    if seen[text] then return end
    seen[text] = true
    local c = Candidate("finput_associate", seg.start, seg._end, text, tag)
    c.preedit = env.japanese and text or input
    yield(c)
  end
  local whole, frac = plain_number_parts(input)
  if whole then
    local grouped = digits.with_commas(whole)
    local half = grouped and {input, grouped .. frac} or {input}
    local full = {}
    for _, text in ipairs(half) do full[#full + 1] = (text:gsub("[!-~]", fullwidth_ascii)) end
    local first, second = half, full
    if (not env.japanese and ctx:get_option("full_shape")) or
        (env.japanese and words.prefer_fullwidth_digits(env)) then
      first, second = full, half
    end
    for _, text in ipairs(first) do emit(text) end
    for _, text in ipairs(second) do emit(text) end
    if frac == "" then
      local circled = digits.circled(whole)
      if circled then emit(circled) end
    end
    return
  end
  for _, text in ipairs(forms) do emit(text) end
  if env.japanese then
    -- Keep existing selection slots; widen ASCII digits and symbols,
    -- leaving the Japanese date labels as they are.
    for _, text in ipairs(forms) do emit((text:gsub("[!-~]", fullwidth_ascii))) end
  end
end

return {processor = processor, segmentor = segmentor, translator = translator}
