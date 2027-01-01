#include "settings.hpp"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string_view>

namespace finput {
namespace fs = std::filesystem;

namespace {

std::string envStr(const char *key) {
  auto *v = std::getenv(key);
  return v && *v ? std::string(v) : std::string{};
}

std::string escapeJson(std::string_view s) {
  std::string out;
  out.reserve(s.size() + 2);
  out.push_back('"');
  for (unsigned char c : s) {
    switch (c) {
    case '"':
      out += "\\\"";
      break;
    case '\\':
      out += "\\\\";
      break;
    case '\b':
      out += "\\b";
      break;
    case '\f':
      out += "\\f";
      break;
    case '\n':
      out += "\\n";
      break;
    case '\r':
      out += "\\r";
      break;
    case '\t':
      out += "\\t";
      break;
    default:
      if (c < 0x20) {
        char buf[8];
        std::snprintf(buf, sizeof buf, "\\u%04x", c);
        out += buf;
      } else {
        out.push_back(char(c));
      }
    }
  }
  out.push_back('"');
  return out;
}

class JsonScanner {
  std::string_view text;
  size_t pos = 0;

  void skipWs() {
    while (pos < text.size() &&
           std::isspace(static_cast<unsigned char>(text[pos])))
      ++pos;
  }

  bool parseString(std::string &out) {
    skipWs();
    if (pos >= text.size() || text[pos] != '"')
      return false;
    ++pos;
    out.clear();
    while (pos < text.size()) {
      char c = text[pos++];
      if (c == '"')
        return true;
      if (c == '\\') {
        if (pos >= text.size())
          return false;
        char e = text[pos++];
        switch (e) {
        case '"':
        case '\\':
        case '/':
          out.push_back(e);
          break;
        case 'b':
          out.push_back('\b');
          break;
        case 'f':
          out.push_back('\f');
          break;
        case 'n':
          out.push_back('\n');
          break;
        case 'r':
          out.push_back('\r');
          break;
        case 't':
          out.push_back('\t');
          break;
        case 'u': {
          if (pos + 4 > text.size())
            return false;
          unsigned code = 0;
          for (int i = 0; i < 4; ++i) {
            char h = text[pos++];
            code <<= 4;
            if (h >= '0' && h <= '9')
              code |= unsigned(h - '0');
            else if (h >= 'a' && h <= 'f')
              code |= unsigned(h - 'a' + 10);
            else if (h >= 'A' && h <= 'F')
              code |= unsigned(h - 'A' + 10);
            else
              return false;
          }
          if (code < 0x80) {
            out.push_back(char(code));
          } else if (code < 0x800) {
            out.push_back(char(0xc0 | (code >> 6)));
            out.push_back(char(0x80 | (code & 0x3f)));
          } else {
            out.push_back(char(0xe0 | (code >> 12)));
            out.push_back(char(0x80 | ((code >> 6) & 0x3f)));
            out.push_back(char(0x80 | (code & 0x3f)));
          }
          break;
        }
        default:
          return false;
        }
      } else {
        out.push_back(c);
      }
    }
    return false;
  }

  bool parseBool(bool &out) {
    skipWs();
    if (text.substr(pos).starts_with("true")) {
      pos += 4;
      out = true;
      return true;
    }
    if (text.substr(pos).starts_with("false")) {
      pos += 5;
      out = false;
      return true;
    }
    return false;
  }

  bool parseInt(int &out) {
    skipWs();
    size_t start = pos;
    if (pos < text.size() && text[pos] == '-')
      ++pos;
    if (pos >= text.size() || !std::isdigit(static_cast<unsigned char>(text[pos]))) {
      pos = start;
      return false;
    }
    while (pos < text.size() && std::isdigit(static_cast<unsigned char>(text[pos])))
      ++pos;
    try {
      out = std::stoi(std::string(text.substr(start, pos - start)));
      return true;
    } catch (...) {
      pos = start;
      return false;
    }
  }

  bool parseStringMap(std::vector<std::pair<std::string, std::string>> &out) {
    skipWs();
    if (pos >= text.size() || text[pos] != '{')
      return false;
    ++pos;
    out.clear();
    skipWs();
    if (pos < text.size() && text[pos] == '}') {
      ++pos;
      return true;
    }
    while (pos < text.size()) {
      std::string k, v;
      if (!parseString(k))
        return false;
      skipWs();
      if (pos >= text.size() || text[pos++] != ':')
        return false;
      if (!parseString(v)) {
        if (!skipValue())
          return false;
      } else {
        out.emplace_back(std::move(k), std::move(v));
      }
      skipWs();
      if (pos >= text.size())
        return false;
      if (text[pos] == '}') {
        ++pos;
        return true;
      }
      if (text[pos++] != ',')
        return false;
    }
    return false;
  }

