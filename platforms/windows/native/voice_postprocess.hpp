#pragma once
#include "common.hpp"
#include "voice/postprocess.hpp"
#include <string>
#include <string_view>
#include <vector>

namespace voice {

using finput::voice::LmScorer;
using finput::voice::VoiceCommand;
using finput::voice::VoicePostProcessOptions;

inline bool isHanChar(wchar_t ch) {
  return finput::voice::isHanChar(static_cast<char32_t>(ch));
}

inline bool isHiragana(wchar_t ch) {
  return finput::voice::isHiragana(static_cast<char32_t>(ch));
}

inline bool isKatakana(wchar_t ch) {
  return finput::voice::isKatakana(static_cast<char32_t>(ch));
}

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

inline std::string toSimplifiedChineseUtf8(std::string_view src) {
  if (src.empty())
    return {};
  std::string tmp(src);
  return narrow(toSimplifiedChinese(wide(tmp.c_str())));
}

inline std::u32string wstringToU32(std::wstring_view s) {
  return finput::voice::utf8ToU32(narrow(s));
}

inline std::wstring u32ToWstring(std::u32string_view s) {
  std::string utf8 = finput::voice::u32ToUtf8(s);
  return wide(utf8.c_str());
}

inline std::wstring trimVoiceWhitespace(std::wstring_view s) {
  return u32ToWstring(finput::voice::trimVoiceWhitespace(wstringToU32(s)));
}

inline VoiceCommand detectVoiceCommand(std::wstring_view raw) {
  return finput::voice::detectVoiceCommandUtf8(narrow(raw));
}

inline std::wstring stripVoiceFillers(std::wstring_view input) {
  return u32ToWstring(finput::voice::stripVoiceFillers(wstringToU32(input)));
}

inline std::wstring normalizeVoiceText(std::wstring_view input) {
  return u32ToWstring(finput::voice::normalizeVoiceText(wstringToU32(input)));
}

class VoiceLexicon {
  finput::voice::VoiceLexicon core;

public:
  void ensureLoaded(const fs::path &homeDir, const fs::path &profileDir) {
    core.ensureLoaded(homeDir / L"data", profileDir, toSimplifiedChineseUtf8);
  }

  void addCharPinyin(wchar_t ch, std::string py) {
    core.addCharPinyin(static_cast<char32_t>(ch), std::move(py));
  }

  void addItWord(std::string_view flatPinyin, const std::wstring &text,
                 const std::vector<std::string> &syllables = {}) {
    core.addItWord(flatPinyin, wstringToU32(text), syllables);
  }

  void addCustomWord(bool japanese, std::string_view reading, const std::wstring &text) {
    core.addCustomWord(japanese, reading, wstringToU32(text));
  }

  void noteHotwordUsage(std::wstring_view text) {
    core.noteHotwordUsage(narrow(text));
  }

  std::string customHotwordsCsv(size_t maxBytes = 128, std::string_view language = "auto",
                                bool activeJapanese = false) const {
    return core.customHotwordsCsv(maxBytes, language, activeJapanese);
  }

  std::wstring applyHomophoneBiasing(std::wstring_view input, const LmScorer &scorer) const {
    return u32ToWstring(core.applyHomophoneBiasing(wstringToU32(input), scorer));
  }

  const finput::voice::VoiceLexicon &inner() const { return core; }
};

inline std::wstring postProcessVoiceText(std::wstring_view raw, const VoiceLexicon *lexicon,
                                         const LmScorer &scorer, bool enabled) {
  if (!enabled || raw.empty())
    return std::wstring(raw);
  std::string utf8 = finput::voice::postProcessVoiceText(
      narrow(raw), lexicon ? &lexicon->inner() : nullptr, scorer, enabled);
  return wide(utf8.c_str());
}

} // namespace voice
