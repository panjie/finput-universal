#pragma once
#include "settings.hpp"
#include "unicode.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <opencc/opencc.h>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace finput::voice {

namespace fs = std::filesystem;

enum class VoiceCommand { None, Newline, UndoLast, ClearSession };

struct VoicePostProcessOptions {
  bool postProcess = true;
  bool commands = true;
};

using LmScorer = std::function<std::vector<double>(const std::string &contextUtf8,
                                                   const std::vector<std::string> &candidatesUtf8)>;

inline std::u32string utf8ToU32(std::string_view s) {
  std::u32string out;
  out.reserve(s.size());
  size_t i = 0;
  while (i < s.size()) {
    uint32_t cp = nextCodePoint(s, i);
    out.push_back(static_cast<char32_t>(cp));
  }
  return out;
}

inline std::string u32ToUtf8(std::u32string_view s) {
  std::string out;
  out.reserve(s.size() * 3);
  for (char32_t cp : s) {
    uint32_t c = static_cast<uint32_t>(cp);
    if (c < 0x80) {
      out.push_back(static_cast<char>(c));
    } else if (c < 0x800) {
      out.push_back(static_cast<char>(0xC0 | (c >> 6)));
      out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    } else if (c < 0x10000) {
      out.push_back(static_cast<char>(0xE0 | (c >> 12)));
      out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    } else if (c <= 0x10FFFF) {
      out.push_back(static_cast<char>(0xF0 | (c >> 18)));
      out.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    }
  }
  return out;
}

inline bool isHanChar(char32_t ch) {
  return (ch >= 0x4E00 && ch <= 0x9FFF) || (ch >= 0x3400 && ch <= 0x4DBF) || ch == 0x3007;
}

inline bool isHiragana(char32_t ch) { return ch >= 0x3041 && ch <= 0x3096; }
inline bool isKatakana(char32_t ch) { return ch >= 0x30A1 && ch <= 0x30F6; }

inline std::string toSimplifiedChineseUtf8(std::string_view src) {
  if (src.empty())
    return {};
  static std::mutex openccMu;
  static opencc_t handle = nullptr;
  static bool initialized = false;
  std::lock_guard<std::mutex> lock(openccMu);
  if (!initialized) {
    initialized = true;
    std::vector<std::string> candidates;
    if (const char *dataEnv = std::getenv("FINPUT_DATA"); dataEnv && *dataEnv)
      candidates.push_back(std::string(dataEnv) + "/opencc/t2s.json");
#ifdef FINPUT_DATA_DIR
    candidates.push_back(std::string(FINPUT_DATA_DIR) + "/opencc/t2s.json");
#endif
    candidates.push_back("/usr/share/opencc/t2s.json");
    candidates.push_back("t2s.json");
    for (const auto &cfg : candidates) {
      opencc_t h = opencc_open(cfg.c_str());
      if (h != reinterpret_cast<opencc_t>(-1)) {
        handle = h;
        break;
      }
    }
  }
  if (!handle)
    return std::string(src);
  char *converted = opencc_convert_utf8(handle, src.data(), src.size());
  if (!converted)
    return std::string(src);
  std::string out(converted);
  opencc_convert_utf8_free(converted);
  return out;
}

inline std::u32string toSimplifiedChinese(std::u32string_view src) {
  if (src.empty())
    return {};
  return utf8ToU32(toSimplifiedChineseUtf8(u32ToUtf8(src)));
}

inline std::u32string trimVoiceWhitespace(std::u32string_view s) {
  auto isSpace = [](char32_t ch) {
    return ch == U' ' || ch == U'\t' || ch == U'\r' || ch == U'\n' || ch == 0x3000;
  };
  while (!s.empty() && isSpace(s.front()))
    s.remove_prefix(1);
  while (!s.empty() && isSpace(s.back()))
    s.remove_suffix(1);
  return std::u32string(s);
}