  bool parseThemeOptions(
      std::map<std::string, std::map<std::string, std::string>> &out) {
    skipWs();
    if (pos >= text.size() || text[pos] != '{')
      return false;
    ++pos;
    out.clear();
    skipWs();
    if (pos < text.size() && text[pos] == '}') {
      ++pos;
      return true;
    }
    while (pos < text.size()) {
      std::string pluginId;
      if (!parseString(pluginId))
        return false;
      skipWs();
      if (pos >= text.size() || text[pos++] != ':')
        return false;
      std::vector<std::pair<std::string, std::string>> pairs;
      if (parseStringMap(pairs)) {
        auto &bucket = out[pluginId];
        for (auto &[k, v] : pairs)
          bucket[k] = std::move(v);
      } else if (!skipValue()) {
        return false;
      }
      skipWs();
      if (pos >= text.size())
        return false;
      if (text[pos] == '}') {
        ++pos;
        return true;
      }
      if (text[pos++] != ',')
        return false;
    }
    return false;
  }

  bool skipValue(int depth = 32) {
    if (depth <= 0)
      return false;
    skipWs();
    if (pos >= text.size())
      return false;
    char c = text[pos];
    if (c == '"') {
      std::string dummy;
      return parseString(dummy);
    }
    if (c == '{') {
      ++pos;
      skipWs();
      if (pos < text.size() && text[pos] == '}') {
        ++pos;
        return true;
      }
      while (pos < text.size()) {
        std::string key;
        if (!parseString(key))
          return false;
        skipWs();
        if (pos >= text.size() || text[pos++] != ':')
          return false;
        if (!skipValue(depth - 1))
          return false;
        skipWs();
        if (pos >= text.size())
          return false;
        if (text[pos] == '}') {
          ++pos;
          return true;
        }
        if (text[pos++] != ',')
          return false;
      }
      return false;
    }
    if (c == '[') {
      ++pos;
      skipWs();
      if (pos < text.size() && text[pos] == ']') {
        ++pos;
        return true;
      }
      while (pos < text.size()) {
        if (!skipValue(depth - 1))
          return false;
        skipWs();
        if (pos >= text.size())
          return false;
        if (text[pos] == ']') {
          ++pos;
          return true;
        }
        if (text[pos++] != ',')
          return false;
      }
      return false;
    }
    if (text.substr(pos).starts_with("true")) {
      pos += 4;
      return true;
    }
    if (text.substr(pos).starts_with("false")) {
      pos += 5;
      return true;
    }
    if (text.substr(pos).starts_with("null")) {
      pos += 4;
      return true;
    }
    if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
      ++pos;
      while (pos < text.size() &&
             (std::isdigit(static_cast<unsigned char>(text[pos])) ||
              text[pos] == '.' || text[pos] == 'e' || text[pos] == 'E' ||
              text[pos] == '+' || text[pos] == '-'))
        ++pos;
      return true;
    }
    return false;
  }

public:
  explicit JsonScanner(std::string_view src) : text(src) {}

  void parseInto(Settings &s) {
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xef &&
        static_cast<unsigned char>(text[1]) == 0xbb &&
        static_cast<unsigned char>(text[2]) == 0xbf)
      pos = 3;
    skipWs();
    if (pos >= text.size() || text[pos++] != '{')
      return;
    skipWs();
    if (pos < text.size() && text[pos] == '}')
      return;

