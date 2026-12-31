-- Retain the preferred second candidate for existing reading shortcuts.
local words = require("finput_words")
local to_simplified = words.to_simplified
local readings = {
  finput_zh = {
    weixiao="😊", kaixin="😄", xiao="😂", daxiao="😂", ku="😭", shengqi="😠",
    aixin="❤️", xihuan="🥰", zan="👍",
    guli="👏", xiexie="🙏", zaijian="👋", qingzhu="🎉", shengri="🎂",
    taiyang="☀️", yueliang="🌙", xingxing="⭐", caihong="🌈", huo="🔥",
    mao="🐱", gou="🐶", xiongmao="🐼", yinghua="🌸", kafei="☕",
  },
  finput_ja = {
    egao="😊", ureshii="😄", warau="😂", naku="😭", okoru="😠",
    haato="❤️", suki="🥰", iine="👍", hakushu="👏", arigatou="🙏",
    sayounara="👋", omedetou="🎉", tanjoubi="🎂", taiyou="☀️",
    tsuki="🌙", hoshi="⭐", niji="🌈", honoo="🔥", neko="🐱",
    inu="🐶", panda="🐼", sakura="🌸", koohii="☕",
  },
}

local filter = {}
function filter.init(env)
  local schema = env.engine.schema
  env.readings = readings[schema.schema_id]
  env.japanese = schema.schema_id == "finput_ja"
end
function filter.func(stream, env)
  local ctx = env.engine.context
  local input, seg = ctx.input, ctx.composition:back()
  if ctx:get_option("finput_hide_emoji") or ctx:get_option("ascii_mode") or
      ctx:get_property("finput_segment_layout") ~= "" or
      (seg and (seg:has_tag("finput_punctuation_passage") or seg:has_tag("finput_raw") or seg:has_tag("finput_user_cmd"))) then
    for c in stream:iter() do yield(c) end
    return
  end
  env.keywords = env.keywords or require(env.japanese and "finput_emoji_ja" or "finput_emoji_zh")
  local seg_start = seg and seg.start or 0
  local seg_end = seg and seg._end or #input
  local seg_input = input:sub(seg_start + 1, seg_end)
  local traditional = not env.japanese and not ctx:get_option("simplification")
  local preferred = seg_start == 0 and seg_end == #input and env.readings[input] or nil
  local ja = env.japanese and require("finput_japanese") or nil
  if ja and ja.pending_split(ctx) then
    for c in stream:iter() do yield(c) end
    return
  end
  local kana = ja and ja.reading(seg_input:lower()) or nil
  local display_kana = kana and (ctx:get_property("finput_ja_katakana") == input and ja.katakana(kana) or kana) or nil
  local preview = env.japanese and ctx:get_property("finput_ja_conversion") == input
  local seen, lists, deferred = {}, {}, {}
  local preedit
  local function emit(symbol)
    seen[symbol] = true
    local emoji = Candidate("finput_emoji", seg_start, seg_end, symbol, "")
    emoji.preedit = preview and symbol or preedit
    yield(emoji)
  end
  local function match(keyword)
    local list = env.keywords[keyword]
    if not list or lists[list] then return end
    lists[list] = true
    local first = list:match("^%S+")
    if not seen[first] then emit(first) end
    deferred[#deferred+1] = list
  end
  for c in stream:iter() do
    yield(c)
    if c.type ~= "finput_alphabet" and c.type ~= "finput_associate" and
        c.type ~= "finput_circled" and
        c.type ~= "finput_digit" and c.type ~= words.japanese_fuzzy and
        c.start == seg_start and c._end == seg_end then
      preedit = display_kana or c.preedit
      if preferred then emit(preferred); preferred = nil end
      local keyword = traditional and to_simplified(words.opencc_t2s(), c.text) or c.text
      match(keyword)
      if display_kana then match(display_kana) end
      if kana and kana ~= display_kana then match(kana) end
    end
  end
  -- Keep alternative symbols and skin tones available after the ordinary words.
  for _, list in ipairs(deferred) do
    for symbol in list:gmatch("%S+") do
      if not seen[symbol] then emit(symbol) end
    end
  end
end

return {filter=filter}