inline VoiceCommand detectVoiceCommand(std::u32string_view raw) {
  auto isTrim = [](char32_t ch) {
    return ch == U' ' || ch == U'\t' || ch == U'\r' || ch == U'\n' || ch == 0x3000 ||
           ch == U'。' || ch == U'！' || ch == U'？' || ch == U'、' || ch == U'，' ||
           ch == U'.' || ch == U'!' || ch == U'?' || ch == U',' || ch == U'…';
  };
  while (!raw.empty() && isTrim(raw.front()))
    raw.remove_prefix(1);
  while (!raw.empty() && isTrim(raw.back()))
    raw.remove_suffix(1);
  if (raw.empty() || raw.size() > 24)
    return VoiceCommand::None;

  std::u32string norm;
  norm.reserve(raw.size());
  for (char32_t ch : raw) {
    if (ch >= U'A' && ch <= U'Z')
      norm.push_back(static_cast<char32_t>(ch - U'A' + U'a'));
    else
      norm.push_back(ch);
  }
  if (norm == U"换行" || norm == U"另起一行" || norm == U"回车" ||
      norm == U"改行" || norm == U"かいぎょう" ||
      norm == U"new line" || norm == U"newline")
    return VoiceCommand::Newline;
  if (norm == U"撤回上一句" || norm == U"撤销上一句" || norm == U"删除上一句" ||
      norm == U"删掉上一句" || norm == U"取り消し" || norm == U"とりけし" ||
      norm == U"前の文を取り消し" || norm == U"前の文を削除" ||
      norm == U"undo last" || norm == U"delete last")
    return VoiceCommand::UndoLast;
  if (norm == U"清空本次" || norm == U"全部撤销" || norm == U"重新说" ||
      norm == U"やり直し" || norm == U"やりなおし" || norm == U"全部取り消し" ||
      norm == U"clear all")
    return VoiceCommand::ClearSession;
  return VoiceCommand::None;
}

inline VoiceCommand detectVoiceCommandUtf8(std::string_view raw) {
  return detectVoiceCommand(utf8ToU32(raw));
}