    bool hasRerank = false, hasPunct = false, hasSwitch = false;
    while (pos < text.size()) {
      std::string key;
      if (!parseString(key))
        return;
      skipWs();
      if (pos >= text.size() || text[pos++] != ':')
        return;
      skipWs();

      bool matched = true;
      bool b = false;
      int iv = 0;
      std::string str;

      if (key == "UiLanguage" && parseString(str))
        s.uiLanguage = std::move(str);
      else if (key == "Theme" && parseString(str))
        s.theme = std::move(str);
      else if (key == "ColorScheme" && parseString(str))
        s.colorScheme = std::move(str);
      else if (key == "ColorSeed" && parseInt(iv))
        s.colorSeed = iv;
      else if (key == "ReduceMotion" && parseBool(b))
        s.reduceMotion = b;
      else if (key == "EffectId" && parseString(str))
        s.effectId = std::move(str);
      else if (key == "EffectSeed" && parseInt(iv))
        s.effectSeed = iv;
      else if (key == "ThemeOptions" && parseThemeOptions(s.themeOptions))
        ;
      else if (key == "CandidateFont" && parseString(str))
        s.candidateFont = std::move(str);
      else if (key == "CandidateFontSize" && parseInt(iv))
        s.candidateFontSize = iv;
      else if (key == "Horizontal" && parseBool(b))
        s.horizontal = b;
      else if (key == "CandidateLines" && parseInt(iv))
        s.candidateLines = iv;
      else if (key == "PageSize" && parseInt(iv))
        s.pageSize = iv;
      else if (key == "InputLanguages" && parseString(str))
        s.inputLanguages = std::move(str);
      else if (key == "DefaultInputLanguage" && parseString(str))
        s.defaultInputLanguage = std::move(str);
      else if (key == "Hotkey" && parseString(str))
        s.hotkey = std::move(str);
      else if (key == "CustomHotkey" && parseString(str))
        s.customHotkey = std::move(str);
      else if (key == "SwitchShortcut" && parseString(str)) {
        s.switchShortcut = std::move(str);
        hasSwitch = true;
      } else if (key == "EnglishShortcut" && parseString(str))
        s.englishShortcut = std::move(str);
      else if (key == "AppInputModes" && parseStringMap(s.appInputModes))
        ;
      else if (key == "CandidateRerank" && parseBool(b)) {
        s.candidateRerank = b;
        hasRerank = true;
      } else if (key == "ChineseRerank" && parseBool(b)) {
        if (!hasRerank)
          s.candidateRerank = b;
      } else if (key == "PersonalLearning" && parseBool(b))
        s.personalLearning = b;
      else if (key == "Association" && parseBool(b))
        s.association = b;
      else if (key == "Completion" && parseBool(b))
        s.completion = b;
      else if (key == "EnglishMixed" && parseBool(b))
        s.englishMixed = b;
      else if (key == "UppercaseConversion" && parseBool(b))
        s.uppercaseConversion = b;
      else if (key == "NumericAssociation" && parseBool(b))
        s.numericAssociation = b;
      else if (key == "Emoji" && parseBool(b))
        s.emoji = b;
      else if (key == "VvRawMode" && parseBool(b))
        s.vvRawMode = b;
      else if (key == "ContinuousPunctuation" && parseBool(b)) {
        s.continuousPunctuation = b;
        hasPunct = true;
      } else if (key == "JapaneseContinuousPunctuation" && parseBool(b)) {
        if (!hasPunct)
          s.continuousPunctuation = b;
      } else if (key == "AutoPairSymbols" && parseBool(b))
        s.autoPairSymbols = b;
      else if (key == "Simplification" && parseBool(b))
        s.simplification = b;
      else if (key == "ChineseCorrection" && parseBool(b))
        s.chineseCorrection = b;
      else if (key == "ChineseDirectSymbols" && parseBool(b))
        s.chineseDirectSymbols = b;
      else if (key == "FullShape" && parseBool(b))
        s.fullShape = b;
      else if (key == "JapaneseDirectSelect" && parseBool(b))
        s.japaneseDirectSelect = b;
      else if (key == "JapaneseCorrection" && parseBool(b))
        s.japaneseCorrection = b;
      else if (key == "JapaneseDirectSymbols" && parseBool(b))
        s.japaneseDirectSymbols = b;
      else if (key == "PrevPage" && parseString(str))
        s.prevPage = std::move(str);
      else if (key == "NextPage" && parseString(str))
        s.nextPage = std::move(str);
      else if (key == "Retroflex" && parseBool(b))
        s.retroflex = b;
      else if (key == "InitialNL" && parseBool(b))
        s.initialNL = b;
      else if (key == "Nasal" && parseBool(b))
        s.nasal = b;
      else if (key == "JapaneseFuzzyVoicing" && parseBool(b))
        s.japaneseFuzzyVoicing = b;
      else if (key == "JapaneseFuzzyLongVowel" && parseBool(b))
        s.japaneseFuzzyLongVowel = b;
      else if (key == "JapaneseFuzzyGeminate" && parseBool(b))
        s.japaneseFuzzyGeminate = b;
      else if (key == "JapaneseFuzzyYoon" && parseBool(b))
        s.japaneseFuzzyYoon = b;
      else if (key == "CustomWords" && parseString(str))
        s.customWords = std::move(str);
      else if (key == "VoiceEnabled" && parseBool(b))
        s.voiceEnabled = b;
      else if (key == "VoiceHoldKey" && parseString(str))
        s.voiceHoldKey = std::move(str);
      else if (key == "VoiceToggleKey" && parseString(str))
        s.voiceToggleKey = std::move(str);
      else if (key == "VoiceLanguage" && parseString(str))
        s.voiceLanguage = std::move(str);
      else if (key == "VoiceOutputMode" && parseString(str))
        s.voiceOutputMode = std::move(str);
      else if (key == "VoiceOverlayPosition" && parseString(str))
        s.voiceOverlayPosition = std::move(str);
      else if (key == "VoiceIdleUnloadMinutes" && parseInt(iv))
        s.voiceIdleUnloadMinutes = iv;
      else if (key == "VoiceShowPreview" && parseBool(b))
        s.voiceShowPreview = b;
      else if (key == "VoiceSoundCue" && parseBool(b))
        s.voiceSoundCue = b;
      else if (key == "VoicePostProcess" && parseBool(b))
        s.voicePostProcess = b;
      else if (key == "VoiceCommands" && parseBool(b))
        s.voiceCommands = b;
      else if (key == "ImmersiveEnabled" && parseBool(b))
        s.immersiveEnabled = b;
      else if (key == "ImmersiveFont" && parseString(str))
        s.immersiveFont = std::move(str);
      else if (key == "ImmersiveFontSize" && parseInt(iv))
        s.immersiveFontSize = iv;
      else
        matched = false;

      if (!matched && !skipValue())
        return;

      skipWs();
      if (pos >= text.size())
        return;
      if (text[pos] == '}')
        break;
      if (text[pos++] != ',')
        return;
    }

