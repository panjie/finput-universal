-- Japanese numeral conversions for digit input: fullwidth, positional kanji
-- (二千二十四), legal daiji (弐千弐拾四) and digit-by-digit kanji (二〇二四).
local digits = {}

local kanji = {"〇", "一", "二", "三", "四", "五", "六", "七", "八", "九"}
local daiji = {"零", "壱", "弐", "参", "四", "伍", "六", "七", "八", "九"}
local fullwidth = {[","] = "，"}
local each = {}
for i = 0, 9 do
  fullwidth[tostring(i)] = string.char(0xef, 0xbc, 0x90 + i)
  each[tostring(i)] = kanji[i + 1]
end

function digits.fullwidth(s) return (s:gsub("[%d,]", fullwidth)) end
function digits.each(s) return (s:gsub("%d", each)) end

function digits.with_commas(s)
  if #s <= 3 then return end
  local first = (#s - 1) % 3 + 1
  return s:sub(1, first) .. s:sub(first + 1):gsub("(%d%d%d)", ",%1")
end

-- In automatic compounds, spell bare number pieces as kanji. Do not rewrite
-- lexical entries that already have a conventional spelling, e.g. 1ヶ月間.
function digits.compound_piece(s) return s:match("^%d+$") and digits.each(s) or s end

-- ⓪, ①-⑳, ㉑-㉟, ㊱-㊿; other values have no single circled codepoint.
local circled = {"⓪", "①", "②", "③", "④", "⑤", "⑥", "⑦", "⑧", "⑨", "⑩",
                 "⑪", "⑫", "⑬", "⑭", "⑮", "⑯", "⑰", "⑱", "⑲", "⑳",
                 "㉑", "㉒", "㉓", "㉔", "㉕", "㉖", "㉗", "㉘", "㉙", "㉚",
                 "㉛", "㉜", "㉝", "㉞", "㉟", "㊱", "㊲", "㊳", "㊴", "㊵",
                 "㊶", "㊷", "㊸", "㊹", "㊺", "㊻", "㊼", "㊽", "㊾", "㊿"}
local negative_circled = {"⓿", "❶", "❷", "❸", "❹", "❺", "❻", "❼", "❽", "❾", "❿",
                          "⓫", "⓬", "⓭", "⓮", "⓯", "⓰", "⓱", "⓲", "⓳", "⓴"}
local parenthesized = {"⑴", "⑵", "⑶", "⑷", "⑸", "⑹", "⑺", "⑻", "⑼", "⑽",
                       "⑾", "⑿", "⒀", "⒁", "⒂", "⒃", "⒄", "⒅", "⒆", "⒇"}
local period = {"⒈", "⒉", "⒊", "⒋", "⒌", "⒍", "⒎", "⒏", "⒐", "⒑",
                "⒒", "⒓", "⒔", "⒕", "⒖", "⒗", "⒘", "⒙", "⒚", "⒛"}
local roman_upper = {
  [1]="Ⅰ", [2]="Ⅱ", [3]="Ⅲ", [4]="Ⅳ", [5]="Ⅴ", [6]="Ⅵ",
  [7]="Ⅶ", [8]="Ⅷ", [9]="Ⅸ", [10]="Ⅹ", [11]="Ⅺ", [12]="Ⅻ",
  [50]="Ⅼ", [100]="Ⅽ", [500]="Ⅾ", [1000]="Ⅿ",
}
local roman_lower = {
  [1]="ⅰ", [2]="ⅱ", [3]="ⅲ", [4]="ⅳ", [5]="ⅴ", [6]="ⅵ",
  [7]="ⅶ", [8]="ⅷ", [9]="ⅸ", [10]="ⅹ", [11]="ⅺ", [12]="ⅻ",
  [50]="ⅼ", [100]="ⅽ", [500]="ⅾ", [1000]="ⅿ",
}
local double_circled = {"⓵", "⓶", "⓷", "⓸", "⓹", "⓺", "⓻", "⓼", "⓽", "⓾"}
local parenthesized_kanji = {"㈠", "㈡", "㈢", "㈣", "㈤", "㈥", "㈦", "㈧", "㈨", "㈩"}
local circled_kanji = {"㊀", "㊁", "㊂", "㊃", "㊄", "㊅", "㊆", "㊇", "㊈", "㊉"}
local superscript = {"⁰", "¹", "²", "³", "⁴", "⁵", "⁶", "⁷", "⁸", "⁹"}
local subscript = {"₀", "₁", "₂", "₃", "₄", "₅", "₆", "₇", "₈", "₉"}

local variant_set = {}
for _, list in ipairs({circled, negative_circled, parenthesized, period,
                       roman_upper, roman_lower, double_circled,
                       parenthesized_kanji, circled_kanji, superscript, subscript}) do
  for _, sym in pairs(list) do variant_set[sym] = true end
end

local function parse_exact_uint(s)
  if type(s) == "number" then
    return (s >= 0 and s % 1 == 0) and s or nil
  end
  if type(s) ~= "string" then return nil end
  if s ~= "0" and not s:match("^[1-9]%d*$") then return nil end
  return tonumber(s)
end

function digits.circled(s)
  local n = parse_exact_uint(s)
  if n and n <= 50 then return circled[n + 1] end
end

function digits.variants(s)
  local n = parse_exact_uint(s)
  if not n then return {} end
  local out = {}
  local function add(v) if v then out[#out + 1] = v end end
  if n <= 20 then add(negative_circled[n + 1]) end
  if n >= 1 and n <= 20 then
    add(parenthesized[n])
    add(period[n])
  end
  add(roman_upper[n])
  add(roman_lower[n])
  if n >= 1 and n <= 10 then
    add(double_circled[n])
    add(parenthesized_kanji[n])
    add(circled_kanji[n])
  end
  if n <= 9 then
    add(superscript[n + 1])
    add(subscript[n + 1])
  end
  return out
end

function digits.is_variant(text)
  return text ~= nil and variant_set[text] == true
end

-- Positional notation of one 1..9999 group; the leading 一 of 千/百/十 is
-- omitted, and zero positions are skipped (2005 -> 二千五).
local units4 = {"", "万", "億", "兆", "京"}
local function group4(n, chars, ten)
  local out = {}
  local thousands, hundreds, tens, ones = n // 1000, n % 1000 // 100, n % 100 // 10, n % 10
  if thousands > 0 then out[#out + 1] = (thousands > 1 and chars[thousands + 1] or "") .. "千" end
  if hundreds > 0 then out[#out + 1] = (hundreds > 1 and chars[hundreds + 1] or "") .. "百" end
  if tens > 0 then out[#out + 1] = (tens > 1 and chars[tens + 1] or "") .. ten end
  if ones > 0 then out[#out + 1] = chars[ones + 1] end
  return table.concat(out)
end

local function grouped(s, chars, ten)
  local number = s:gsub("^0+", "")
  if number == "" then return chars[1] end
  local groups = {}
  for i = #number, 1, -4 do groups[#groups + 1] = number:sub(math.max(1, i - 3), i) end
  if #groups > #units4 then return nil end
  local out = {}
  for i = #groups, 1, -1 do
    local n = tonumber(groups[i])
    if n > 0 then out[#out + 1] = group4(n, chars, ten) .. units4[i] end
  end
  return table.concat(out)
end

function digits.kanji(s) return grouped(s, kanji, "十") end
function digits.daiji(s) return grouped(s, daiji, "拾") end

return digits