namespace detail {

inline bool isPauseDelim(char32_t ch) {
  return ch == U'，' || ch == U'、' || ch == U',' || ch == U' ' || ch == 0x3000;
}

inline int zhDigitValue(char32_t ch) {
  switch (ch) {
  case U'零': case U'〇': return 0;
  case U'一': return 1;
  case U'二': case U'两': return 2;
  case U'三': return 3;
  case U'四': return 4;
  case U'五': return 5;
  case U'六': return 6;
  case U'七': return 7;
  case U'八': return 8;
  case U'九': return 9;
  default: return -1;
  }
}

inline int parseZhInt(std::u32string_view s) {
  if (s.empty())
    return -1;
  if (s == U"百" || s == U"一百")
    return 100;
  if (s.size() == 1) {
    if (s[0] == U'十')
      return 10;
    return zhDigitValue(s[0]);
  }
  if (s.size() == 2 && s[0] == U'十') {
    int ones = zhDigitValue(s[1]);
    return ones >= 1 ? 10 + ones : -1;
  }
  if (s.size() == 2 && s[1] == U'十') {
    int tens = zhDigitValue(s[0]);
    return tens >= 1 ? tens * 10 : -1;
  }
  if (s.size() == 3 && s[1] == U'十') {
    int tens = zhDigitValue(s[0]);
    int ones = zhDigitValue(s[2]);
    return (tens >= 1 && ones >= 1) ? tens * 10 + ones : -1;
  }
  if (s.size() <= 3) {
    int val = 0;
    for (char32_t ch : s) {
      int d = zhDigitValue(ch);
      if (d < 0)
        return -1;
      val = val * 10 + d;
    }
    return val;
  }
  return -1;
}

inline std::u32string intToU32(int v) {
  std::string s = std::to_string(v);
  return std::u32string(s.begin(), s.end());
}

inline bool parseZhPercentNumber(std::u32string_view s, std::u32string &out) {
  if (s.empty())
    return false;
  size_t dot = s.find(U'点');
  std::u32string_view intPart = dot == std::u32string_view::npos ? s : s.substr(0, dot);
  int iv = parseZhInt(intPart);
  if (iv < 0 || iv > 1000)
    return false;
  out = intToU32(iv);
  if (dot != std::u32string_view::npos) {
    std::u32string_view frac = s.substr(dot + 1);
    if (frac.empty() || frac.size() > 4)
      return false;
    out.push_back(U'.');
    for (char32_t ch : frac) {
      int d = zhDigitValue(ch);
      if (d < 0)
        return false;
      out.push_back(static_cast<char32_t>(U'0' + d));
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

inline std::u32string romajiToHiragana(std::string_view rom) {
  static const std::unordered_map<std::string, std::u32string> multi = {
      {"xtsu", U"っ"}, {"ltsu", U"っ"}, {"_tsu", U"っ"},
      {"kya", U"きゃ"}, {"kyu", U"きゅ"}, {"kyo", U"きょ"},
      {"gya", U"ぎゃ"}, {"gyu", U"ぎゅ"}, {"gyo", U"ぎょ"},
      {"sha", U"しゃ"}, {"shu", U"しゅ"}, {"sho", U"しょ"}, {"she", U"しぇ"},
      {"sya", U"しゃ"}, {"syu", U"しゅ"}, {"syo", U"しょ"}, {"sye", U"しぇ"},
      {"cha", U"ちゃ"}, {"chu", U"ちゅ"}, {"cho", U"ちょ"}, {"che", U"ちぇ"},
      {"tya", U"ちゃ"}, {"tyu", U"ちゅ"}, {"tyo", U"ちょ"}, {"tye", U"ちぇ"},
      {"nya", U"にゃ"}, {"nyu", U"にゅ"}, {"nyo", U"にょ"},
      {"hya", U"ひゃ"}, {"hyu", U"ひゅ"}, {"hyo", U"ひょ"},
      {"mya", U"みゃ"}, {"myu", U"みゅ"}, {"myo", U"みょ"},
      {"rya", U"りゃ"}, {"ryu", U"りゅ"}, {"ryo", U"りょ"},
      {"bya", U"びゃ"}, {"byu", U"びゅ"}, {"byo", U"びょ"},
      {"pya", U"ぴゃ"}, {"pyu", U"ぴゅ"}, {"pyo", U"ぴょ"},
      {"dya", U"ぢゃ"}, {"dyu", U"ぢゅ"}, {"dyo", U"ぢょ"},
      {"jya", U"じゃ"}, {"jyu", U"じゅ"}, {"jyo", U"じょ"}, {"jye", U"じぇ"},
      {"zya", U"じゃ"}, {"zyu", U"じゅ"}, {"zyo", U"じょ"}, {"zye", U"じぇ"},
      {"tsa", U"つぁ"}, {"tsi", U"つぃ"}, {"tse", U"つぇ"}, {"tso", U"つぉ"},
      {"thi", U"てぃ"}, {"dhi", U"でぃ"}, {"twu", U"とぅ"}, {"dwu", U"どぅ"},
      {"who", U"うぉ"}, {"whi", U"うぃ"}, {"whe", U"うぇ"},
      {"xya", U"ゃ"},  {"xyu", U"ゅ"},  {"xyo", U"ょ"},  {"xtu", U"っ"},
      {"lya", U"ゃ"},  {"lyu", U"ゅ"},  {"lyo", U"ょ"},  {"ltu", U"っ"},
      {"_ya", U"ゃ"},  {"_yu", U"ゅ"},  {"_yo", U"ょ"},  {"_tu", U"っ"},
      {"shi", U"し"},  {"chi", U"ち"},  {"tsu", U"つ"},
      {"ja", U"じゃ"}, {"ju", U"じゅ"}, {"jo", U"じょ"}, {"je", U"じぇ"},
      {"fa", U"ふぁ"}, {"fi", U"ふぃ"}, {"fe", U"ふぇ"}, {"fo", U"ふぉ"},
      {"va", U"ゔぁ"}, {"vi", U"ゔぃ"}, {"ve", U"ゔぇ"}, {"vo", U"ゔぉ"},
      {"wi", U"うぃ"}, {"we", U"うぇ"}, {"ye", U"いぇ"}, {"vu", U"ゔ"},
      {"ti", U"ち"},   {"tu", U"つ"},   {"si", U"し"},   {"zi", U"じ"},   {"hu", U"ふ"},
      {"xa", U"ぁ"},   {"xi", U"ぃ"},   {"xu", U"ぅ"},   {"xe", U"ぇ"},   {"xo", U"ぉ"},
      {"la", U"ぁ"},   {"li", U"ぃ"},   {"lu", U"ぅ"},   {"le", U"ぇ"},   {"lo", U"ぉ"},
      {"_a", U"ぁ"},   {"_i", U"ぃ"},   {"_u", U"ぅ"},   {"_e", U"ぇ"},   {"_o", U"ぉ"},
      {"nn", U"ん"},   {"n'", U"ん"},   {"xn", U"ん"},
  };
  static const std::unordered_map<std::string, std::u32string> singles = {
      {"a", U"あ"},  {"i", U"い"},  {"u", U"う"},  {"e", U"え"},  {"o", U"お"},
      {"ka", U"か"}, {"ki", U"き"}, {"ku", U"く"}, {"ke", U"け"}, {"ko", U"こ"},
      {"sa", U"さ"}, {"su", U"す"}, {"se", U"せ"}, {"so", U"そ"}, {"ta", U"た"},
      {"te", U"て"}, {"to", U"と"}, {"na", U"な"}, {"ni", U"に"}, {"nu", U"ぬ"},
      {"ne", U"ね"}, {"no", U"の"}, {"ha", U"は"}, {"hi", U"ひ"}, {"fu", U"ふ"},
      {"he", U"へ"}, {"ho", U"ほ"}, {"ma", U"ま"}, {"mi", U"み"}, {"mu", U"む"},
      {"me", U"め"}, {"mo", U"も"}, {"ya", U"や"}, {"yu", U"ゆ"}, {"yo", U"よ"},
      {"ra", U"ら"}, {"ri", U"り"}, {"ru", U"る"}, {"re", U"れ"}, {"ro", U"ろ"},
      {"wa", U"わ"}, {"wo", U"を"}, {"ga", U"が"}, {"gi", U"ぎ"}, {"gu", U"ぐ"},
      {"ge", U"げ"}, {"go", U"ご"}, {"za", U"ざ"}, {"ji", U"じ"}, {"zu", U"ず"},
      {"ze", U"ぜ"}, {"zo", U"ぞ"}, {"da", U"だ"}, {"di", U"ぢ"}, {"du", U"づ"},
      {"de", U"で"}, {"do", U"ど"}, {"ba", U"ば"}, {"bi", U"び"}, {"bu", U"ぶ"},
      {"be", U"べ"}, {"bo", U"ぼ"}, {"pa", U"ぱ"}, {"pi", U"ぴ"}, {"pu", U"ぷ"},
      {"pe", U"ぺ"}, {"po", U"ぽ"}, {"-", U"ー"},
  };
  std::u32string out;
  size_t i = 0;
  while (i < rom.size()) {
    if ((i + 1 < rom.size() && rom[i] == rom[i + 1] && rom[i] != 'a' && rom[i] != 'i' &&
         rom[i] != 'u' && rom[i] != 'e' && rom[i] != 'o' && rom[i] != 'n' && rom[i] != '-') ||
        (i + 2 < rom.size() && rom.compare(i, 3, "tch") == 0)) {
      out.push_back(U'っ');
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
        out.push_back(U'ん');
        ++i;
      } else {
        return {};
      }
    }
  }
  return out;
}

inline std::u32string hiraganaToKatakana(std::u32string_view hira) {
  std::u32string out;
  out.reserve(hira.size());
  for (char32_t ch : hira)
    out.push_back(isHiragana(ch) ? static_cast<char32_t>(ch + 0x60) : ch);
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

inline std::u32string stripVoiceFillers(std::u32string_view input) {
  std::u32string text = trimVoiceWhitespace(input);
  if (text.empty())
    return text;

  static const std::array<std::u32string_view, 16> leadingFillers = {
      U"然后的话", U"就是说", U"那个", U"嗯", U"呃", U"额", U"啊", U"唉", U"哦",
      U"えーと", U"えっと", U"あのー", U"あのう", U"うーん", U"えー", U"まあ"};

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

  static const std::array<std::u32string_view, 11> midFillers = {
      U"就是说", U"那个", U"嗯", U"呃", U"额", U"啊",
      U"えーと", U"えっと", U"あのー", U"あのう", U"えー"};
  for (auto filler : midFillers) {
    size_t pos = 0;
    while (pos < text.size()) {
      size_t found = text.find(filler, pos);
      if (found == std::u32string::npos)
        break;
      size_t after = found + filler.size();
      if (found > 0 && after < text.size() &&
          (text[found - 1] == U'，' || text[found - 1] == U'、') &&
          (text[after] == U'，' || text[after] == U'、')) {
        text.erase(found, filler.size() + 1);
      } else {
        pos = after;
      }
    }
  }

  static constexpr std::u32string_view stutterChars = U"我你他她它这那就是在有会要能对嗯呃额啊";
  std::u32string dedup;
  dedup.reserve(text.size());
  for (size_t i = 0; i < text.size();) {
    size_t j = i + 1;
    while (j < text.size() && text[j] == text[i])
      ++j;
    if (j - i >= 3 && stutterChars.find(text[i]) != std::u32string_view::npos) {
      dedup.push_back(text[i]);
    } else {
      dedup.append(text, i, j - i);
    }
    i = j;
  }
  return trimVoiceWhitespace(dedup);
}

inline std::u32string normalizeVoiceText(std::u32string_view input) {
  std::u32string s(input);
  if (s.empty())
    return s;

  // 1. Spoken 4-digit years: 二零二六年 / 一九九九年 -> 2026年 / 1999年
  for (size_t i = 0; i + 5 <= s.size(); ++i) {
    if (s[i + 4] == U'年' && (s[i] == U'一' || s[i] == U'二')) {
      int d0 = detail::zhDigitValue(s[i]);
      int d1 = detail::zhDigitValue(s[i + 1]);
      int d2 = detail::zhDigitValue(s[i + 2]);
      int d3 = detail::zhDigitValue(s[i + 3]);
      if ((d0 == 1 && d1 == 9) || (d0 == 2 && d1 == 0)) {
        if (d2 >= 0 && d3 >= 0) {
          std::u32string digits;
          digits.push_back(static_cast<char32_t>(U'0' + d0));
          digits.push_back(static_cast<char32_t>(U'0' + d1));
          digits.push_back(static_cast<char32_t>(U'0' + d2));
          digits.push_back(static_cast<char32_t>(U'0' + d3));
          s.replace(i, 4, digits);
          i += 4;
        }
      }
    }
  }

  // 2. Spoken Chinese percentages: 百分之五十 -> 50%, 百分之九十九点五 -> 99.5%
  for (size_t pos = 0;;) {
    size_t idx = s.find(U"百分之", pos);
    if (idx == std::u32string::npos)
      break;
    size_t start = idx + 3;
    size_t end = start;
    while (end < s.size()) {
      char32_t ch = s[end];
      if (detail::zhDigitValue(ch) >= 0 || ch == U'十' || ch == U'百' || ch == U'点')
        ++end;
      else
        break;
    }
    std::u32string num;
    if (end > start &&
        detail::parseZhPercentNumber(std::u32string_view(s).substr(start, end - start), num)) {
      num.push_back(U'%');
      s.replace(idx, end - idx, num);
      pos = idx + num.size();
    } else {
      pos = start;
    }
  }

  // 3. Spoken Chinese dates: 十二月六日 / 十月一号 -> 12月6日 / 10月1号
  auto isZhNumChar = [](char32_t ch) {
    return detail::zhDigitValue(ch) >= 0 || ch == U'十' || ch == U'百' ||
           ch == U'千' || ch == U'万';
  };
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] != U'月' || i == 0 || i + 2 > s.size())
      continue;
    size_t mStart = i;
    while (mStart > 0 && isZhNumChar(s[mStart - 1]))
      --mStart;
    if (mStart == i)
      continue;
    int month = detail::parseZhInt(std::u32string_view(s).substr(mStart, i - mStart));
    if (month < 1 || month > 12)
      continue;
    size_t dStart = i + 1;
    size_t dEnd = dStart;
    while (dEnd < s.size() && isZhNumChar(s[dEnd]))
      ++dEnd;
    if (dEnd == dStart || dEnd >= s.size() || (s[dEnd] != U'日' && s[dEnd] != U'号'))
      continue;
    int day = detail::parseZhInt(std::u32string_view(s).substr(dStart, dEnd - dStart));
    int year = 0;
    if (mStart >= 5 && s[mStart - 1] == U'年' &&
        s[mStart - 5] >= U'0' && s[mStart - 5] <= U'9' &&
        s[mStart - 4] >= U'0' && s[mStart - 4] <= U'9' &&
        s[mStart - 3] >= U'0' && s[mStart - 3] <= U'9' &&
        s[mStart - 2] >= U'0' && s[mStart - 2] <= U'9') {
      year = int(s[mStart - 5] - U'0') * 1000 + int(s[mStart - 4] - U'0') * 100 +
             int(s[mStart - 3] - U'0') * 10 + int(s[mStart - 2] - U'0');
    }
    if (day < 1 || day > detail::maxDaysInMonth(month, year))
      continue;
    std::u32string rep = detail::intToU32(month) + U"月" + detail::intToU32(day) + s[dEnd];
    s.replace(mStart, dEnd - mStart + 1, rep);
    i = mStart + rep.size() - 1;
  }

  // 4. Clean duplicate punctuation and stray leading punctuation.
  std::u32string cleaned;
  cleaned.reserve(s.size());
  for (char32_t ch : s) {
    if (!cleaned.empty() && ch == cleaned.back() &&
        (ch == U'，' || ch == U'。' || ch == U'、' || ch == U','))
      continue;
    cleaned.push_back(ch);
  }
  while (!cleaned.empty() &&
         (cleaned.front() == U'，' || cleaned.front() == U'、' || cleaned.front() == U','))
    cleaned.erase(0, 1);
  return trimVoiceWhitespace(cleaned);
}

class VoiceLexicon {
public:
  struct Entry {
    std::u32string text;
    bool isCustom = false;
    size_t chars = 0;
    bool builtIn = false;
  };

private:
  std::unordered_map<char32_t, std::vector<std::string>> charPinyins;
  std::unordered_map<std::string, std::vector<Entry>> zhByPinyin;
  std::unordered_map<std::string, std::vector<Entry>> zhByFuzzy;
  std::unordered_map<std::u32string, std::u32string> jaByKana;
  struct Hotword {
    std::string text;
    unsigned languages = 0;
    uint64_t uses = 0, lastUse = 0;
  };
  std::vector<Hotword> customHotwords;
  std::unordered_map<std::string, size_t> hotwordIndex;
  uint64_t useSequence = 0;
  bool baseLoaded = false;
  uint64_t settingsStamp = 0, optionsStamp = 0, deletionStamp = 0;