    if (!hasSwitch && (s.hotkey == "Ctrl+;" || s.hotkey == "Ctrl+J" ||
                       s.hotkey == "CapsLock" || s.hotkey == "Alt+Shift" ||
                       s.hotkey == "None"))
      s.switchShortcut = s.hotkey;
#ifdef _WIN32
    if (s.customHotkey == "Ctrl+;")
      s.switchShortcut = s.customHotkey;
#endif
  }
};

} // namespace

fs::path defaultSettingsPath() {
  if (auto overridePath = envStr("FINPUT_CONFIG"); !overridePath.empty())
    return fs::path(overridePath);
#ifdef _WIN32
  if (const auto *local = _wgetenv(L"LOCALAPPDATA"))
    return fs::path(local) / "Finput/profile/finput_settings.json";
  return fs::path("profile/finput_settings.json");
#else
  auto xdg = envStr("XDG_CONFIG_HOME");
  if (xdg.empty())
    xdg = envStr("HOME") + "/.config";
  return fs::path(xdg) / "finput" / "finput_settings.json";
#endif
}

fs::path userThemesDir(const fs::path &settingsPath) {
  auto base = settingsPath.empty() ? defaultSettingsPath() : settingsPath;
  if (base.has_parent_path())
    return base.parent_path() / "themes";
  return fs::path("themes");
}

bool isValidThemeId(const std::string &id) {
  if (id.empty() || id.size() > 64)
    return false;
  for (unsigned char c : id) {
    if (!(std::isalnum(c) || c == '.' || c == '_' || c == '-'))
      return false;
  }
  return id != "." && id != "..";
}

uint64_t settingsFileStamp(const fs::path &path) {
  std::error_code ec;
  const auto time = fs::last_write_time(path, ec);
  if (ec)
    return 0;
  const auto size = fs::file_size(path, ec);
  if (ec)
    return 0;
  uint64_t mix = static_cast<uint64_t>(time.time_since_epoch().count()) ^
                 (size * 0x9e3779b97f4a7c15ULL);
  return mix == 0 ? 1 : mix;
}

