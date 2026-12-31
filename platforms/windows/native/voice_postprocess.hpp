#pragma once
#include "common.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace voice {

enum class VoiceCommand { None, Newline, UndoLast, ClearSession };

struct VoicePostProcessOptions {
  bool postProcess = true;
  bool commands = true;
};

using LmScorer = std::function<std::vector<double>(const std::string &contextUtf8,
                                                   const std::vector<std::string> &candidatesUtf8)>;

inline bool isHanChar(wchar_t ch) {
  return (ch >= 0x4E00 && ch <= 0x9FFF) || (ch >= 0x3400 && ch <= 0x4DBF) || ch == 0x3007;
}

inline bool isHiragana(wchar_t ch) { return ch >= 0x3041 && ch <= 0x3096; }
inline bool isKatakana(wchar_t ch) { return ch >= 0x30A1 && ch <= 0x30F6; }

inline std::wstring toSimplifiedChinese(std::wstring_view src) {
  if (src.empty())
    return {};
  int needed = LCMapStringEx(L"zh-CN", LCMAP_SIMPLIFIED_CHINESE, src.data(),
                             static_cast<int>(src.size()), nullptr, 0, nullptr, nullptr, 0);
  if (needed <= 0)
    return std::wstring(src);
  std::wstring out(static_cast<size_t>(needed), L'\0');
  int written = LCMapStringEx(L"zh-CN", LCMAP_SIMPLIFIED_CHINESE, src.data(),
                              static_cast<int>(src.size()), out.data(), needed,
                              nullptr, nullptr, 0);
  if (written <= 0)
    return std::wstring(src);
  out.resize(static_cast<size_t>(written));
  return out;
}

inline std::wstring trimVoiceWhitespace(std::wstring_view s) {
  auto isSpace = [](wchar_t ch) {
    return ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n' || ch == 0x3000;
  };
  while (!s.empty() && isSpace(s.front()))
    s.remove_prefix(1);
  while (!s.empty() && isSpace(s.back()))
    s.remove_suffix(1);
  return std::wstring(s);
}

inline VoiceCommand detectVoiceCommand(std::wstring_view raw) {
  auto isTrim = [](wchar_t ch) {
    return ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n' || ch == 0x3000 ||
           ch == L'。' || ch == L'！' || ch == L'？' || ch == L'、' || ch == L'，' ||
           ch == L'.' || ch == L'!' || ch == L'?' || ch == L',' || ch == L'…';
  };
  while (!raw.empty() && isTrim(raw.front()))
    raw.remove_prefix(1);
  while (!raw.empty() && isTrim(raw.back()))
    raw.remove_suffix(1);
  if (raw.empty() || raw.size() > 24)
    return VoiceCommand::None;

  std::wstring norm;
  norm.reserve(raw.size());
  for (wchar_t ch : raw) {
    if (ch >= L'A' && ch <= L'Z')
      norm.push_back(static_cast<wchar_t>(ch - L'A' + L'a'));
    else
      norm.push_back(ch);
  }
  if (norm == L"换行" || norm == L"另起一行" || norm == L"回车" ||
      norm == L"改行" || norm == L"かいぎょう" ||
      norm == L"new line" || norm == L"newline")
    return VoiceCommand::Newline;
  if (norm == L"撤回上一句" || norm == L"撤销上一句" || norm == L"删除上一句" ||
      norm == L"删掉上一句" || norm == L"取り消し" || norm == L"とりけし" ||
      norm == L"前の文を取り消し" || norm == L"前の文を削除" ||
      norm == L"undo last" || norm == L"delete last")
    return VoiceCommand::UndoLast;
  if (norm == L"清空本次" || norm == L"全部撤销" || norm == L"重新说" ||
      norm == L"やり直し" || norm == L"やりなおし" || norm == L"全部取り消し" ||
      norm == L"clear all")
    return VoiceCommand::ClearSession;
  return VoiceCommand::None;
}