  void registerZhWord(std::string_view flatPinyin, const std::u32string &text, bool isCustom,
                      const std::vector<std::string> &syllables = {}) {
    if (flatPinyin.empty() || text.size() < 2 || text.size() > 6)
      return;
    for (char32_t ch : text)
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
    std::error_code ec;

    // 1. Single-character pinyin table
    {
      std::vector<fs::path> candidates = {
          dataDir / "finput_zh_zi.dict.yaml",
          dataDir / "luna_pinyin.dict.yaml",
          fs::path("/usr/share/rime-data/luna_pinyin.dict.yaml"),
      };
      fs::path ziPath;
      for (const auto &c : candidates) {
        if (fs::is_regular_file(c, ec)) {
          ziPath = c;
          break;
        }
      }
      std::ifstream in(ziPath, std::ios::binary);
      std::string line;
      bool body = false;
      std::unordered_map<char32_t, std::vector<std::pair<double, std::string>>> weighted;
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
        std::u32string text = utf8ToU32(line.substr(0, t1));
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

    // 2. Curated IT/AI Chinese lexicon (converted to Simplified)
    {
      fs::path itPath = dataDir / "finput_zh_it.dict.yaml";
      std::ifstream in(itPath, std::ios::binary);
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
        std::u32string simp = toSimplifiedChinese(utf8ToU32(line.substr(0, t1)));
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

  void reloadCustomWords(const fs::path &configPath, const fs::path &profileDir) {
    const uint64_t cfgStamp = settingsFileStamp(configPath);
    const fs::path optionsPath = profileDir / "finput_options.yaml";
    const uint64_t optStamp = settingsFileStamp(optionsPath);
    const fs::path logPath = profileDir / "finput_deleted_words.log";
    const uint64_t delStamp = settingsFileStamp(logPath);
    if (cfgStamp == settingsStamp && optStamp == optionsStamp && delStamp == deletionStamp)
      return;
    settingsStamp = cfgStamp;
    optionsStamp = optStamp;
    deletionStamp = delStamp;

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

    // 1. Parse CustomWords directly from finput_settings.json
    if (cfgStamp) {
      const Settings s = loadSettings(configPath);
      std::istringstream iss(s.customWords);
      std::string row;
      while (std::getline(iss, row)) {
        if (!row.empty() && row.back() == '\r')
          row.pop_back();
        std::istringstream rs(row);
        std::string lang, reading, word;
        if (!(rs >> lang >> reading >> word))
          continue;
        if (lang == "zh" || lang == "ja")
          addCustomWord(lang == "ja", reading, utf8ToU32(word));
      }
    }

    // 2. Also load finput_options.yaml (excluding finput_deleted_words.log)
    std::set<std::string> deleted;
    if (delStamp) {
      std::ifstream log(logPath, std::ios::binary);
      for (std::string row; std::getline(log, row);) {
        if (!row.empty() && row.back() == '\r') row.pop_back();
        deleted.insert(row);
      }
    }
    std::ifstream in(optionsPath, std::ios::binary);
    if (!in)
      return;
    enum class Sec { None, Chinese, Japanese };
    Sec sec = Sec::None;
    using Group = std::pair<Sec, std::string>;
    std::map<Group, std::vector<std::string>> words, versions;
    std::string line;
    while (std::getline(in, line)) {
      if (!line.empty() && line.back() == '\r')
        line.pop_back();
      if (line == "chinese:") { sec = Sec::Chinese; continue; }
      if (line == "japanese:") { sec = Sec::Japanese; continue; }
      if (!line.empty() && line[0] != ' ') { sec = Sec::None; continue; }
      if (sec == Sec::None) continue;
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
          addCustomWord(ja, group.second, utf8ToU32(values[i]));
      }
    }
  }

public:
  void ensureLoaded(const fs::path &dataDir, const fs::path &configPath,
                    const fs::path &profileDir) {
    loadBaseDictionaries(dataDir);
    reloadCustomWords(configPath, profileDir);
  }

  void addCharPinyin(char32_t ch, std::string py) {
    auto &vec = charPinyins[ch];
    if (std::find(vec.begin(), vec.end(), py) == vec.end())
      vec.push_back(std::move(py));
  }

  void addItWord(std::string_view flatPinyin, const std::u32string &text,
                 const std::vector<std::string> &syllables = {}) {
    registerZhWord(flatPinyin, text, false, syllables);
  }

  void addCustomWord(bool japanese, std::string_view reading, const std::u32string &text) {
    if (text.size() >= 2) {
      std::string utf8 = u32ToUtf8(text);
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
      std::u32string hira = detail::romajiToHiragana(reading);
      if (hira.size() >= 3 && text != hira) {
        jaByKana[hira] = text;
        std::u32string kata = detail::hiraganaToKatakana(hira);
        if (kata != text)
          jaByKana[kata] = text;
      }
      return;
    }
    std::string flat;
    for (char c : reading)
      if (c >= 'a' && c <= 'z')
        flat.push_back(c);
    std::vector<std::string> syls;
    if (text.size() >= 3) {
      bool allFound = true;
      for (char32_t ch : text) {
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

  void noteHotwordUsage(std::string_view utf8) {
    if (customHotwords.empty()) return;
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

  std::u32string applyHomophoneBiasing(std::u32string_view input, const LmScorer &scorer) const {
    std::u32string text(input);
    if (text.size() < 2)
      return text;

    if (!jaByKana.empty()) {
      bool hasKana = false;
      for (char32_t ch : text) {
        if ((ch >= 0x3041 && ch <= 0x3096) || (ch >= 0x30A1 && ch <= 0x30FA)) {
          hasKana = true;
          break;
        }
      }
      if (hasKana) {
        std::vector<const std::pair<const std::u32string, std::u32string> *> ordered;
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
          while ((pos = text.find(kana, pos)) != std::u32string::npos) {
            text.replace(pos, kana.size(), surface);
            pos += surface.size();
          }
        }
      }
    }

    if (zhByPinyin.empty() || charPinyins.empty())
      return text;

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

      size_t pos = i;
      while (pos + 2 <= runEnd) {
        bool replaced = false;
        const size_t maxLen = std::min<size_t>(6, runEnd - pos);
        buildIncremental(pos, maxLen, false, exactCombos);
        bool fuzzyBuilt = false;
        for (size_t len = maxLen; len >= 2; --len) {
          std::u32string orig = text.substr(pos, len);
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

          std::u32string chosen;
          const std::u32string leftCtx = pos > 32 ? text.substr(pos - 32, 32) : text.substr(0, pos);
          const std::u32string rightCtx = text.substr(pos + len, std::min<size_t>(4, runEnd - pos - len));
          if (scorer) {
            std::vector<std::string> batch;
            batch.reserve(1 + candidates.size());
            batch.push_back(u32ToUtf8(orig + rightCtx));
            for (const auto &c : candidates)
              batch.push_back(u32ToUtf8(c.text + rightCtx));
            auto scores = scorer(u32ToUtf8(leftCtx), batch);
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

inline std::string postProcessVoiceText(std::string_view rawUtf8, const VoiceLexicon *lexicon,
                                        const LmScorer &scorer, bool enabled) {
  if (!enabled || rawUtf8.empty())
    return std::string(rawUtf8);
  std::u32string out = stripVoiceFillers(utf8ToU32(rawUtf8));
  out = normalizeVoiceText(out);
  if (lexicon && !out.empty())
    out = lexicon->applyHomophoneBiasing(out, scorer);
  return u32ToUtf8(out);
}

} // namespace finput::voice