void normalizeSettings(Settings &s) {
  if (s.uiLanguage != "System" && s.uiLanguage != "zh" && s.uiLanguage != "ja")
    s.uiLanguage = "System";
  if (s.theme != "System" && s.theme != "Light" && s.theme != "Dark")
    s.theme = "System";
  if (s.colorScheme == "Blue")
    s.colorScheme = "Indigo";
  else if (s.colorScheme == "Purple")
    s.colorScheme = "Wisteria";
  else if (s.colorScheme == "Orange")
    s.colorScheme = "Amber";
  if (!isValidThemeId(s.colorScheme))
    s.colorScheme = "Green";
  if (!s.effectId.empty() && !isValidThemeId(s.effectId))
    s.effectId.clear();
  if (s.colorSeed < 0)
    s.colorSeed = 0;
  if (s.effectSeed < 0)
    s.effectSeed = 0;

  s.candidateFontSize = std::clamp(s.candidateFontSize, 9, 20);
  if (s.candidateLines < 1 || s.candidateLines > 3)
    s.candidateLines = 1;
  if (s.pageSize != 3 && s.pageSize != 5 && s.pageSize != 7 && s.pageSize != 9)
    s.pageSize = 7;

  if (s.inputLanguages != "both" && s.inputLanguages != "zh" &&
      s.inputLanguages != "ja")
    s.inputLanguages = "both";

  if (s.defaultInputLanguage != "system" && s.defaultInputLanguage != "zh" &&
      s.defaultInputLanguage != "ja" && s.defaultInputLanguage != "en")
    s.defaultInputLanguage = "system";
  if (s.inputLanguages == "zh" && s.defaultInputLanguage == "ja")
    s.defaultInputLanguage = "zh";
  else if (s.inputLanguages == "ja" && s.defaultInputLanguage == "zh")
    s.defaultInputLanguage = "ja";

  if (s.switchShortcut != "Ctrl+;" && s.switchShortcut != "Ctrl+J" &&
      s.switchShortcut != "CapsLock" && s.switchShortcut != "Alt+Shift" &&
      s.switchShortcut != "None")
    s.switchShortcut = "CapsLock";
  s.hotkey = s.switchShortcut;
  if (s.englishShortcut != "Ctrl+'" && s.englishShortcut != "Shift" &&
      s.englishShortcut != "None")
    s.englishShortcut = "Shift";

  if (s.prevPage.empty())
    s.prevPage = "[";
  if (s.nextPage.empty())
    s.nextPage = "]";

  if (s.voiceHoldKey != "None" && s.voiceHoldKey == s.voiceToggleKey)
    s.voiceToggleKey = "None";
  if (s.voiceLanguage != "auto" && s.voiceLanguage != "follow" &&
      s.voiceLanguage != "zh" && s.voiceLanguage != "ja" &&
      s.voiceLanguage != "en")
    s.voiceLanguage = "auto";
  if (s.voiceOutputMode != "live" && s.voiceOutputMode != "segment" &&
      s.voiceOutputMode != "final")
    s.voiceOutputMode = "segment";
  if (s.voiceOverlayPosition != "bottom" && s.voiceOverlayPosition != "top")
    s.voiceOverlayPosition = "bottom";
  if (s.voiceIdleUnloadMinutes != 5 && s.voiceIdleUnloadMinutes != 10 &&
      s.voiceIdleUnloadMinutes != 30 && s.voiceIdleUnloadMinutes != 0)
    s.voiceIdleUnloadMinutes = 10;

  s.immersiveFontSize = std::clamp(s.immersiveFontSize, 14, 40);
}

Settings loadSettings(const fs::path &path) {
  Settings s;
  std::ifstream in(path, std::ios::binary);
  if (!in)
    return s;
  std::ostringstream buf;
  buf << in.rdbuf();
  JsonScanner(buf.str()).parseInto(s);
  normalizeSettings(s);
  return s;
}