namespace detail {

inline bool isPauseDelim(wchar_t ch) {
  return ch == L'，' || ch == L'、' || ch == L',' || ch == L' ' || ch == 0x3000;
}

inline int zhDigitValue(wchar_t ch) {
  switch (ch) {
  case L'零': case L'〇': return 0;
  case L'一': return 1;
  case L'二': case L'两': return 2;
  case L'三': return 3;
  case L'四': return 4;
  case L'五': return 5;
  case L'六': return 6;
  case L'七': return 7;
  case L'八': return 8;
  case L'九': return 9;
  default: return -1;
  }
}

// Parse small spoken Chinese integers 0..100 (for dates and percentages).
inline int parseZhInt(std::wstring_view s) {
  if (s.empty())
    return -1;
  if (s == L"百" || s == L"一百")
    return 100;
  if (s.size() == 1) {
    if (s[0] == L'十')
      return 10;
    return zhDigitValue(s[0]);
  }
  if (s.size() == 2 && s[0] == L'十') {
    int ones = zhDigitValue(s[1]);
    return ones >= 1 ? 10 + ones : -1;
  }
  if (s.size() == 2 && s[1] == L'十') {
    int tens = zhDigitValue(s[0]);
    return tens >= 1 ? tens * 10 : -1;
  }
  if (s.size() == 3 && s[1] == L'十') {
    int tens = zhDigitValue(s[0]);
    int ones = zhDigitValue(s[2]);
    return (tens >= 1 && ones >= 1) ? tens * 10 + ones : -1;
  }
  // Digit-by-digit form like "二零" -> 20
  if (s.size() <= 3) {
    int val = 0;
    for (wchar_t ch : s) {
      int d = zhDigitValue(ch);
      if (d < 0)
        return -1;
      val = val * 10 + d;
    }
    return val;
  }
  return -1;
}

inline bool parseZhPercentNumber(std::wstring_view s, std::wstring &out) {
  if (s.empty())
    return false;
  size_t dot = s.find(L'点');
  std::wstring_view intPart = dot == std::wstring_view::npos ? s : s.substr(0, dot);
  int iv = parseZhInt(intPart);
  if (iv < 0 || iv > 1000)
    return false;
  out = std::to_wstring(iv);
  if (dot != std::wstring_view::npos) {
    std::wstring_view frac = s.substr(dot + 1);
    if (frac.empty() || frac.size() > 4)
      return false;
    out.push_back(L'.');
    for (wchar_t ch : frac) {
      int d = zhDigitValue(ch);
      if (d < 0)
        return false;
      out.push_back(static_cast<wchar_t>(L'0' + d));
    }
  }
  return true;
}

inline int maxDaysInMonth(int month, int year = 0) {
  static constexpr int kDays[] = {0, 31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (month < 1 || month > 12)
    return 0;
  if (month == 2 && year > 0) {
    const bool leap = (year % 4 == 0 && (year % 100 != 0 || year % 400 == 0));
    return leap ? 29 : 28;
  }
  return kDays[month];
}

inline std::wstring romajiToHiragana(std::string_view rom) {
  // Full parity with lua/finput_kana.lua + lua/finput_japanese.lua aliases.
  static const std::unordered_map<std::string, std::wstring> multi = {
      {"xtsu", L"っ"}, {"ltsu", L"っ"}, {"_tsu", L"っ"},
      {"kya", L"きゃ"}, {"kyu", L"きゅ"}, {"kyo", L"きょ"},
      {"gya", L"ぎゃ"}, {"gyu", L"ぎゅ"}, {"gyo", L"ぎょ"},
      {"sha", L"しゃ"}, {"shu", L"しゅ"}, {"sho", L"しょ"}, {"she", L"しぇ"},
      {"sya", L"しゃ"}, {"syu", L"しゅ"}, {"syo", L"しょ"}, {"sye", L"しぇ"},
      {"cha", L"ちゃ"}, {"chu", L"ちゅ"}, {"cho", L"ちょ"}, {"che", L"ちぇ"},
      {"tya", L"ちゃ"}, {"tyu", L"ちゅ"}, {"tyo", L"ちょ"}, {"tye", L"ちぇ"},
      {"nya", L"にゃ"}, {"nyu", L"にゅ"}, {"nyo", L"にょ"},
      {"hya", L"ひゃ"}, {"hyu", L"ひゅ"}, {"hyo", L"ひょ"},
      {"mya", L"みゃ"}, {"myu", L"みゅ"}, {"myo", L"みょ"},
      {"rya", L"りゃ"}, {"ryu", L"りゅ"}, {"ryo", L"りょ"},
      {"bya", L"びゃ"}, {"byu", L"びゅ"}, {"byo", L"びょ"},
      {"pya", L"ぴゃ"}, {"pyu", L"ぴゅ"}, {"pyo", L"ぴょ"},
      {"dya", L"ぢゃ"}, {"dyu", L"ぢゅ"}, {"dyo", L"ぢょ"},
      {"jya", L"じゃ"}, {"jyu", L"じゅ"}, {"jyo", L"じょ"}, {"jye", L"じぇ"},
      {"zya", L"じゃ"}, {"zyu", L"じゅ"}, {"zyo", L"じょ"}, {"zye", L"じぇ"},
      {"tsa", L"つぁ"}, {"tsi", L"つぃ"}, {"tse", L"つぇ"}, {"tso", L"つぉ"},
      {"thi", L"てぃ"}, {"dhi", L"でぃ"}, {"twu", L"とぅ"}, {"dwu", L"どぅ"},
      {"who", L"うぉ"}, {"whi", L"うぃ"}, {"whe", L"うぇ"},
      {"xya", L"ゃ"},  {"xyu", L"ゅ"},  {"xyo", L"ょ"},  {"xtu", L"っ"},
      {"lya", L"ゃ"},  {"lyu", L"ゅ"},  {"lyo", L"ょ"},  {"ltu", L"っ"},
      {"_ya", L"ゃ"},  {"_yu", L"ゅ"},  {"_yo", L"ょ"},  {"_tu", L"っ"},
      {"shi", L"し"},  {"chi", L"ち"},  {"tsu", L"つ"},
      {"ja", L"じゃ"}, {"ju", L"じゅ"}, {"jo", L"じょ"}, {"je", L"じぇ"},
      {"fa", L"ふぁ"}, {"fi", L"ふぃ"}, {"fe", L"ふぇ"}, {"fo", L"ふぉ"},
      {"va", L"ゔぁ"}, {"vi", L"ゔぃ"}, {"ve", L"ゔぇ"}, {"vo", L"ゔぉ"},
      {"wi", L"うぃ"}, {"we", L"うぇ"}, {"ye", L"いぇ"}, {"vu", L"ゔ"},
      {"ti", L"ち"},   {"tu", L"つ"},   {"si", L"し"},   {"zi", L"じ"},   {"hu", L"ふ"},
      {"xa", L"ぁ"},   {"xi", L"ぃ"},   {"xu", L"ぅ"},   {"xe", L"ぇ"},   {"xo", L"ぉ"},
      {"la", L"ぁ"},   {"li", L"ぃ"},   {"lu", L"ぅ"},   {"le", L"ぇ"},   {"lo", L"ぉ"},
      {"_a", L"ぁ"},   {"_i", L"ぃ"},   {"_u", L"ぅ"},   {"_e", L"ぇ"},   {"_o", L"ぉ"},
      {"nn", L"ん"},   {"n'", L"ん"},   {"xn", L"ん"},
  };
  static const std::unordered_map<std::string, std::wstring> singles = {
      {"a", L"あ"},  {"i", L"い"},  {"u", L"う"},  {"e", L"え"},  {"o", L"お"},
      {"ka", L"か"}, {"ki", L"き"}, {"ku", L"く"}, {"ke", L"け"}, {"ko", L"こ"},
      {"sa", L"さ"}, {"su", L"す"}, {"se", L"せ"}, {"so", L"そ"}, {"ta", L"た"},
      {"te", L"て"}, {"to", L"と"}, {"na", L"な"}, {"ni", L"に"}, {"nu", L"ぬ"},
      {"ne", L"ね"}, {"no", L"の"}, {"ha", L"は"}, {"hi", L"ひ"}, {"fu", L"ふ"},
      {"he", L"へ"}, {"ho", L"ほ"}, {"ma", L"ま"}, {"mi", L"み"}, {"mu", L"む"},
      {"me", L"め"}, {"mo", L"も"}, {"ya", L"や"}, {"yu", L"ゆ"}, {"yo", L"よ"},
      {"ra", L"ら"}, {"ri", L"り"}, {"ru", L"る"}, {"re", L"れ"}, {"ro", L"ろ"},
      {"wa", L"わ"}, {"wo", L"を"}, {"ga", L"が"}, {"gi", L"ぎ"}, {"gu", L"ぐ"},
      {"ge", L"げ"}, {"go", L"ご"}, {"za", L"ざ"}, {"ji", L"じ"}, {"zu", L"ず"},
      {"ze", L"ぜ"}, {"zo", L"ぞ"}, {"da", L"だ"}, {"di", L"ぢ"}, {"du", L"づ"},
      {"de", L"で"}, {"do", L"ど"}, {"ba", L"ば"}, {"bi", L"び"}, {"bu", L"ぶ"},
      {"be", L"べ"}, {"bo", L"ぼ"}, {"pa", L"ぱ"}, {"pi", L"ぴ"}, {"pu", L"ぷ"},
      {"pe", L"ぺ"}, {"po", L"ぽ"}, {"-", L"ー"},
  };
  std::wstring out;
  size_t i = 0;
  while (i < rom.size()) {
    if ((i + 1 < rom.size() && rom[i] == rom[i + 1] && rom[i] != 'a' && rom[i] != 'i' &&
         rom[i] != 'u' && rom[i] != 'e' && rom[i] != 'o' && rom[i] != 'n' && rom[i] != '-') ||
        (i + 2 < rom.size() && rom.compare(i, 3, "tch") == 0)) {
      out.push_back(L'っ');
      ++i;
      continue;
    }
    bool matched = false;
    for (size_t len : {size_t(4), size_t(3), size_t(2), size_t(1)}) {
      if (i + len > rom.size())
        continue;
      std::string piece(rom.substr(i, len));
      auto it = multi.find(piece);
      if (it != multi.end()) {
        out += it->second;
        i += len;
        matched = true;
        break;
      }
      auto it2 = singles.find(piece);
      if (it2 != singles.end()) {
        out += it2->second;
        i += len;
        matched = true;
        break;
      }
    }
    if (!matched) {
      if (rom[i] == 'n') {
        out.push_back(L'ん');
        ++i;
      } else {
        return {};
      }
    }
  }
  return out;
}

inline std::wstring hiraganaToKatakana(std::wstring_view hira) {
  std::wstring out;
  out.reserve(hira.size());
  for (wchar_t ch : hira)
    out.push_back(isHiragana(ch) ? static_cast<wchar_t>(ch + 0x60) : ch);
  return out;
}

inline std::string fuzzyPinyinKey(std::string_view py) {
  std::string s(py);
  if (s.size() >= 2 && (s[0] == 'z' || s[0] == 'c' || s[0] == 's') && s[1] == 'h')
    s.erase(1, 1);
  if (!s.empty() && s[0] == 'l')
    s[0] = 'n';
  if (s.size() >= 3 && s.compare(s.size() - 3, 3, "ing") == 0)
    s.pop_back();
  else if (s.size() >= 3 && s.compare(s.size() - 3, 3, "eng") == 0)
    s.pop_back();
  return s;
}

} // namespace detail

// Conservative filler removal and hesitation-stutter cleanup.
inline std::wstring stripVoiceFillers(std::wstring_view input) {
  std::wstring text = trimVoiceWhitespace(input);
  if (text.empty())
    return text;

  static const std::array<std::wstring_view, 16> leadingFillers = {
      L"然后的话", L"就是说", L"那个", L"嗯", L"呃", L"额", L"啊", L"唉", L"哦",
      L"えーと", L"えっと", L"あのー", L"あのう", L"うーん", L"えー", L"まあ"};

  // Strip leading pause-bounded fillers only when real text follows.
  bool changed = true;
  while (changed) {
    changed = false;
    for (auto filler : leadingFillers) {
      if (text.size() > filler.size() + 1 &&
          text.compare(0, filler.size(), filler) == 0 &&
          detail::isPauseDelim(text[filler.size()])) {
        size_t next = filler.size() + 1;
        while (next < text.size() && detail::isPauseDelim(text[next]))
          ++next;
        if (next < text.size()) {
          text.erase(0, next);
          changed = true;
          break;
        }
      }
    }
  }

  // Strip mid-sentence comma-isolated fillers: "，那个，" -> "，"
  static const std::array<std::wstring_view, 11> midFillers = {
      L"就是说", L"那个", L"嗯", L"呃", L"额", L"啊",
      L"えーと", L"えっと", L"あのー", L"あのう", L"えー"};
  for (auto filler : midFillers) {
    size_t pos = 0;
    while (pos < text.size()) {
      size_t found = text.find(filler, pos);
      if (found == std::wstring::npos)
        break;
      size_t after = found + filler.size();
      if (found > 0 && after < text.size() &&
          (text[found - 1] == L'，' || text[found - 1] == L'、') &&
          (text[after] == L'，' || text[after] == L'、')) {
        text.erase(found, filler.size() + 1);
      } else {
        pos = after;
      }
    }
  }

  // Collapse 3+ consecutive stuttered single hesitation characters ("我我我觉得" -> "我觉得").
  static constexpr std::wstring_view stutterChars = L"我你他她它这那就是在有会要能对嗯呃额啊";
  std::wstring dedup;
  dedup.reserve(text.size());
  for (size_t i = 0; i < text.size();) {
    size_t j = i + 1;
    while (j < text.size() && text[j] == text[i])
      ++j;
    if (j - i >= 3 && stutterChars.find(text[i]) != std::wstring_view::npos) {
      dedup.push_back(text[i]);
    } else {
      dedup.append(text, i, j - i);
    }
    i = j;
  }
  return trimVoiceWhitespace(dedup);
}

// Enhanced Chinese ITN (4-digit spoken years, spoken dates, spoken percentages) and punctuation cleanup.
inline std::wstring normalizeVoiceText(std::wstring_view input) {
  std::wstring s(input);
  if (s.empty())
    return s;

  // 1. Spoken 4-digit years: 二零二六年 / 一九九九年 -> 2026年 / 1999年
  for (size_t i = 0; i + 5 <= s.size(); ++i) {
    if (s[i + 4] == L'年' && (s[i] == L'一' || s[i] == L'二')) {
      int d0 = detail::zhDigitValue(s[i]);
      int d1 = detail::zhDigitValue(s[i + 1]);
      int d2 = detail::zhDigitValue(s[i + 2]);
      int d3 = detail::zhDigitValue(s[i + 3]);
      if ((d0 == 1 && d1 == 9) || (d0 == 2 && d1 == 0)) {
        if (d2 >= 0 && d3 >= 0) {
          std::wstring digits;
          digits.push_back(static_cast<wchar_t>(L'0' + d0));
          digits.push_back(static_cast<wchar_t>(L'0' + d1));
          digits.push_back(static_cast<wchar_t>(L'0' + d2));
          digits.push_back(static_cast<wchar_t>(L'0' + d3));
          s.replace(i, 4, digits);
          i += 4;
        }
      }
    }
  }

  // 2. Spoken Chinese percentages: 百分之五十 -> 50%, 百分之九十九点五 -> 99.5%
  for (size_t pos = 0;;) {
    size_t idx = s.find(L"百分之", pos);
    if (idx == std::wstring::npos)
      break;
    size_t start = idx + 3;
    size_t end = start;
    while (end < s.size()) {
      wchar_t ch = s[end];
      if (detail::zhDigitValue(ch) >= 0 || ch == L'十' || ch == L'百' || ch == L'点')
        ++end;
      else
        break;
    }
    std::wstring num;
    if (end > start && detail::parseZhPercentNumber(std::wstring_view(s).substr(start, end - start), num)) {
      num.push_back(L'%');
      s.replace(idx, end - idx, num);
      pos = idx + num.size();
    } else {
      pos = start;
    }
  }

  // 3. Spoken Chinese dates: 十二月六日 / 十月一号 -> 12月6日 / 10月1号
  auto isZhNumChar = [](wchar_t ch) {
    return detail::zhDigitValue(ch) >= 0 || ch == L'十' || ch == L'百' ||
           ch == L'千' || ch == L'万';
  };
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] != L'月' || i == 0 || i + 2 > s.size())
      continue;
    size_t mStart = i;
    while (mStart > 0 && isZhNumChar(s[mStart - 1]))
      --mStart;
    if (mStart == i)
      continue;
    int month = detail::parseZhInt(std::wstring_view(s).substr(mStart, i - mStart));
    if (month < 1 || month > 12)
      continue;
    size_t dStart = i + 1;
    size_t dEnd = dStart;
    while (dEnd < s.size() && isZhNumChar(s[dEnd]))
      ++dEnd;
    if (dEnd == dStart || dEnd >= s.size() || (s[dEnd] != L'日' && s[dEnd] != L'号'))
      continue;
    int day = detail::parseZhInt(std::wstring_view(s).substr(dStart, dEnd - dStart));
    int year = 0;
    if (mStart >= 5 && s[mStart - 1] == L'年' &&
        s[mStart - 5] >= L'0' && s[mStart - 5] <= L'9' &&
        s[mStart - 4] >= L'0' && s[mStart - 4] <= L'9' &&
        s[mStart - 3] >= L'0' && s[mStart - 3] <= L'9' &&
        s[mStart - 2] >= L'0' && s[mStart - 2] <= L'9') {
      year = (s[mStart - 5] - L'0') * 1000 + (s[mStart - 4] - L'0') * 100 +
             (s[mStart - 3] - L'0') * 10 + (s[mStart - 2] - L'0');
    }
    if (day < 1 || day > detail::maxDaysInMonth(month, year))
      continue;
    std::wstring rep = std::to_wstring(month) + L"月" + std::to_wstring(day) + s[dEnd];
    s.replace(mStart, dEnd - mStart + 1, rep);
    i = mStart + rep.size() - 1;
  }

  // 4. Clean duplicate punctuation and stray leading punctuation.
  std::wstring cleaned;
  cleaned.reserve(s.size());
  for (wchar_t ch : s) {
    if (!cleaned.empty() && ch == cleaned.back() &&
        (ch == L'，' || ch == L'。' || ch == L'、' || ch == L','))
      continue;
    cleaned.push_back(ch);
  }
  while (!cleaned.empty() &&
         (cleaned.front() == L'，' || cleaned.front() == L'、' || cleaned.front() == L','))
    cleaned.erase(0, 1);
  return trimVoiceWhitespace(cleaned);
}

