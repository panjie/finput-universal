-- Chinese smart numeric punctuation (halfwidth . : / % * immediately after
-- a digit), Enter handling for symbol previews, repeated-symbol
-- segment splitting, and paired bracket menus ((), [], {}, <>).
local words = require("finput_words")
local processor, segmentor, translator = {}, {}, {}

local smart_after_digit = {
  [0x2e] = ".",
  [0x3a] = ":",
  [0x2f] = "/",
  [0x25] = "%",
  [0x2a] = "*",
}

local function sync_cancel(ctx, env)
  local seq = ctx:get_property("finput_cancel_seq")
  if seq ~= env.cancel_seq then
    env.cancel_seq = seq
    env.after_digit = false
    env.browsed_input = nil
  end
end

-- Only list definitions cycle in Rime; maps commit, pair or confirm on their own.
local function alternatives(env, ctx, text)
  local config = env.engine.schema.config
  local shape = ctx:get_option("full_shape") and "full_shape" or "half_shape"
  local mapping = config:get_map("punctuator/" .. shape)
  local item = mapping and mapping:get(text)
  return item and item:get_list() or nil
end

function processor.init(env)
  env.chinese = env.engine.schema.schema_id == "finput_zh"
  env.after_digit = false
  env.digit_time = 0
  env.cancel_seq = ""
  env.browsed_input = nil
  if not env.chinese then return end
  local ctx = env.engine.context
  env.commit_conn = ctx.commit_notifier:connect(function(c)
    sync_cancel(c, env)
    env.browsed_input = nil
    if c:get_option("ascii_mode") then
      env.after_digit = false
      return
    end
    local text = c:get_commit_text()
    if text and text:match("%d$") then
      env.after_digit = true
      env.digit_time = os.time()
    else
      env.after_digit = false
    end
  end)
  env.opt_conn = ctx.option_update_notifier:connect(function()
    env.after_digit = false
    env.browsed_input = nil
  end)
end

function processor.fini(env)
  if env.commit_conn then env.commit_conn:disconnect() end
  if env.opt_conn then env.opt_conn:disconnect() end
end

function processor.func(key, env)
  local ctx = env.engine.context
  if env.chinese then
    sync_cancel(ctx, env)
    if not key:release() and key.keycode ~= 0xffe1 and key.keycode ~= 0xffe2 then
      local blocked = key:ctrl() or key:alt() or key:super() or key:caps() or
          ctx:get_option("ascii_mode") or ctx:get_option("ascii_punct") or
          ctx:get_option("full_shape") or ctx:get_property("finput_segment_layout") ~= ""
      if blocked then
        env.after_digit = false
      elseif not ctx:is_composing() then
        local ch = key.keycode
        if ch >= 0x30 and ch <= 0x39 then
          env.after_digit = true
          env.digit_time = os.time()
          return 2
        end
        local punct = smart_after_digit[ch]
        if env.after_digit and (os.time() - env.digit_time <= 10) and punct then
          env.after_digit = false
          words.interrupt(ctx)
          env.engine:commit_text(punct)
          require("finput_context").note_commit(ctx, punct)
          return 1
        end
        env.after_digit = false
      else
        env.after_digit = false
      end
    end
  end

  if key:release() or key:alt() or key:super() then return 2 end
  if ctx:get_option("ascii_mode") or ctx:get_option("ascii_punct") or
      not ctx:is_composing() then
    env.browsed_input = nil
    return 2
  end
  local seg = ctx.composition:back()
  if env.chinese and ctx:has_menu() and seg and seg:has_tag("punct") then
    if env.browsed_input ~= ctx.input then env.browsed_input = nil end
    if seg.selected_index > 0 then env.browsed_input = ctx.input end
  end
  if key:ctrl() then return 2 end
  local ch = key.keycode
  if env.chinese and ctx:has_menu() and seg and seg:has_tag("punct") then
    if (ch == 0xff0d or ch == 0xff8d) and not key:shift() then
      if seg.selected_index > 0 or env.browsed_input == ctx.input then
        ctx:commit()
      else
        words.commit_symbol_preview(env)
      end
      env.browsed_input = nil
      return 1
    end
    local code = key:repr()
    if (code == "Right" or code == "Down" or code == "Page_Down") and
        seg:get_candidate_at(seg.selected_index + 1) then
      env.browsed_input = ctx.input
    end
  end
  if ch <= 0x20 or ch >= 0x7f then return 2 end
  local text = string.char(ch)
  if not seg or not seg:has_tag("punct") or seg._end ~= #ctx.input then
    return 2
  end
  if env.chinese and ctx:has_menu() and text:match("[A-Za-z]") then
    -- A standalone punct menu has a selected form. Keep it when the next
    -- reading (including vv) starts. Continuous passages have their own tag.
    ctx:commit()
    return 2
  end
  local seg_text = ctx.input:sub(seg.start + 1, seg._end)
  if (seg_text == text and alternatives(env, ctx, text)) or
      (#seg_text == 1 and alternatives(env, ctx, seg_text .. text)) then
    return ctx:push_input(text) and 1 or 2
  end
  return 2
end

-- Run after paging, continuous punctuation and spelling (including romaji).
-- Let Rime build the actual first candidate so learned forms and pair
-- completion follow the same path as an explicit confirmation.
local function direct(key, env)
  local ch = key.keycode
  if ch <= 0x20 or ch >= 0x7f or key:release() or key:ctrl() or key:alt() or
      key:super() or not string.char(ch):match("%p") then return 2 end
  local ctx = env.engine.context
  if not ctx:get_option("finput_direct_symbols") or ctx:get_option("ascii_mode") or
      ctx:get_option("ascii_punct") or ctx:get_property("finput_segment_layout") ~= "" then return 2 end
  local mark = string.char(ch)
  if not alternatives(env, ctx, mark) then return 2 end
  if ctx:is_composing() then ctx:commit() end
  if not ctx:push_input(mark) then return 2 end
  words.commit_symbol_preview(env)
  return 1
end

function segmentor.func(segmentation, env)
  local ctx = env.engine.context
  if ctx:get_option("ascii_mode") or ctx:get_option("ascii_punct") then return true end
  local pos = segmentation:get_current_start_position()
  local pair = segmentation.input:sub(pos + 1, pos + 2)
  if #pair == 2 and alternatives(env, ctx, pair) then
    local seg = Segment(pos, pos + 2)
    seg.tags = Set({"punct", "finput_pair"})
    segmentation:add_segment(seg)
  end
  return true
end

function translator.func(input, seg, env)
  if not seg:has_tag("punct") then return end
  local list = alternatives(env, env.engine.context, input)
  if not list then return end
  local forms = {}
  for i = 0, list.size - 1 do
    forms[#forms + 1] = list:get_value_at(i).value
  end
  words.order_symbols(env, input, forms)
  -- Leave ordinary single-key menus to the native punctuation translator.
  if not seg:has_tag("finput_pair") and forms[1] == list:get_value_at(0).value then return end
  for _, text in ipairs(forms) do
    local c = Candidate("punct", seg.start, seg._end, text, "")
    c.preedit = text
    c.quality = 100
    yield(c)
  end
end

return {processor = processor, direct = direct, segmentor = segmentor, translator = translator}