bool saveSettings(const fs::path &path, const Settings &input,
                  std::string *error) {
  Settings s = input;
  normalizeSettings(s);
  std::error_code ec;
  if (path.has_parent_path()) {
    fs::create_directories(path.parent_path(), ec);
    if (ec) {
      if (error)
        *error = "Cannot create directory: " + ec.message();
      return false;
    }
  }
  auto b = [](bool v) { return v ? "true" : "false"; };
  std::ostringstream out;
  out << "{\n"
      << "  \"UiLanguage\": " << escapeJson(s.uiLanguage) << ",\n"
      << "  \"Theme\": " << escapeJson(s.theme) << ",\n"
      << "  \"ColorScheme\": " << escapeJson(s.colorScheme) << ",\n"
      << "  \"ColorSeed\": " << s.colorSeed << ",\n"
      << "  \"ReduceMotion\": " << b(s.reduceMotion) << ",\n"
      << "  \"EffectId\": " << escapeJson(s.effectId) << ",\n"
      << "  \"EffectSeed\": " << s.effectSeed << ",\n"
      << "  \"ThemeOptions\": {";
  {
    bool firstPlugin = true;
    for (const auto &[pid, opts] : s.themeOptions) {
      if (!isValidThemeId(pid) || opts.empty())
        continue;
      if (!firstPlugin)
        out << ", ";
      firstPlugin = false;
      out << escapeJson(pid) << ": {";
      bool firstOpt = true;
      for (const auto &[ok, ov] : opts) {
        if (!firstOpt)
          out << ", ";
        firstOpt = false;
        out << escapeJson(ok) << ": " << escapeJson(ov);
      }
      out << "}";
    }
  }
  out << "},\n"
      << "  \"CandidateFont\": " << escapeJson(s.candidateFont) << ",\n"
      << "  \"CandidateFontSize\": " << s.candidateFontSize << ",\n"
      << "  \"Horizontal\": " << b(s.horizontal) << ",\n"
      << "  \"CandidateLines\": " << s.candidateLines << ",\n"
      << "  \"PageSize\": " << s.pageSize << ",\n"
      << "  \"InputLanguages\": " << escapeJson(s.inputLanguages) << ",\n"
      << "  \"DefaultInputLanguage\": " << escapeJson(s.defaultInputLanguage) << ",\n"
      << "  \"Hotkey\": " << escapeJson(s.hotkey) << ",\n"
      << "  \"CustomHotkey\": " << escapeJson(s.customHotkey) << ",\n"
      << "  \"SwitchShortcut\": " << escapeJson(s.switchShortcut) << ",\n"
      << "  \"EnglishShortcut\": " << escapeJson(s.englishShortcut) << ",\n"
      << "  \"AppInputModes\": {";
  for (size_t i = 0; i < s.appInputModes.size(); ++i) {
    if (i > 0)
      out << ", ";
    out << escapeJson(s.appInputModes[i].first) << ": "
        << escapeJson(s.appInputModes[i].second);
  }
  out << "},\n"
      << "  \"CandidateRerank\": " << b(s.candidateRerank) << ",\n"
      << "  \"PersonalLearning\": " << b(s.personalLearning) << ",\n"
      << "  \"Association\": " << b(s.association) << ",\n"
      << "  \"Completion\": " << b(s.completion) << ",\n"
      << "  \"EnglishMixed\": " << b(s.englishMixed) << ",\n"
      << "  \"UppercaseConversion\": " << b(s.uppercaseConversion) << ",\n"
      << "  \"NumericAssociation\": " << b(s.numericAssociation) << ",\n"
      << "  \"Emoji\": " << b(s.emoji) << ",\n"
      << "  \"VvRawMode\": " << b(s.vvRawMode) << ",\n"
      << "  \"ContinuousPunctuation\": " << b(s.continuousPunctuation) << ",\n"
      << "  \"AutoPairSymbols\": " << b(s.autoPairSymbols) << ",\n"
      << "  \"Simplification\": " << b(s.simplification) << ",\n"
      << "  \"ChineseCorrection\": " << b(s.chineseCorrection) << ",\n"
      << "  \"ChineseDirectSymbols\": " << b(s.chineseDirectSymbols) << ",\n"
      << "  \"FullShape\": " << b(s.fullShape) << ",\n"
      << "  \"JapaneseDirectSelect\": " << b(s.japaneseDirectSelect) << ",\n"
      << "  \"JapaneseCorrection\": " << b(s.japaneseCorrection) << ",\n"
      << "  \"JapaneseDirectSymbols\": " << b(s.japaneseDirectSymbols) << ",\n"
      << "  \"PrevPage\": " << escapeJson(s.prevPage) << ",\n"
      << "  \"NextPage\": " << escapeJson(s.nextPage) << ",\n"
      << "  \"Retroflex\": " << b(s.retroflex) << ",\n"
      << "  \"InitialNL\": " << b(s.initialNL) << ",\n"
      << "  \"Nasal\": " << b(s.nasal) << ",\n"
      << "  \"JapaneseFuzzyVoicing\": " << b(s.japaneseFuzzyVoicing) << ",\n"
      << "  \"JapaneseFuzzyLongVowel\": " << b(s.japaneseFuzzyLongVowel) << ",\n"
      << "  \"JapaneseFuzzyGeminate\": " << b(s.japaneseFuzzyGeminate) << ",\n"
      << "  \"JapaneseFuzzyYoon\": " << b(s.japaneseFuzzyYoon) << ",\n"
      << "  \"CustomWords\": " << escapeJson(s.customWords) << ",\n"
      << "  \"VoiceEnabled\": " << b(s.voiceEnabled) << ",\n"
      << "  \"VoiceHoldKey\": " << escapeJson(s.voiceHoldKey) << ",\n"
      << "  \"VoiceToggleKey\": " << escapeJson(s.voiceToggleKey) << ",\n"
      << "  \"VoiceLanguage\": " << escapeJson(s.voiceLanguage) << ",\n"
      << "  \"VoiceOutputMode\": " << escapeJson(s.voiceOutputMode) << ",\n"
      << "  \"VoiceOverlayPosition\": " << escapeJson(s.voiceOverlayPosition) << ",\n"
      << "  \"VoiceIdleUnloadMinutes\": " << s.voiceIdleUnloadMinutes << ",\n"
      << "  \"VoiceShowPreview\": " << b(s.voiceShowPreview) << ",\n"
      << "  \"VoiceSoundCue\": " << b(s.voiceSoundCue) << ",\n"
      << "  \"VoicePostProcess\": " << b(s.voicePostProcess) << ",\n"
      << "  \"VoiceCommands\": " << b(s.voiceCommands) << ",\n"
      << "  \"ImmersiveEnabled\": " << b(s.immersiveEnabled) << ",\n"
      << "  \"ImmersiveFont\": " << escapeJson(s.immersiveFont) << ",\n"
      << "  \"ImmersiveFontSize\": " << s.immersiveFontSize << "\n"
      << "}\n";

  auto tmp = path;
  tmp += ".tmp";
  {
    std::ofstream file(tmp, std::ios::binary | std::ios::trunc);
    if (!file) {
      if (error)
        *error = "Cannot open temporary settings file for writing";
      return false;
    }
    file << out.str();
    file.flush();
    if (!file) {
      if (error)
        *error = "Failed writing settings file";
      return false;
    }
  }
  fs::rename(tmp, path, ec);
  if (ec) {
    fs::remove(tmp, ec);
    if (error)
      *error = "Cannot finalize settings file: " + ec.message();
    return false;
  }
  return true;
}