// Personal & IT/AI lexicon for offline homophone correction on finalized voice utterances.
class VoiceLexicon {
public:
  struct Entry {
    std::wstring text;
    bool isCustom = false;
    size_t chars = 0;
    bool builtIn = false;
  };

private:
  std::unordered_map<wchar_t, std::vector<std::string>> charPinyins;
  std::unordered_map<std::string, std::vector<Entry>> zhByPinyin;
  std::unordered_map<std::string, std::vector<Entry>> zhByFuzzy;
  std::unordered_map<std::wstring, std::wstring> jaByKana;
  struct Hotword {
    std::string text;
    unsigned languages = 0;
    uint64_t uses = 0, lastUse = 0;
  };
  std::vector<Hotword> customHotwords;
  std::unordered_map<std::string, size_t> hotwordIndex;
  uint64_t useSequence = 0;
  bool baseLoaded = false;
  uint64_t optionsStamp = 0, deletionStamp = 0;

  static uint64_t fileStamp(const fs::path &p) {
    WIN32_FILE_ATTRIBUTE_DATA attr{};
    if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &attr))
      return 0;
    ULARGE_INTEGER t{};
    t.LowPart = attr.ftLastWriteTime.dwLowDateTime;
    t.HighPart = attr.ftLastWriteTime.dwHighDateTime;
    return t.QuadPart ^ (static_cast<uint64_t>(attr.nFileSizeLow) << 1);
  }

  void registerZhWord(std::string_view flatPinyin, const std::wstring &text, bool isCustom,
                      const std::vector<std::string> &syllables = {}) {
    if (flatPinyin.empty() || text.size() < 2 || text.size() > 6)
      return;
    for (wchar_t ch : text)
      if (!isHanChar(ch))
        return;
    std::string key(flatPinyin);
    auto &list = zhByPinyin[key];
    for (auto &existing : list) {
      if (existing.text == text) {
        existing.builtIn |= !isCustom;
        existing.isCustom |= isCustom;
        return;
      }
    }
    Entry entry{text, isCustom, text.size(), !isCustom};
    if (isCustom)
      list.insert(list.begin(), entry);
    else
      list.push_back(entry);

    if (text.size() >= 3 && !syllables.empty()) {
      std::string fkey;
      for (const auto &syl : syllables)
        fkey += detail::fuzzyPinyinKey(syl);
      if (!fkey.empty() && fkey != key) {
        auto &flist = zhByFuzzy[fkey];
        if (std::none_of(flist.begin(), flist.end(), [&](const Entry &e) { return e.text == text; }))
          flist.push_back(entry);
      }
    }
  }

  void loadBaseDictionaries(const fs::path &dataDir) {
    if (baseLoaded)
      return;
    baseLoaded = true;

    // 1. Single-character pinyin readings from finput_zh_zi.dict.yaml (fallback to luna_pinyin.dict.yaml).
    {
      fs::path ziPath = dataDir / L"finput_zh_zi.dict.yaml";
      if (!fs::exists(ziPath))
        ziPath = dataDir / L"luna_pinyin.dict.yaml";
      std::ifstream in(ziPath, std::ios::binary);
      std::string line;
      bool body = false;
      std::unordered_map<wchar_t, std::vector<std::pair<double, std::string>>> weighted;
      while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r')
          line.pop_back();
        if (!body) {
          if (line == "...")
            body = true;
          continue;
        }
        auto t1 = line.find('\t');
        if (t1 == std::string::npos)
          continue;
        std::wstring text = wide(line.substr(0, t1).c_str());
        if (text.size() != 1 || !isHanChar(text[0]))
          continue;
        auto t2 = line.find('\t', t1 + 1);
        std::string code = t2 == std::string::npos ? line.substr(t1 + 1)
                                                   : line.substr(t1 + 1, t2 - t1 - 1);
        if (code.empty() || code.find(' ') != std::string::npos)
          continue;
        double w = 1.0;
        if (t2 != std::string::npos) {
          try {
            w = std::stod(line.substr(t2 + 1));
          } catch (...) {
          }
        }
        auto &vec = weighted[text[0]];
        bool seen = false;
        for (auto &p : vec) {
          if (p.second == code) {
            p.first = std::max(p.first, w);
            seen = true;
            break;
          }
        }
        if (!seen)
          vec.emplace_back(w, std::move(code));
      }
      for (auto &[ch, vec] : weighted) {
        std::sort(vec.begin(), vec.end(),
                  [](const auto &a, const auto &b) { return a.first > b.first; });
        auto &out = charPinyins[ch];
        for (size_t i = 0; i < std::min<size_t>(3, vec.size()); ++i)
          out.push_back(vec[i].second);
      }
    }

    // 2. Curated IT/AI Chinese lexicon from finput_zh_it.dict.yaml (converted to Simplified).
    {
      std::ifstream in(dataDir / L"finput_zh_it.dict.yaml", std::ios::binary);
      std::string line;
      bool body = false;
      while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r')
          line.pop_back();
        if (!body) {
          if (line == "...")
            body = true;
          continue;
        }
        if (line.empty() || line[0] == '#')
          continue;
        auto t1 = line.find('\t');
        if (t1 == std::string::npos)
          continue;
        auto t2 = line.find('\t', t1 + 1);
        std::wstring simp = toSimplifiedChinese(wide(line.substr(0, t1).c_str()));
        std::string rawCode = t2 == std::string::npos ? line.substr(t1 + 1)
                                                      : line.substr(t1 + 1, t2 - t1 - 1);
        std::string flat;
        std::vector<std::string> syls;
        size_t pos = 0;
        while (pos < rawCode.size()) {
          while (pos < rawCode.size() && rawCode[pos] == ' ')
            ++pos;
          size_t end = rawCode.find(' ', pos);
          if (end == std::string::npos)
            end = rawCode.size();
          if (end > pos) {
            std::string syl = rawCode.substr(pos, end - pos);
            flat += syl;
            syls.push_back(std::move(syl));
          }
          pos = end;
        }
        if (syls.size() == simp.size())
          registerZhWord(flat, simp, false, syls);
      }
    }
  }

  void reloadCustomWords(const fs::path &profileDir) {
    const fs::path optionsPath = profileDir / L"finput_options.yaml";
    const uint64_t stamp = fileStamp(optionsPath);
    const auto logPath = profileDir / L"finput_deleted_words.log";
    const auto deletedStamp = fileStamp(logPath);
    if (stamp == optionsStamp && deletedStamp == deletionStamp)
      return;
    optionsStamp = stamp;
    deletionStamp = deletedStamp;
    std::set<std::string> deleted;
    std::ifstream log(logPath, std::ios::binary);
    for (std::string row; std::getline(log, row); ) {
      if (!row.empty() && row.back() == '\r') row.pop_back();
      deleted.insert(row);
    }

    // Remove previous custom entries while retaining built-in IT entries.
    auto purgeCustom = [](std::unordered_map<std::string, std::vector<Entry>> &map) {
      for (auto it = map.begin(); it != map.end();) {
        auto &v = it->second;
        for (auto &entry : v)
          if (entry.builtIn) entry.isCustom = false;
        v.erase(std::remove_if(v.begin(), v.end(), [](const Entry &e) { return e.isCustom; }), v.end());
        if (v.empty())
          it = map.erase(it);
        else
          ++it;
      }
    };
    purgeCustom(zhByPinyin);
    purgeCustom(zhByFuzzy);
    jaByKana.clear();
    customHotwords.clear();
    hotwordIndex.clear();

    std::ifstream in(optionsPath, std::ios::binary);
    if (!in)
      return;
    enum class Sec { None, Chinese, Japanese };
    Sec sec = Sec::None;
    // Profile.WordPatch emits parallel word/version lists. Missing versions
    // denote the initial registration ("0"), including in older profiles.
    using Group = std::pair<Sec, std::string>;
    std::map<Group, std::vector<std::string>> words, versions;
    std::string line;
    while (std::getline(in, line)) {
      if (!line.empty() && line.back() == '\r')
        line.pop_back();
      if (line == "chinese:") {
        sec = Sec::Chinese;
        continue;
      }
      if (line == "japanese:") {
        sec = Sec::Japanese;
        continue;
      }
      if (!line.empty() && line[0] != ' ') {
        sec = Sec::None;
        continue;
      }
      if (sec == Sec::None)
        continue;
      constexpr std::string_view versionPrefix = "  finput_word_versions/";
      bool version = line.compare(0, versionPrefix.size(), versionPrefix) == 0;
      const std::string_view prefix = version ? versionPrefix : "  finput_words/";
      if (line.compare(0, prefix.size(), prefix) != 0)
        continue;
      size_t colon = line.find(':', prefix.size());
      if (colon == std::string::npos)
        continue;
      std::string reading = line.substr(prefix.size(), colon - prefix.size());
      size_t lb = line.find('[', colon);
      size_t rb = line.rfind(']');
      if (lb == std::string::npos || rb == std::string::npos || rb <= lb)
        continue;
      // Parse single-quoted YAML items: ['word1', 'word2']
      size_t p = lb + 1;
      while (p < rb) {
        size_t q1 = line.find('\'', p);
        if (q1 == std::string::npos || q1 >= rb)
          break;
        std::string item;
        size_t q = q1 + 1;
        while (q < rb) {
          if (line[q] == '\'') {
            if (q + 1 < rb && line[q + 1] == '\'') {
              item.push_back('\'');
              q += 2;
              continue;
            }
            break;
          }
          item.push_back(line[q++]);
        }
        p = q + 1;
        if (!item.empty())
          (version ? versions : words)[{sec, reading}].push_back(std::move(item));
      }
    }
    for (const auto &[group, values] : words) {
      const bool ja = group.first == Sec::Japanese;
      const auto &ids = versions[group];
      for (size_t i = 0; i < values.size(); ++i) {
        const std::string id = i < ids.size() ? ids[i] : "0";
        if (!deleted.count(id + (ja ? "\tja\t" : "\tzh\t") + group.second + "\t" + values[i]))
          addCustomWord(ja, group.second, wide(values[i].c_str()));
      }
    }
  }

  void collectPinyinCombos(std::wstring_view span, bool fuzzy,
                           std::vector<std::string> &out) const {
    out.clear();
    out.emplace_back();
    for (wchar_t ch : span) {
      auto it = charPinyins.find(ch);
      if (it == charPinyins.end() || it->second.empty()) {
        out.clear();
        return;
      }
      std::vector<std::string> next;
      const size_t maxReadings = std::min<size_t>(2, it->second.size());
      for (const auto &prefix : out) {
        for (size_t r = 0; r < maxReadings; ++r) {
          std::string piece = fuzzy ? detail::fuzzyPinyinKey(it->second[r]) : it->second[r];
          std::string combined = prefix + piece;
          if (std::find(next.begin(), next.end(), combined) == next.end())
            next.push_back(std::move(combined));
          if (next.size() >= 8)
            break;
        }
        if (next.size() >= 8)
          break;
      }
      out = std::move(next);
    }
  }

