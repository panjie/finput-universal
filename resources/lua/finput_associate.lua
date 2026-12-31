-- Dynamic date/time and circled-number associations (Chinese & Japanese), plus Chinese common symbols.
local digits = require("finput_digits")
local words = require("finput_words")
local user_ok, user_mod = pcall(require, "finput_user")
local to_simplified = words.to_simplified

local function associate_cfg()
  if not user_ok or type(user_mod) ~= "table" or type(user_mod.config) ~= "function" then
    return nil
  end
  local cfg = user_mod.config()
  return cfg and type(cfg.associate) == "table" and cfg.associate or nil
end

local function append_extra_date_formats(items, delta_days, key)
  local cfg = associate_cfg()
  local fmts = cfg and cfg[key]
  if type(fmts) ~= "table" then return 0 end
  local now = os.date("*t")
  local ts = delta_days == 0 and os.time() or os.time({
    year = now.year, month = now.month, day = now.day + delta_days,
    hour = 12, min = 0, sec = 0,
  })
  local d = os.date("*t", ts)
  local added = 0
  for _, spec in ipairs(fmts) do
    local ok, val
    if type(spec) == "string" then
      ok, val = pcall(os.date, spec, ts)
    elseif type(spec) == "function" then
      ok, val = pcall(spec, d, ts)
    end
    if ok and type(val) == "string" and val ~= "" then
      items[#items + 1] = val
      added = added + 1
    end
  end
  return added
end
local function local_date(delta_days)
  local now = os.date("*t")
  if delta_days == 0 then return now end
  -- Normalize around local noon so DST shifts never skip or repeat a day.
  return os.date("*t", os.time({
    year = now.year, month = now.month, day = now.day + delta_days,
    hour = 12, min = 0, sec = 0,
  }))
end

local function local_month(delta_months)
  local now = os.date("*t")
  if delta_months == 0 then return now end
  return os.date("*t", os.time({
    year = now.year, month = now.month + delta_months, day = 1,
    hour = 12, min = 0, sec = 0,
  }))
end

local function reiwa_year(year, month, day)
  if year < 2019 or (year == 2019 and (month < 5 or (month == 5 and day < 1))) then
    return nil
  end
  local n = year - 2018
  return n == 1 and "令和元年" or ("令和" .. n .. "年")
end

local function format_date_zh(delta_days)
  local d = local_date(delta_days)
  local items = {
    string.format("%04d/%02d/%02d", d.year, d.month, d.day),
    string.format("%d年%d月%d日", d.year, d.month, d.day),
    string.format("%04d-%02d-%02d", d.year, d.month, d.day),
  }
  local added = append_extra_date_formats(items, delta_days, "date_formats_zh")
  return items, 3 + added
end

local function format_date_ja(delta_days)
  local d = local_date(delta_days)
  local items = {
    string.format("%04d/%02d/%02d", d.year, d.month, d.day),
    string.format("%d年%d月%d日", d.year, d.month, d.day),
    string.format("%04d-%02d-%02d", d.year, d.month, d.day),
  }
  local era = reiwa_year(d.year, d.month, d.day)
  if era then items[#items + 1] = string.format("%s%d月%d日", era, d.month, d.day) end
  local added = append_extra_date_formats(items, delta_days, "date_formats_ja")
  return items, 2 + added
end

local function format_year_zh(delta_years)
  local y = os.date("*t").year + delta_years
  return { string.format("%d年", y), string.format("%04d", y) }, 2
end

local function format_year_ja(delta_years)
  local y = os.date("*t").year + delta_years
  local items = { string.format("%d年", y) }
  local era = y >= 2019 and reiwa_year(y, 12, 31) or nil
  if era then items[#items + 1] = era end
  items[#items + 1] = string.format("%04d", y)
  return items, 2
end

local function format_month(delta_months)
  local d = local_month(delta_months)
  return {
    string.format("%d年%d月", d.year, d.month),
    string.format("%04d/%02d", d.year, d.month),
  }, 2
end

local function format_time_zh(traditional)
  local t = os.date("*t")
  return {
    string.format("%02d:%02d", t.hour, t.min),
    string.format("%02d:%02d:%02d", t.hour, t.min, t.sec),
    string.format(traditional and "%d時%02d分" or "%d时%02d分", t.hour, t.min),
  }, 2
end

local function format_time_ja(inline_count)
  local t = os.date("*t")
  return {
    string.format("%02d:%02d", t.hour, t.min),
    string.format("%d時%02d分", t.hour, t.min),
    string.format("%02d:%02d:%02d", t.hour, t.min, t.sec),
  }, inline_count
end

local weekdays_zh = { "日", "一", "二", "三", "四", "五", "六" }
local weekdays_ja = { "日", "月", "火", "水", "木", "金", "土" }

local function format_weekday_zh(traditional)
  local w = weekdays_zh[os.date("*t").wday]
  return { "星期" .. w, (traditional and "週" or "周") .. w }, 2
end

local function format_weekday_ja()
  local w = weekdays_ja[os.date("*t").wday]
  return { w .. "曜日" }, 1
end

local function format_timestamp()
  return { tostring(os.time()) }, 1
end

local dynamic_zh = {
  ["今天"] = function() return format_date_zh(0) end,
  ["日期"] = function() return format_date_zh(0) end,
  ["明天"] = function() return format_date_zh(1) end,
  ["昨天"] = function() return format_date_zh(-1) end,
  ["后天"] = function() return format_date_zh(2) end,
  ["前天"] = function() return format_date_zh(-2) end,
  ["大后天"] = function() return format_date_zh(3) end,
  ["大前天"] = function() return format_date_zh(-3) end,
  ["今年"] = function() return format_year_zh(0) end,
  ["明年"] = function() return format_year_zh(1) end,
  ["去年"] = function() return format_year_zh(-1) end,
  ["后年"] = function() return format_year_zh(2) end,
  ["前年"] = function() return format_year_zh(-2) end,
  ["本月"] = function() return format_month(0) end,
  ["这个月"] = function() return format_month(0) end,
  ["下个月"] = function() return format_month(1) end,
  ["下月"] = function() return format_month(1) end,
  ["上个月"] = function() return format_month(-1) end,
  ["上月"] = function() return format_month(-1) end,
  ["现在"] = format_time_zh,
  ["时间"] = format_time_zh,
  ["几点"] = format_time_zh,
  ["时间戳"] = format_timestamp,
  ["星期"] = format_weekday_zh,
  ["星期几"] = format_weekday_zh,
  ["周几"] = format_weekday_zh,
  ["礼拜"] = format_weekday_zh,
  ["礼拜几"] = format_weekday_zh,
}

local dynamic_ja = {
  ["今日"] = function() return format_date_ja(0) end,
  ["日付"] = function() return format_date_ja(0) end,
  ["明日"] = function() return format_date_ja(1) end,
  ["昨日"] = function() return format_date_ja(-1) end,
  ["明後日"] = function() return format_date_ja(2) end,
  ["一昨日"] = function() return format_date_ja(-2) end,
  ["今年"] = function() return format_year_ja(0) end,
  ["来年"] = function() return format_year_ja(1) end,
  ["去年"] = function() return format_year_ja(-1) end,
  ["昨年"] = function() return format_year_ja(-1) end,
  ["今月"] = function() return format_month(0) end,
  ["来月"] = function() return format_month(1) end,
  ["先月"] = function() return format_month(-1) end,
  ["時刻"] = function() return format_time_ja(2) end,
  ["現在"] = function() return format_time_ja(2) end,
  ["今"] = function() return format_time_ja(1) end,
  ["曜日"] = format_weekday_ja,
}

local symbols_zh = {
  -- Shapes
  ["三角"] = "△ ▲ ▽ ▼ ⊿",
  ["三角形"] = "△ ▲ ▽ ▼ ⊿",
  ["空心三角"] = "△ ▽",
  ["实心三角"] = "▲ ▼",
  ["倒三角"] = "▽ ▼",
  ["圆"] = "○ ● ◎ ◯ 〇",
  ["圆形"] = "○ ● ◎ ◯ 〇",
  ["圆圈"] = "○ ● ◎ ◯ 〇",
  ["空心圆"] = "○ ◯ 〇",
  ["白圆"] = "○ ◯ 〇",
  ["实心圆"] = "●",
  ["黑圆"] = "●",
  ["双圆"] = "◎",
  ["同心圆"] = "◎",
  ["方框"] = "□ ■ ▫ ▪",
  ["正方形"] = "□ ■ ▫ ▪",
  ["矩形"] = "□ ■ ▫ ▪",
  ["空心方框"] = "□ ▫",
  ["实心方框"] = "■ ▪",
  ["方块"] = "♦ □ ■",
  ["菱形"] = "◇ ◆ ◈",
  ["星"] = "★ ☆ ✦ ✧",
  ["星星"] = "★ ☆ ✦ ✧",
  ["五角星"] = "★ ☆ ✦ ✧",
  ["实心星"] = "★",
  ["空心星"] = "☆",
  ["十字"] = "✚ ✛ ✝ †",
  -- Checkmarks & marks
  ["对勾"] = "✓ ✔ ☑",
  ["对钩"] = "✓ ✔ ☑",
  ["对号"] = "✓ ✔ ☑",
  ["打勾"] = "✓ ✔ ☑",
  ["打钩"] = "✓ ✔ ☑",
  ["勾选"] = "✓ ✔ ☑",
  ["勾"] = "✓ ✔ ☑",
  ["错号"] = "✗ ✘ × ☒",
  ["叉号"] = "✗ ✘ × ☒",
  ["打叉"] = "✗ ✘ × ☒",
  ["叉"] = "✗ ✘ × ☒",
  ["星号"] = "※ ★ ☆ ＊",
  ["参考"] = "※",
  ["米字"] = "※",
  ["编号"] = "№ ＃",
  ["井号"] = "№ ＃",
  ["段落"] = "§",
  ["章节"] = "§",
  ["着重号"] = "· • ‧",
  ["圆点"] = "· • ‧",
  ["中点"] = "· • ‧",
  ["间隔号"] = "· • ‧",
  -- Arrows
  ["箭头"] = "→ ← ↑ ↓ ↔ ↕ ↗ ↘ ↙ ↖ ⇒ ⇐ ⇑ ⇓",
  ["右箭头"] = "→ ⇒ ➡",
  ["向右"] = "→ ⇒ ➡",
  ["右"] = "→ ⇒ ➡",
  ["左箭头"] = "← ⇐ ⬅",
  ["向左"] = "← ⇐ ⬅",
  ["左"] = "← ⇐ ⬅",
  ["上箭头"] = "↑ ⇑ ⬆",
  ["向上"] = "↑ ⇑ ⬆",
  ["下箭头"] = "↓ ⇓ ⬇",
  ["向下"] = "↓ ⇓ ⬇",
  ["双向箭头"] = "↔ ⇔",
  ["左右箭头"] = "↔ ⇔",
  ["上下箭头"] = "↕ ⇕",
  ["右上"] = "↗ ⇗",
  ["右上箭头"] = "↗ ⇗",
  ["右下"] = "↘ ⇘",
  ["右下箭头"] = "↘ ⇘",
  ["左上"] = "↖ ⇖",
  ["左上箭头"] = "↖ ⇖",
  ["左下"] = "↙ ⇙",
  ["左下箭头"] = "↙ ⇙",
  -- Math
  ["加号"] = "＋ +",
  ["减号"] = "− － -",
  ["乘"] = "× ✕ ✖",
  ["乘号"] = "× ✕ ✖",
  ["乘以"] = "× ✕ ✖",
  ["除"] = "÷",
  ["除号"] = "÷",
  ["除以"] = "÷",
  ["正负"] = "± ∓",
  ["加减"] = "± ∓",
  ["等于"] = "＝ =",
  ["等号"] = "＝ =",
  ["不等于"] = "≠",
  ["不等号"] = "≠",
  ["约等于"] = "≈ ≒",
  ["约等号"] = "≈ ≒",
  ["恒等于"] = "≡",
  ["小于等于"] = "≤ ≦",
  ["大于等于"] = "≥ ≧",
  ["远小于"] = "≪",
  ["远大于"] = "≫",
  ["无穷"] = "∞",
  ["无穷大"] = "∞",
  ["无限"] = "∞",
  ["根号"] = "√ ∛ ∜",
  ["平方根"] = "√ ∛ ∜",
  ["因为"] = "∵",
  ["所以"] = "∴",
  ["比例"] = "∝",
  ["正比"] = "∝",
  ["积分"] = "∫ ∬ ∮",
  ["求和"] = "∑",
  ["求积"] = "∏",
  ["偏导"] = "∂",
  ["梯度"] = "∇",
  ["属于"] = "∈",
  ["不属于"] = "∉",
  ["包含"] = "⊂ ⊆ ⊃ ⊇",
  ["交集"] = "∩",
  ["并集"] = "∪",
  ["空集"] = "∅",
  ["任意"] = "∀",
  ["存在"] = "∃",
  ["垂直"] = "⊥",
  ["平行"] = "∥",
  ["角"] = "∠ °",
  ["角度"] = "∠ °",
  ["全等"] = "≌ ≅",
  ["相似"] = "∽ ∼",
  ["平方"] = "²",
  ["立方"] = "³",
  ["二分之一"] = "½",
  ["三分之一"] = "⅓",
  ["四分之一"] = "¼",
  ["四分之三"] = "¾",
  -- Units & currency
  ["度"] = "° ℃ ℉",
  ["度数"] = "° ℃ ℉",
  ["摄氏度"] = "℃",
  ["华氏度"] = "℉",
  ["百分号"] = "％ %",
  ["百分比"] = "％ %",
  ["千分号"] = "‰",
  ["千分比"] = "‰",
  ["万分号"] = "‱",
  ["微米"] = "μm",
  ["平方米"] = "㎡",
  ["立方米"] = "m³",
  ["欧姆"] = "Ω",
  ["人民币"] = "¥ ￥",
  ["日元"] = "¥ ￥",
  ["美元"] = "$ ＄",
  ["欧元"] = "€",
  ["英镑"] = "£",
  ["韩元"] = "₩",
  -- Greek letters
  ["阿尔法"] = "α Α",
  ["贝塔"] = "β Β",
  ["伽马"] = "γ Γ",
  ["伽玛"] = "γ Γ",
  ["德尔塔"] = "δ Δ",
  ["艾普西隆"] = "ε Ε",
  ["泽塔"] = "ζ Ζ",
  ["伊塔"] = "η Η",
  ["西塔"] = "θ Θ",
  ["卡帕"] = "κ Κ",
  ["兰姆达"] = "λ Λ",
  ["拉姆达"] = "λ Λ",
  ["缪"] = "μ Μ",
  ["派"] = "π Π",
  ["圆周率"] = "π Π",
  ["西格玛"] = "σ Σ",
  ["西格马"] = "σ Σ",
  ["陶"] = "τ Τ",
  ["斐"] = "φ Φ",
  ["菲"] = "φ Φ",
  ["普西"] = "ψ Ψ",
  ["欧米伽"] = "ω Ω",
  ["欧米茄"] = "ω Ω",
  -- Brackets & punctuation
  ["括号"] = "（） 【】 「」 『』 《》 〈〉 〔〕",
  ["方括号"] = "【】 ［］ []",
  ["中括号"] = "【】 ［］ []",
  ["花括号"] = "｛｝ {}",
  ["大括号"] = "｛｝ {}",
  ["尖括号"] = "〈〉 《》 <>",
  ["书名号"] = "《》 〈〉",
  ["直角引号"] = "「」 『』",
  ["省略号"] = "…… …",
  ["破折号"] = "—— —",
  ["波浪号"] = "～ ~ 〰",
  ["波浪线"] = "～ ~ 〰",
  -- Circled numbers
  ["圈零"] = "⓪",
  ["圈一"] = "①",
  ["圈二"] = "②",
  ["圈三"] = "③",
  ["圈四"] = "④",
  ["圈五"] = "⑤",
  ["圈六"] = "⑥",
  ["圈七"] = "⑦",
  ["圈八"] = "⑧",
  ["圈九"] = "⑨",
  ["圈十"] = "⑩",
  ["圈十一"] = "⑪",
  ["圈十二"] = "⑫",
  ["圈十三"] = "⑬",
  ["圈十四"] = "⑭",
  ["圈十五"] = "⑮",
  ["圈十六"] = "⑯",
  ["圈十七"] = "⑰",
  ["圈十八"] = "⑱",
  ["圈十九"] = "⑲",
  ["圈二十"] = "⑳",
  ["序号"] = "① ② ③ ④ ⑤ ⑥ ⑦ ⑧ ⑨ ⑩ ⑪ ⑫ ⑬ ⑭ ⑮ ⑯ ⑰ ⑱ ⑲ ⑳",
  -- Misc symbols
  ["心"] = "♡ ♥ ❤",
  ["爱心"] = "♡ ♥ ❤",
  ["心形"] = "♡ ♥ ❤",
  ["黑桃"] = "♠ ♤",
  ["红桃"] = "♥ ♡",
  ["梅花"] = "♣ ♧",
  ["音符"] = "♪ ♫ ♩ ♬",
  ["版权"] = "©",
  ["注册"] = "®",
  ["注册商标"] = "®",
  ["商标"] = "™ ®",
  ["男"] = "♂",
  ["男性"] = "♂",
  ["女"] = "♀",
  ["女性"] = "♀",
  ["电话"] = "☎ ☏",
  ["太阳"] = "☀ ☼",
  ["月亮"] = "☽ ☾",
  ["云"] = "☁",
  ["伞"] = "☂",
  ["雪花"] = "❄ ❅",
  ["闪电"] = "⚡",
  ["笑脸"] = "☺ ☻",
  ["和平"] = "☮",
  ["太极"] = "☯",
  ["阴阳"] = "☯",
}

-- Ordinary prose words. Their symbols are still offered, but appended after
-- the dictionary candidates instead of displacing them on the first page.
local everyday_zh = {
  ["因为"]=true, ["所以"]=true, ["等于"]=true, ["包含"]=true, ["相似"]=true,
  ["垂直"]=true, ["平行"]=true, ["存在"]=true, ["任意"]=true, ["无穷"]=true,
  ["无限"]=true, ["比例"]=true, ["积分"]=true, ["注册"]=true, ["电话"]=true,
  ["太阳"]=true, ["月亮"]=true, ["闪电"]=true, ["笑脸"]=true, ["和平"]=true,
  ["男性"]=true, ["女性"]=true, ["人民币"]=true, ["美元"]=true, ["欧元"]=true,
  ["英镑"]=true, ["日元"]=true, ["韩元"]=true, ["版权"]=true, ["商标"]=true,
  ["角度"]=true, ["平方"]=true, ["立方"]=true, ["百分比"]=true, ["星星"]=true,
  ["爱心"]=true,
}

local circled_numbers = {
  ["零"] = "⓪",
  ["一"] = "①",
  ["二"] = "②",
  ["三"] = "③",
  ["四"] = "④",
  ["五"] = "⑤",
  ["六"] = "⑥",
  ["七"] = "⑦",
  ["八"] = "⑧",
  ["九"] = "⑨",
  ["十"] = "⑩",
  ["十一"] = "⑪",
  ["十二"] = "⑫",
  ["十三"] = "⑬",
  ["十四"] = "⑭",
  ["十五"] = "⑮",
  ["十六"] = "⑯",
  ["十七"] = "⑰",
  ["十八"] = "⑱",
  ["十九"] = "⑲",
  ["二十"] = "⑳",
}

local circled_numbers_ja = {
  ["ゼロ"] = "⓪",
  ["0"] = "⓪",
  ["1"] = "①",
  ["2"] = "②",
  ["3"] = "③",
  ["4"] = "④",
  ["5"] = "⑤",
  ["6"] = "⑥",
  ["7"] = "⑦",
  ["8"] = "⑧",
  ["9"] = "⑨",
  ["10"] = "⑩",
  ["11"] = "⑪",
  ["12"] = "⑫",
  ["13"] = "⑬",
  ["14"] = "⑭",
  ["15"] = "⑮",
  ["16"] = "⑯",
  ["17"] = "⑰",
  ["18"] = "⑱",
  ["19"] = "⑲",
  ["20"] = "⑳",
}

local circled_readings_zh = {
  ["quanling"] = "⓪",
  ["quanyi"] = "①",
  ["quaner"] = "②",
  ["quansan"] = "③",
  ["quansi"] = "④",
  ["quanwu"] = "⑤",
  ["quanliu"] = "⑥",
  ["quanqi"] = "⑦",
  ["quanba"] = "⑧",
  ["quanjiu"] = "⑨",
  ["quanshi"] = "⑩",
  ["quanshiyi"] = "⑪",
  ["quanshier"] = "⑫",
  ["quanshisan"] = "⑬",
  ["quanshisi"] = "⑭",
  ["quanshiwu"] = "⑮",
  ["quanshiliu"] = "⑯",
  ["quanshiqi"] = "⑰",
  ["quanshiba"] = "⑱",
  ["quanshijiu"] = "⑲",
  ["quanershi"] = "⑳",
}

local function is_learned_or_custom(c)
  local g = c:get_genuine() or c
  local kind = g.type
  return kind == "finput_word" or kind == "user_phrase" or
      words.full_reading(g) ~= nil or
      c.comment == "finput_user_word" or c.comment == "finput_learned_word" or
      g.comment == "finput_user_word" or g.comment == "finput_learned_word"
end

local circled_values = {}
for n = 0, 20 do
  circled_values[digits.circled(n)] = n
end

local function collect_user_items(spec, traditional)
  if type(spec) == "function" then
    local ok, res = pcall(spec, traditional)
    if not ok then return nil end
    spec = res
  end
  if type(spec) == "string" then
    local out = {}
    for sym in spec:gmatch("%S+") do out[#out + 1] = sym end
    return #out > 0 and out or nil
  elseif type(spec) == "table" then
    local out = {}
    for _, v in ipairs(spec) do
      if type(v) == "string" and v ~= "" then out[#out + 1] = v end
    end
    return #out > 0 and out or nil
  end
  return nil
end

local function lookup_items(text, japanese, traditional)
  local cfg = associate_cfg()
  local extra_dyn = cfg and cfg[japanese and "extra_dynamic_ja" or "extra_dynamic_zh"]
  local extra_dyn_spec = type(extra_dyn) == "table" and extra_dyn[text] or nil

  local dyn = (japanese and dynamic_ja or dynamic_zh)[text]
  if dyn then
    local items, inline_count = dyn(traditional)
    if extra_dyn_spec then
      local extra = collect_user_items(extra_dyn_spec, traditional)
      if extra then
        for _, v in ipairs(extra) do items[#items + 1] = v end
        inline_count = (inline_count or 0) + #extra
      end
    end
    return items, inline_count
  end
  if extra_dyn_spec then
    local extra = collect_user_items(extra_dyn_spec, traditional)
    if extra then return extra, math.min(2, #extra) end
  end
  local circled = circled_numbers[text] or (japanese and circled_numbers_ja[text])
  if circled then
    -- Participate with ordinary candidates: start with a high initial rank
    -- (3rd when the trigger is in the top 2, or right after the trigger),
    -- sink naturally as other candidates are learned, and learn when selected.
    local items = { circled }
    if japanese then
      for _, variant in ipairs(digits.variants(circled_values[circled])) do
        items[#items + 1] = variant
      end
    end
    return items, 0, 0, true
  end
  if not japanese then
    local list = symbols_zh[text]
    local extra_syms = cfg and type(cfg.extra_symbols_zh) == "table" and cfg.extra_symbols_zh[text] or nil
    if list or extra_syms then
      local items = {}
      local extra_count = 0
      if extra_syms then
        local extra = collect_user_items(extra_syms, traditional)
        if extra then
          for _, sym in ipairs(extra) do items[#items + 1] = sym end
          extra_count = #extra
        end
      end
      if list then
        for sym in list:gmatch("%S+") do items[#items + 1] = sym end
      end
      if #items == 0 then return nil end
      local len = utf8.len(text) or #text
      -- A single character or an everyday word must not push real candidates
      -- down on the first page; single characters surface their primary symbol
      -- after the first page so long homophone lists do not bury it.
      if extra_count > 0 then
        return items, math.min(4, math.max(2, extra_count)), 0
      end
      if len <= 1 then return items, 0, 1 end
      return items, everyday_zh[text] and 0 or 2, 0
    end
  end
end

local filter = {}

function filter.init(env)
  env.japanese = env.engine.schema.schema_id == "finput_ja"
  env.opencc = not env.japanese and words.opencc_t2s() or nil
end

function filter.func(stream, env)
  local ctx = env.engine.context
  local seg = ctx.composition:back()
  if not ctx:get_option("finput_associate") or ctx:get_option("ascii_mode") or
      ctx:get_property("finput_segment_layout") ~= "" or
      (seg and (seg:has_tag("finput_punctuation_passage") or seg:has_tag("finput_raw") or seg:has_tag("finput_user_cmd"))) then
    for c in stream:iter() do yield(c) end
    return
  end

  local input = ctx.input
  local traditional = not env.japanese and not ctx:get_option("simplification")
  local seg_start = seg and seg.start or 0
  local seg_end = seg and seg._end or #input
  local seg_input = input:sub(seg_start + 1, seg_end)
  local seg_code = ctx:get_property("finput_segment_code")
  local reading_code = seg_code ~= "" and seg_code or seg_input
  local ja = env.japanese and require("finput_japanese") or nil
  if ja and ja.pending_split(ctx) then
    for c in stream:iter() do yield(c) end
    return
  end
  local kana, _, pending_n
  if ja then kana, _, pending_n = ja.reading(seg_input:lower()) end
  local display_kana = kana and (ctx:get_property("finput_ja_katakana") == input and ja.katakana(kana) or kana) or nil
  local cycling = env.japanese and ctx:get_property("finput_ja_conversion") == input
  local raw_kana = env.japanese and not pending_n and seg_start == 0 and seg_end == #input and
      ctx:get_property("finput_ja_katakana") ~= input and input:match("^[a-z'_-]+$") and kana or nil
  local page_size = math.max(1, env.engine.schema.page_size or 5)
  local circled_reading = not env.japanese and circled_readings_zh[seg_input:lower():gsub("'", "")] or nil

  local cached_base_ranks, truncated
  local function get_base_ranks(trigger)
    if cached_base_ranks and (not trigger or not truncated or cached_base_ranks[trigger]) then
      return cached_base_ranks
    end
    cached_base_ranks = {}
    if not reading_code or reading_code == "" then return cached_base_ranks end
    if env.japanese then
      env.ja_base_cache = env.ja_base_cache or { [0] = 0 }
      local hit = env.ja_base_cache[reading_code]
      if hit then
        cached_base_ranks = hit
        return cached_base_ranks
      end
      words.ensure_base(env)
      local piece = Segment(0, #reading_code)
      piece.tags = Set({ "abc" })
      local count = 0
      ja.base_candidates(reading_code, piece, env, function(text)
        if not cached_base_ranks[text] then
          count = count + 1
          cached_base_ranks[text] = count
        end
      end)
      if env.ja_base_cache[0] >= 32 then
        env.ja_base_cache = { [0] = 0 }
      end
      env.ja_base_cache[reading_code] = cached_base_ranks
      env.ja_base_cache[0] = env.ja_base_cache[0] + 1
    else
      -- Only ranks before the trigger (or the first two) can beat a
      -- circled number. Fall back to a full lookup for deeper triggers.
      local limit = not truncated and 32 or nil
      local _, order = words.base_words(env, reading_code, limit)
      truncated = limit and #order >= limit
      for i, text in ipairs(order) do
        local norm = to_simplified(env.opencc, text)
        if not cached_base_ranks[norm] then
          cached_base_ranks[norm] = i
        end
      end
      if truncated and trigger and not cached_base_ranks[trigger] then
        return get_base_ranks(trigger)
      end
    end
    return cached_base_ranks
  end

  local seen, matched, queued = {}, {}, {}
  local ranked, after_first_page, deferred = {}, {}, {}
  local preedit
  local visible, has_full = 0, false

  local function emit(text, cand_preedit, kind)
    if seen[text] then return end
    seen[text] = true
    visible = visible + 1
    local cand = Candidate(kind or "finput_associate", seg_start, seg_end, text, "")
    cand.preedit = env.japanese and (cycling and text or display_kana) or cand_preedit
    yield(cand)
  end

  local function flush_ranked_before(c, full)
    if #ranked == 0 then return end
    local keep = {}
    local learned = full and is_learned_or_custom(c)
    local c_rank
    if full and not learned then
      local ranks = get_base_ranks()
      local norm = (not env.japanese and traditional) and to_simplified(env.opencc, c.text) or c.text
      c_rank = ranks[norm]
    end
    for i = 1, #ranked do
      local entry = ranked[i]
      local beats = full and (visible < entry.min_visible or learned or (c_rank and c_rank < entry.target_rank))
      if not beats then
        emit(entry.text, entry.preedit, entry.kind)
      else
        keep[#keep + 1] = entry
      end
    end
    ranked = keep
  end

  local function flush_ranked()
    for i = 1, #ranked do
      local entry = ranked[i]
      emit(entry.text, entry.preedit, entry.kind)
      ranked[i] = nil
    end
  end

  local function flush_after_first_page()
    for i = 1, #after_first_page do
      local entry = after_first_page[i]
      emit(entry[1], entry[2])
      after_first_page[i] = nil
    end
  end

  for c in stream:iter() do
    local full = c.start == seg_start and c._end == seg_end
    local redundant = raw_kana and full and has_full and c.text == raw_kana
    local is_new = not seen[c.text]
    if is_new and not redundant then
      flush_ranked_before(c, full)
    end
    if full then has_full = true end
    seen[c.text] = true
    yield(c)
    if is_new and not redundant then visible = visible + 1 end
    if full and circled_reading and
        c.type ~= "finput_alphabet" and c.type ~= "finput_associate" and c.type ~= "finput_circled" and
        c.type ~= "finput_digit" and c.type ~= "finput_emoji" and c.type ~= words.japanese_fuzzy then
      preedit = preedit or c.preedit
      if not seen[circled_reading] and not queued[circled_reading] then
        queued[circled_reading] = true
        ranked[#ranked + 1] = {
          text = circled_reading,
          preedit = c.preedit,
          target_rank = 2,
          min_visible = 1,
          kind = "finput_circled",
        }
      end
      circled_reading = nil
    end
    if full and
        c.type ~= "finput_alphabet" and c.type ~= "finput_associate" and c.type ~= "finput_circled" and
        c.type ~= "finput_digit" and c.type ~= "finput_emoji" and c.type ~= words.japanese_fuzzy and
        not matched[c.text] then
      local keyword = traditional and to_simplified(env.opencc, c.text) or c.text
      local items, inline_count, second_page_count, is_circled = lookup_items(keyword, env.japanese, traditional)
      if items then
        matched[c.text] = true
        preedit = preedit or c.preedit
        local emitted, promoted = 0, 0
        second_page_count = second_page_count or 0
        for idx, item in ipairs(items) do
          if is_circled then
            if idx == 1 then
              if not seen[item] and not queued[item] then
                queued[item] = true
                local ranks = get_base_ranks(keyword)
                local trigger_rank = ranks[keyword] or 1
                ranked[#ranked + 1] = {
                  text = item,
                  preedit = c.preedit,
                  target_rank = math.max(3, trigger_rank + 1),
                  min_visible = 2,
                  kind = "finput_circled",
                }
              end
            elseif not seen[item] and not queued[item] then
              queued[item] = true
              deferred[#deferred + 1] = { item, "finput_circled" }
            end
          elseif emitted < inline_count then
            if not seen[item] then
              emit(item, c.preedit)
              emitted = emitted + 1
            end
          elseif promoted < second_page_count then
            if not seen[item] and not queued[item] then
              queued[item] = true
              after_first_page[#after_first_page + 1] = { item, c.preedit }
              promoted = promoted + 1
            end
          else
            deferred[#deferred + 1] = item
          end
        end
      end
    end
    if visible >= page_size and #after_first_page > 0 then
      flush_after_first_page()
    end
  end

  flush_ranked()
  flush_after_first_page()
  for _, item in ipairs(deferred) do
    if type(item) == "table" then
      emit(item[1], preedit, item[2])
    else
      emit(item, preedit)
    end
  end
end

return {filter = filter}