std::string rimePageKey(const std::string &uiKey, const std::string &fallback) {
  auto trim = [](std::string_view sv) {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front())))
      sv.remove_prefix(1);
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back())))
      sv.remove_suffix(1);
    return std::string(sv);
  };
  const std::string k = trim(uiKey);
  if (k == ",")
    return "comma";
  if (k == ".")
    return "period";
  if (k == "[")
    return "bracketleft";
  if (k == "]")
    return "bracketright";
  if (k == "-")
    return "minus";
  if (k == "=")
    return "equal";
  if (k == "Page Up" || k == "Page_Up")
    return "Page_Up";
  if (k == "Page Down" || k == "Page_Down")
    return "Page_Down";
  if (k == "Ctrl+Left" || k == "Control+Left")
    return "Control+Left";
  if (k == "Ctrl+Right" || k == "Control+Right")
    return "Control+Right";
  // Allow clean Rime key identifiers without YAML metacharacters.
  if (!k.empty() && k.size() <= 32 &&
      std::all_of(k.begin(), k.end(), [](unsigned char c) {
        return std::isalnum(c) || c == '_' || c == '+';
      })) {
    return k;
  }
  return fallback;
}

bool hasChineseFuzzy(const Settings &s) {
  return s.retroflex || s.initialNL || s.nasal;
}

std::string schemaSettingsSignature(const Settings &s) {
  std::ostringstream out;
  out << "ps=" << std::clamp(s.pageSize * s.candidateLines, 3, 27)
      << ";prev=" << rimePageKey(s.prevPage, "bracketleft")
      << ";next=" << rimePageKey(s.nextPage, "bracketright")
      << ";rf=" << s.retroflex << ";nl=" << s.initialNL << ";ns=" << s.nasal
      << ";w=" << s.customWords;
  return out.str();
}