public:
  void ensureLoaded(const fs::path &homeDir, const fs::path &profileDir) {
    loadBaseDictionaries(homeDir / L"data");
    reloadCustomWords(profileDir);
  }

  void addCharPinyin(wchar_t ch, std::string py) {
    auto &vec = charPinyins[ch];
    if (std::find(vec.begin(), vec.end(), py) == vec.end())
      vec.push_back(std::move(py));
  }

  void addItWord(std::string_view flatPinyin, const std::wstring &text,
                 const std::vector<std::string> &syllables = {}) {
    registerZhWord(flatPinyin, text, false, syllables);
  }

  void addCustomWord(bool japanese, std::string_view reading, const std::wstring &text) {
    if (text.size() >= 2) {
      std::string utf8 = narrow(text);
      const bool safe = !utf8.empty() && utf8.find(',') == std::string::npos &&
                        utf8.find('<') == std::string::npos && utf8.find('>') == std::string::npos &&
                        utf8.find('\r') == std::string::npos && utf8.find('\n') == std::string::npos;
      if (safe && utf8.size() <= 128 && utf8.find('\0') == std::string::npos) {
        auto [it, inserted] = hotwordIndex.emplace(utf8, customHotwords.size());
        if (inserted) customHotwords.push_back({std::move(utf8)});
        customHotwords[it->second].languages |= japanese ? 2u : 1u;
      }
    }
    if (japanese) {
      std::wstring hira = detail::romajiToHiragana(reading);
      if (hira.size() >= 3 && text != hira) {
        jaByKana[hira] = text;
        std::wstring kata = detail::hiraganaToKatakana(hira);
        if (kata != text)
          jaByKana[kata] = text;
      }
      return;
    }
    std::string flat;
    for (char c : reading)
      if (c >= 'a' && c <= 'z')
        flat.push_back(c);
    // Derive approximate per-char syllables if character table is available.
    std::vector<std::string> syls;
    if (text.size() >= 3) {
      bool allFound = true;
      for (wchar_t ch : text) {
        auto it = charPinyins.find(ch);
        if (it == charPinyins.end() || it->second.empty()) {
          allFound = false;
          break;
        }
        syls.push_back(it->second.front());
      }
      if (!allFound)
        syls.clear();
    }
    registerZhWord(flat, text, true, syls);
  }

  // Retain only aggregate matches for registered words in this worker.
  void noteHotwordUsage(std::wstring_view text) {
    if (customHotwords.empty()) return;
    const auto utf8 = narrow(text);
    ++useSequence;
    for (auto &word : customHotwords) {
      if (utf8.find(word.text) != std::string::npos) {
        ++word.uses;
        word.lastUse = useSequence;
      }
    }
  }

  std::string customHotwordsCsv(size_t maxBytes = 128, std::string_view language = "auto",
                               bool activeJapanese = false) const {
    const unsigned preferred = language == "ja" || (language == "auto" && activeJapanese) ? 2u : 1u;
    std::vector<const Hotword *> ranked;
    for (const auto &word : customHotwords) {
      if (language == "auto" || (language != "en" && (word.languages & preferred)) ||
          (language == "en" && word.text.find_first_not_of(
              "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 -_") == std::string::npos))
        ranked.push_back(&word);
    }
    std::stable_sort(ranked.begin(), ranked.end(), [preferred](auto a, auto b) {
      if ((a->languages & preferred) != (b->languages & preferred))
        return (a->languages & preferred) != 0;
      if (a->uses != b->uses) return a->uses > b->uses;
      return a->lastUse > b->lastUse;
    });
    std::string csv;
    size_t words = 0;
    for (const auto *item : ranked) {
      const auto &word = item->text;
      const size_t need = word.size() + (csv.empty() ? 0 : 1);
      if (csv.size() + need > maxBytes)
        continue;
      if (!csv.empty())
        csv.push_back(',');
      csv += word;
      if (++words == 20) break;
    }
    return csv;
  }

  std::wstring applyHomophoneBiasing(std::wstring_view input, const LmScorer &scorer) const {
    std::wstring text(input);
    if (text.size() < 2)
      return text;

    // 1. Japanese custom-word kana replacement (exact 3+ kana spans, longest key first).
    if (!jaByKana.empty()) {
      bool hasKana = false;
      for (wchar_t ch : text) {
        if ((ch >= 0x3041 && ch <= 0x3096) || (ch >= 0x30A1 && ch <= 0x30FA)) {
          hasKana = true;
          break;
        }
      }
      if (hasKana) {
        std::vector<const std::pair<const std::wstring, std::wstring> *> ordered;
        ordered.reserve(jaByKana.size());
        for (const auto &kv : jaByKana)
          ordered.push_back(&kv);
        std::sort(ordered.begin(), ordered.end(), [](const auto *a, const auto *b) {
          if (a->first.size() != b->first.size())
            return a->first.size() > b->first.size();
          return a->first < b->first;
        });
        for (const auto *kv : ordered) {
          const auto &kana = kv->first;
          const auto &surface = kv->second;
          size_t pos = 0;
          while ((pos = text.find(kana, pos)) != std::wstring::npos) {
            text.replace(pos, kana.size(), surface);
            pos += surface.size();
          }
        }
      }
    }

    if (zhByPinyin.empty() || charPinyins.empty())
      return text;

    // 2. Chinese sliding-window homophone replacement (longest match first, 6..2 Han chars).
    std::array<std::vector<std::string>, 7> exactCombos;
    std::array<std::vector<std::string>, 7> fuzzyCombos;
    std::vector<std::string> nextStep;
    auto buildIncremental = [&](size_t startPos, size_t maxLen, bool fuzzy,
                                std::array<std::vector<std::string>, 7> &levels) {
      levels[0].assign(1, std::string{});
      for (size_t len = 1; len <= maxLen; ++len) {
        levels[len].clear();
        if (levels[len - 1].empty())
          continue;
        auto it = charPinyins.find(text[startPos + len - 1]);
        if (it == charPinyins.end() || it->second.empty())
          continue;
        const size_t maxReadings = std::min<size_t>(2, it->second.size());
        nextStep.clear();
        for (const auto &prefix : levels[len - 1]) {
          for (size_t r = 0; r < maxReadings; ++r) {
            std::string piece = fuzzy ? detail::fuzzyPinyinKey(it->second[r]) : it->second[r];
            std::string combined = prefix + piece;
            if (std::find(nextStep.begin(), nextStep.end(), combined) == nextStep.end())
              nextStep.push_back(std::move(combined));
            if (nextStep.size() >= 8)
              break;
          }
          if (nextStep.size() >= 8)
            break;
        }
        levels[len].swap(nextStep);
      }
    };

    size_t i = 0;
    while (i < text.size()) {
      if (!isHanChar(text[i])) {
        ++i;
        continue;
      }
      size_t runEnd = i;
      while (runEnd < text.size() && isHanChar(text[runEnd]))
        ++runEnd;

      // Scan within this Han run.
      size_t pos = i;
      while (pos + 2 <= runEnd) {
        bool replaced = false;
        const size_t maxLen = std::min<size_t>(6, runEnd - pos);
        buildIncremental(pos, maxLen, false, exactCombos);
        bool fuzzyBuilt = false;
        for (size_t len = maxLen; len >= 2; --len) {
          std::wstring orig = text.substr(pos, len);
          std::vector<Entry> candidates;
          auto collectFrom = [&](const std::unordered_map<std::string, std::vector<Entry>> &table,
                                 bool fuzzy) {
            if (fuzzy && !fuzzyBuilt) {
              buildIncremental(pos, maxLen, true, fuzzyCombos);
              fuzzyBuilt = true;
            }
            const auto &combos = fuzzy ? fuzzyCombos[len] : exactCombos[len];
            for (const auto &key : combos) {
              auto it = table.find(key);
              if (it == table.end())
                continue;
              for (const auto &e : it->second) {
                if (e.chars != len)
                  continue;
                if (e.text == orig) {
                  // Already matches a known hotword; don't overwrite it!
                  candidates.clear();
                  return true;
                }
                if (std::none_of(candidates.begin(), candidates.end(),
                                 [&](const Entry &c) { return c.text == e.text; }))
                  candidates.push_back(e);
              }
            }
            return false;
          };

          if (collectFrom(zhByPinyin, false)) {
            pos += len;
            replaced = true;
            break;
          }
          if (candidates.empty() && len >= 3 && !zhByFuzzy.empty())
            collectFrom(zhByFuzzy, true);
          if (candidates.empty())
            continue;

          // Score original vs hotword candidates with local zhLm when available.
          std::wstring chosen;
          const std::wstring leftCtx = pos > 32 ? text.substr(pos - 32, 32) : text.substr(0, pos);
          const std::wstring rightCtx = text.substr(pos + len, std::min<size_t>(4, runEnd - pos - len));
          if (scorer) {
            std::vector<std::string> batch;
            batch.reserve(1 + candidates.size());
            batch.push_back(narrow(orig + rightCtx));
            for (const auto &c : candidates)
              batch.push_back(narrow(c.text + rightCtx));
            auto scores = scorer(narrow(leftCtx), batch);
            if (scores.size() == batch.size()) {
              double base = scores[0];
              double bestDelta = -1e9;
              for (size_t k = 0; k < candidates.size(); ++k) {
                const auto &c = candidates[k];
                double requiredMargin = c.isCustom ? (len >= 3 ? -1.5 : 0.3)
                                                   : (len >= 3 ? 0.15 : 0.45);
                double delta = scores[k + 1] - base;
                if (delta > requiredMargin && delta > bestDelta) {
                  bestDelta = delta;
                  chosen = c.text;
                }
              }
            }
          } else {
            // Without LM, only apply unambiguous 3+ char custom-word exact matches.
            for (const auto &c : candidates) {
              if (c.isCustom && len >= 3) {
                chosen = c.text;
                break;
              }
            }
          }

          if (!chosen.empty()) {
            text.replace(pos, len, chosen);
            pos += chosen.size();
            replaced = true;
            break;
          }
        }
        if (!replaced)
          ++pos;
      }
      i = runEnd;
    }
    return text;
  }
};

inline std::wstring postProcessVoiceText(std::wstring_view raw, const VoiceLexicon *lexicon,
                                         const LmScorer &scorer, bool enabled) {
  if (!enabled || raw.empty())
    return std::wstring(raw);
  std::wstring out = stripVoiceFillers(raw);
  out = normalizeVoiceText(out);
  if (lexicon && !out.empty())
    out = lexicon->applyHomophoneBiasing(out, scorer);
  return out;
}

} // namespace voice
