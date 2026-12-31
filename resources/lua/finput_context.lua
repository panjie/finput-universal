-- Recent committed text for candidate ranking, scoped to one Rime context.
local memory = require("finput_memory")
local M = {}
local max_chars, max_age = 64, 60
local cache_max_words, cache_half_life = 32, 120
local editing_keys = {
  Left=true, Right=true, Up=true, Down=true, Home=true, End=true,
  Page_Up=true, Page_Down=true, BackSpace=true, Delete=true, Tab=true,
}

local function clear_cache(state)
  state.recent = {}
  state.recent_order = {}
end

local function record_recent(state, text, now)
  if not text or text == "" then return end
  local len = utf8.len(text)
  if not len or len < 2 or len > 6 then return end
  -- Include kana and mixed Japanese words but not punctuation or ASCII.
  for _, cp in utf8.codes(text) do
    if not ((cp >= 0x4e00 and cp <= 0x9fff) or (cp >= 0x3400 and cp <= 0x4dbf) or
            (cp >= 0x3041 and cp <= 0x3096) or (cp >= 0x30a1 and cp <= 0x30fa) or cp == 0x30fc) then
      return
    end
  end
  if not state.recent[text] then
    state.recent_order[#state.recent_order + 1] = text
    if #state.recent_order > cache_max_words then
      local oldest = table.remove(state.recent_order, 1)
      state.recent[oldest] = nil
    end
  end
  state.recent[text] = now
end

local function sync(state, ctx, now)
  local seq = ctx:get_property("finput_cancel_seq")
  local cancelled = seq ~= state.cancel_seq
  if cancelled or now - state.last_commit > max_age then
    state.cancel_seq = seq
    state.text = ""
    if cancelled or now - state.last_commit > cache_half_life * 2 then
      clear_cache(state)
    end
  end
end

local function append(state, text, now, learn)
  if not text or not utf8.len(text) then return end
  text = text:gsub("[%z\1-\9\11-\31]", "")
  if text == "" then return end
  if learn then record_recent(state, text, now) end
  text = state.text .. text
  state.text = text:sub(utf8.offset(text, -max_chars) or 1)
  state.last_commit = now
end

function M.init(ctx, normalize)
  local state = {text="", last_commit=0, cancel_seq="", normalize=normalize, recent={}, recent_order={}}
  state.commit = ctx.commit_notifier:connect(function(c)
    local now = os.time()
    sync(state, c, now)
    c:set_property("finput_surrounding_context", "")
    c:set_property("finput_right_context", "")
    if c:get_option("ascii_mode") then return end
    local text = c:get_commit_text()
    append(state, normalize and normalize(text) or text, now, c:get_option("finput_learning"))
  end)
  state.key = ctx.unhandled_key_notifier:connect(function(c, key)
    if key:release() then return end
    local name = key:repr()
    if key:ctrl() or key:alt() or key:super() or editing_keys[name] then
      state.text = ""
    elseif (name == "Return" or name == "KP_Enter") and not c:is_composing() then
      local now = os.time()
      sync(state, c, now)
      if state.text ~= "" then append(state, "\n", now) end
    end
  end)
  state.option = ctx.option_update_notifier:connect(function(c)
    if not c:get_option("finput_learning") then clear_cache(state) end
    if c:get_option("ascii_mode") then
      state.text = ""
      clear_cache(state)
    end
  end)
  state.prop = ctx.property_update_notifier:connect(function(c, name)
    if name ~= "finput_context_append" then return end
    local text = c:get_property("finput_context_append")
    if text == "" then return end
    c:set_property("finput_context_append", "")
    c:set_property("finput_surrounding_context", "")
    c:set_property("finput_right_context", "")
    if text == "\001" then
      state.text = ""
      return
    end
    if c:get_option("ascii_mode") then return end
    local now = os.time()
    sync(state, c, now)
    append(state, normalize and normalize(text) or text, now, c:get_option("finput_learning"))
  end)
  return state
end

function M.note_commit(ctx, text)
  if text and text ~= "" then
    ctx:set_property("finput_context_append", text)
  else
    ctx:set_property("finput_context_append", "\001")
  end
end

-- Only the adjacent run belongs to this sentence. In Clause Studio mode,
-- converted clauses to the right of the active clause supply right context.
function M.following(ctx, japanese)
  if (ctx:get_property("finput_segment_layout") or "") ~= "" then
    local seg_right = ctx:get_property("finput_segment_right") or ""
    if seg_right == "" then return "" end
    return M.following_text(seg_right, japanese, 6)
  end
  local text = ctx:get_property("finput_right_context") or ""
  if text == "" then return "" end
  return M.following_text(text, japanese, 6)
end

function M.following_text(text, japanese, limit)
  local n = 0
  for pos, cp in utf8.codes(text) do
    if n == limit or not ((cp >= 0x3400 and cp <= 0x9fff) or
        (japanese and cp >= 0x3041 and cp <= 0x30fe)) then
      return text:sub(1, pos - 1)
    end
    n = n + 1
  end
  return text
end

function M.get(state, ctx)
  sync(state, ctx, os.time())
  local ext = ctx:get_property("finput_surrounding_context")
  if ext and ext ~= "" then
    -- "\1" marks a confirmed-empty left context (start of document or password field).
    if ext == "\1" then
      clear_cache(state)
      return ""
    end
    ext = ext:gsub("[%z\1-\9\11-\31]", "")
    if ext ~= "" then
      if state.normalize then ext = state.normalize(ext) end
      return ext:sub(utf8.offset(ext, -max_chars) or 1)
    end
  end
  return state.text
end

-- Decaying session-local continuous lexical cache boost for recently committed
-- multi-character words (cleared on password/empty sentinel, cancel, or ascii_mode).
function M.recent_boost(state, ctx, text)
  if not state or not state.recent or not text or text == "" then return 0 end
  local ext = ctx:get_property("finput_surrounding_context")
  if ext == "\1" then return 0 end
  local ts = state.recent[text]
  if not ts then return 0 end
  local dt = math.max(0, os.time() - ts)
  if dt > cache_half_life * 3 then return 0 end
  return 0.16 * math.exp(-dt / cache_half_life)
end

-- Scores are expressed in Chinese model units. The Japanese S9 adapter
-- converts its costs to this scale. No history can rescue a poor semantic fit.
function M.preference(state, ctx, text, item, gap)
  if gap >= 1 then return 0 end
  local session = M.recent_boost(state, ctx, text)
  local personal = item and 0.08 * memory.bias(item, os.time(), ctx:get_property("finput_application")) or 0
  return (session + personal) * (1 - math.max(0, gap))
end

function M.fini(state)
  state.commit:disconnect()
  state.key:disconnect()
  state.option:disconnect()
  if state.prop then state.prop:disconnect() end
end

-- The layout is emitted in unit order. A fixed piece re-opened for editing
-- may have other fixed pieces to its right; those are not left context.
function M.confirmed_prefix(layout)
  local parts = {}
  for line in (layout or ""):gmatch("[^\n]+") do
    if line == "---" then break end
    if line:match("^%*%d+:") then return table.concat(parts) end
    local text = line:match("^=%d+:(.+)$")
    if text then parts[#parts + 1] = text end
  end
  return ""
end

function M.segment_left(ctx, layout)
  local left = ctx and ctx:get_property("finput_segment_left") or ""
  if left ~= "" then return left end
  return M.confirmed_prefix(layout)
end

-- Align typed pinyin input against rendered preedit syllables, keeping apostrophes.
function M.parse_pinyin_syllables(input, preedit, min_units, max_units)
  if not preedit or preedit == "" then return nil end
  local display = preedit:gsub("ü", "v")
  local pos = 1
  local units = {}
  for label in display:gmatch("[a-z]+") do
    local sep = input:sub(pos):match("^'*") or ""
    local code = sep .. label
    if input:sub(pos, pos + #code - 1) ~= code then return nil end
    units[#units + 1] = {raw = code, label = label}
    pos = pos + #code
  end
  if pos <= #input or #units < (min_units or 1) or (max_units and #units > max_units) then
    return nil
  end
  return units
end

-- Canonical Mandarin syllables in finput_zh (with ü normalized to v).
local valid_pinyin_syllables = {}
for syl in (
  "a ai an ang ao ba bai ban bang bao bei ben beng bi bian biang biao bie bin bing bo bu " ..
  "ca cai can cang cao ce cei cen ceng cha chai chan chang chao che chen cheng chi chong chou chu chua chuai chuan chuang chui chun chuo ci cong cou cu cuan cui cun cuo " ..
  "da dai dan dang dao de dei den deng di dia dian diao die ding diu dong dou du duan dui dun duo " ..
  "e ei en eng er fa fan fang fei fen feng fiao fo fou fu " ..
  "ga gai gan gang gao ge gei gen geng gong gou gu gua guai guan guang gui gun guo " ..
  "ha hai han hang hao he hei hen heng hong hou hu hua huai huan huang hui hun huo " ..
  "ji jia jian jiang jiao jie jin jing jiong jiu ju juan jue jun " ..
  "ka kai kan kang kao ke kei ken keng kong kou ku kua kuai kuan kuang kui kun kuo " ..
  "la lai lan lang lao le lei leng li lia lian liang liao lie lin ling liu lo long lou lu luan lun luo lv lve " ..
  "ma mai man mang mao me mei men meng mi mian miao mie min ming miu mo mou mu " ..
  "na nai nan nang nao ne nei nen neng ni nian niang niao nie nin ning niu nong nou nu nuan nun nuo nv nve " ..
  "o ou pa pai pan pang pao pei pen peng pi pian piao pie pin ping po pou pu " ..
  "qi qia qian qiang qiao qie qin qing qiong qiu qu quan que qun " ..
  "ran rang rao re ren reng ri rong rou ru rua ruan rui run ruo " ..
  "sa sai san sang sao se sen seng sha shai shan shang shao she shei shen sheng shi shou shu shua shuai shuan shuang shui shun shuo si song sou su suan sui sun suo " ..
  "ta tai tan tang tao te tei teng ti tian tiao tie ting tong tou tu tuan tui tun tuo " ..
  "wa wai wan wang wei wen weng wo wu " ..
  "xi xia xian xiang xiao xie xin xing xiong xiu xu xuan xue xun " ..
  "ya yan yang yao ye yi yin ying yo yong you yu yuan yue yun " ..
  "za zai zan zang zao ze zei zen zeng zha zhai zhan zhang zhao zhe zhei zhen zheng zhi zhong zhou zhu zhua zhuai zhuan zhuang zhui zhun zhuo zi zong zou zu zuan zui zun zuo"
):gmatch("[a-z]+") do
  valid_pinyin_syllables[syl] = true
end
M.valid_pinyin_syllables = valid_pinyin_syllables

return M