std::string buildOptionsYaml(const Settings &input) {
  Settings s = input;
  normalizeSettings(s);

  std::string prev = rimePageKey(s.prevPage, "bracketleft");
  std::string next = rimePageKey(s.nextPage, "bracketright");
  if (prev == next) {
    prev = "bracketleft";
    next = "bracketright";
  }

  // Parse custom words: "<zh|ja> <reading> <word...>"
  struct WordGroup {
    std::string reading;
    std::vector<std::string> words;
  };
  auto parseWords = [&](const char *lang) {
    std::vector<WordGroup> groups;
    std::istringstream in(s.customWords);
    std::string line;
    size_t count = 0;
    while (std::getline(in, line) && count < 10000) {
      if (!line.empty() && line.back() == '\r')
        line.pop_back();
      size_t p = 0;
      auto skipWs = [&]() {
        while (p < line.size() &&
               std::isspace(static_cast<unsigned char>(line[p])))
          ++p;
      };
      auto nextTok = [&]() -> std::string {
        skipWs();
        size_t start = p;
        while (p < line.size() &&
               !std::isspace(static_cast<unsigned char>(line[p])))
          ++p;
        return line.substr(start, p - start);
      };
      std::string l = nextTok();
      if (l.empty() || l[0] == '#')
        continue;
      if (l != lang)
        continue;
      std::string reading = nextTok();
      skipWs();
      if (reading.empty() || reading.size() > 64 || p >= line.size())
        continue;
      bool validReading =
          std::all_of(reading.begin(), reading.end(), [](unsigned char c) {
            return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                   c == '\'' || c == '_' || c == '-';
          });
      if (!validReading)
        continue;
      std::string word = line.substr(p);
      while (!word.empty() &&
             std::isspace(static_cast<unsigned char>(word.back())))
        word.pop_back();
      if (word.empty())
        continue;

      auto it = std::find_if(groups.begin(), groups.end(),
                             [&](const WordGroup &g) {
                               return g.reading == reading;
                             });
      if (it == groups.end()) {
        groups.push_back({reading, {word}});
        ++count;
      } else if (std::find(it->words.begin(), it->words.end(), word) ==
                 it->words.end()) {
        it->words.push_back(word);
        ++count;
      }
    }
    return groups;
  };

  auto quoteYaml = [](const std::string &v) {
    std::string out = "'";
    for (char c : v) {
      if (c == '\'')
        out += "''";
      else if (c != '\n' && c != '\r')
        out.push_back(c);
    }
    out.push_back('\'');
    return out;
  };

  auto emitWords = [&](std::ostringstream &out, const char *lang) {
    for (const auto &g : parseWords(lang)) {
      out << "  finput_words/" << g.reading << ": [";
      for (size_t i = 0; i < g.words.size(); ++i) {
        if (i > 0)
          out << ", ";
        out << quoteYaml(g.words[i]);
      }
      out << "]\n";
    }
  };

  auto b = [](bool v) { return v ? "true" : "false"; };
  int effectivePageSize = std::clamp(s.pageSize * s.candidateLines, 3, 27);

  std::ostringstream out;
  out << "common:\n"
      << "  menu/page_size: " << effectivePageSize << "\n"
      << "  finput_page/prev: " << prev << "\n"
      << "  finput_page/next: " << next << "\n"
      << "  finput/learning: " << b(s.personalLearning) << "\n"
      << "  translator/enable_user_dict: " << b(s.personalLearning) << "\n"
      << "  finput/rerank: " << b(s.candidateRerank) << "\n"
      << "  finput/associate: " << b(s.association) << "\n"
      << "  finput/completion: " << b(s.completion) << "\n"
      << "  finput/english_mixed: " << b(s.englishMixed) << "\n"
      << "  finput/uppercase_conversion: " << b(s.uppercaseConversion) << "\n"
      << "  finput/numeric: " << b(s.numericAssociation) << "\n"
      << "  finput/vv_raw_mode: " << b(s.vvRawMode) << "\n"
      << "  finput/continuous_punctuation: " << b(s.continuousPunctuation)
      << "\n"
      << "  finput/auto_pair_symbols: " << b(s.autoPairSymbols) << "\n"
      << "  ascii_composer/switch_key/Shift_L: noop\n"
      << "  ascii_composer/switch_key/Shift_R: noop\n"
      << "chinese:\n"
      << "  finput/direct_symbols: " << b(s.chineseDirectSymbols) << "\n"
      << "  finput/zh_correction: " << b(s.chineseCorrection) << "\n";
  emitWords(out, "zh");
  out << "  speller/algebra:\n"
      << "    __patch:\n";
  if (s.retroflex)
    out << "      - pinyin:/zh_z_bufen\n";
  if (s.initialNL)
    out << "      - pinyin:/n_l_bufen\n";
  if (s.nasal)
    out << "      - pinyin:/en_eng_bufen\n";
  out << "      - pinyin:/abbreviation\n"
      << "      - pinyin:/spelling_correction\n"
      << "      - pinyin:/key_correction\n"
      << "japanese:\n"
      << "  finput/direct_symbols: " << b(s.japaneseDirectSymbols) << "\n"
      << "  finput/ja_correction: " << b(s.japaneseCorrection) << "\n"
      << "  finput/ja_direct_select: " << b(s.japaneseDirectSelect) << "\n"
      << "  finput/ja_fuzzy_voicing: " << b(s.japaneseFuzzyVoicing) << "\n"
      << "  finput/ja_fuzzy_long_vowel: " << b(s.japaneseFuzzyLongVowel)
      << "\n"
      << "  finput/ja_fuzzy_geminate: " << b(s.japaneseFuzzyGeminate) << "\n"
      << "  finput/ja_fuzzy_yoon: " << b(s.japaneseFuzzyYoon) << "\n";
  emitWords(out, "ja");
  return out.str();
}

} // namespace finput
