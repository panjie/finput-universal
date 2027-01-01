#pragma once
#if !defined(__i386__) && !defined(_M_IX86) && !defined(__x86_64__) &&          \
    !defined(_M_X64) && !defined(__aarch64__) && !defined(_M_ARM64)
#error Finput requires an x86, x64 or ARM64 target
#endif
#ifndef UNICODE
#define UNICODE
#endif
#define _UNICODE
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <windows.h>

#include <oleauto.h>
#include <shlobj.h>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
namespace fs = std::filesystem;
inline const GUID tipId = {0x792cd9c4,
                           0x3dbd,
                           0x4764,
                           {0xa8, 0x72, 0x9f, 0xa4, 0x7a, 0x63, 0x8a, 0x1c}};
inline const GUID profileId = {
    0xbf67812a,
    0x0d45,
    0x456a,
    {0xa2, 0xed, 0x58, 0x2a, 0x68, 0xa3, 0x81, 0xbb}};
inline const GUID japaneseProfileId = {
    0xfed60347, 0x4472, 0x43d5, {0xa8, 0x32, 0x3e, 0x35, 0xf4, 0x83, 0xfb, 0x42}};
constexpr LANGID chineseLanguage = 0x0804, japaneseLanguage = 0x0411;
inline const GUID &profileFor(LANGID language) {
  return language == japaneseLanguage ? japaneseProfileId : profileId;
}
inline const GUID engineId = {0x14ef425a,
                              0xbccd,
                              0x4140,
                              {0xa3, 0x04, 0x15, 0x69, 0xab, 0x7d, 0x28, 0xe1}};
inline const GUID inputMode = {
    0x2c77a81e,
    0x41cc,
    0x4178,
    {0xa3, 0xa7, 0x5f, 0x8a, 0x98, 0x75, 0x68, 0xe6}};
enum Operation { State = 1, Key, Cancel, Rebuild, Choose, OpenSettings, Grid, ChooseAbsolute, GridKey, SetLanguage, SegmentHit, UiSettings, LeaveEnglish, EnableCommitCaret, SetContext, OpenImmersive, ManageWords, SetEditorContext, MovePinyinCaret, UiTheme, PrepareRebuild, PublishRebuild };
constexpr size_t maxRightChars = 16;
constexpr size_t maxLeftChars = 64;
constexpr size_t maxEditorChars = maxLeftChars + maxRightChars + 16 + 2;
constexpr wchar_t contextSeparator = 2;
constexpr int supportsCommitCaret = 1; // EnableCommitCaret argument b
constexpr int gridExtent = 5;
constexpr std::wstring_view candidateDigits = L"1234567890";
constexpr wchar_t defaultCandidateFont[] = L"Noto Sans SC Light";
constexpr int defaultCandidateFontSize = 12; // Points.
constexpr wchar_t defaultImmersiveFont[] = L"Noto Serif SC";
constexpr int defaultImmersiveFontSize = 22; // Points.
constexpr int minImmersiveFontSize = 14;
constexpr int maxImmersiveFontSize = 40;
constexpr int kRandomColorCount = 6;
struct CandidateGridLayout {
  int columns, rows;
  int size() const { return columns * rows; }
};
enum class InputMode { Chinese, Japanese, English };
enum CandidateMark { NoMark, UserWordMark, LearnedWordMark, ModelWordMark, CompletionMark };
inline UINT dpiForMonitorOrWindow(HMONITOR monitor, HWND fallback) {
  UINT dpi = fallback ? GetDpiForWindow(fallback) : 0;
  if (monitor && fallback &&
      GetAwarenessFromDpiAwarenessContext(GetWindowDpiAwarenessContext(fallback)) ==
          DPI_AWARENESS_PER_MONITOR_AWARE) {
    using GetDpiForMonitorFn = HRESULT(WINAPI *)(HMONITOR, int, UINT *, UINT *);
    static auto getDpiForMonitor = []() -> GetDpiForMonitorFn {
      HMODULE shcore = LoadLibraryExW(L"shcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
      return shcore ? reinterpret_cast<GetDpiForMonitorFn>(
                          GetProcAddress(shcore, "GetDpiForMonitor"))
                    : nullptr;
    }();
    UINT x = 0, y = 0;
    if (getDpiForMonitor && SUCCEEDED(getDpiForMonitor(monitor, 0, &x, &y)) && x)
      dpi = x;
  }
  return dpi ? dpi : 96;
}
struct ReadingPart {
  wchar_t kind;
  int unit;
  std::wstring text;
};
struct StudioClause {
  int index = 0;
  int firstUnit = 0;
  int lastUnit = 0;
  bool active = false;
  bool locked = false;
  bool uncertain = false;
  bool literal = false;
  bool punct = false;
  std::wstring text;
  std::wstring reading;
};
struct StudioState {
  bool active = false;
  bool spelling = false;
  bool japanese = false;
  int activeClause = 0;
  int page = 0;
  int pageCount = 1;
  std::vector<StudioClause> clauses;
};
inline constexpr size_t kMaxStudioInputBytes = 240;
namespace StudioAction {
inline constexpr int FocusBase = -1000;
inline constexpr int Shrink = -2001;
inline constexpr int Expand = -2002;
inline constexpr int ToggleLock = -2003;
inline constexpr int CommitAll = -2004;
inline constexpr int AcceptPick = -2005;
inline constexpr int focusClause(int oneBasedIndex) { return FocusBase - oneBasedIndex; }
} // namespace StudioAction
enum class VoiceOutputMode { Live, Segment, Final };
struct VoiceSettings {
  VoiceOutputMode outputMode = VoiceOutputMode::Segment;
  bool enabled = false;
  std::wstring holdKey = L"Right Alt";
  std::wstring toggleKey = L"Ctrl+Alt+Space";
  std::wstring language = L"auto"; // "auto", "follow", "zh", "ja", "en"
  std::wstring position = L"bottom"; // "bottom", "top"
  int idleUnloadMinutes = 10; // 0 = never
  bool showPreview = true;
  bool soundCue = true;
  bool postProcess = true;
  bool commands = true;
};
struct ImmersiveSettings {
  bool enabled = true;
  std::wstring font = defaultImmersiveFont;
  int fontSize = defaultImmersiveFontSize;
};
struct KeyChord {
  int sym = 0, mask = 0;
  bool matches(int key, int modifiers) const { return sym && key == sym && modifiers == mask; }
};

// Only Ctrl chords and function keys need an explicit binding to get past
// the TIP's shortcut filter. Other paging keys follow the normal text/edit path.
inline KeyChord parseShortcut(std::wstring_view key) {
  int mask = 0;
  for (;;) {
    if (key.size() > 8 && key.substr(0, 8) == L"Control+") {
      mask |= 4;
      key.remove_prefix(8);
    } else if (key.size() > 6 && key.substr(0, 6) == L"Shift+") {
      mask |= 1;
      key.remove_prefix(6);
    } else {
      break;
    }
  }
  int sym = 0;
  if (key.size() == 2 && key[0] == L'F' && key[1] >= L'1' && key[1] <= L'9') {
    sym = 0xffbe + key[1] - L'1';
  } else if (key.size() == 3 && key.substr(0, 2) == L"F1" && key[2] >= L'0' && key[2] <= L'2') {
    sym = 0xffc7 + key[2] - L'0';
  } else if (mask & 4) {
    if (key == L"Left") sym = 0xff51;
    else if (key == L"Right") sym = 0xff53;
    else if (key == L"Tab") sym = 0xff09;
    else if (key == L"space") sym = 0x20;
    else if (mask == 4 && key == L"semicolon") sym = ';';
    else if (mask == 4 && key == L"grave") sym = '`';
    else if (mask == 4 && key == L"comma") sym = ',';
    else if (mask == 4 && key == L"period") sym = '.';
    else if (mask == 4 && key == L"slash") sym = '/';
    else if (mask == 4 && key == L"minus") sym = '-';
    else if (mask == 4 && key == L"equal") sym = '=';
    else if (mask == 4 && key == L"bracketleft") sym = '[';
    else if (mask == 4 && key == L"bracketright") sym = ']';
    else if (mask == 4 && key == L"backslash") sym = '\\';
    else if (mask == 4 && key == L"apostrophe") sym = '\'';
    else if (key.size() == 1) {
      wchar_t ch = key[0];
      if (ch >= L'a' && ch <= L'z')
        sym = (mask & 1) ? static_cast<int>(ch - L'a' + L'A') : static_cast<int>(ch);
      else if (ch >= L'A' && ch <= L'Z' && (mask & 1))
        sym = static_cast<int>(ch);
      else if (ch >= L'0' && ch <= L'9' && mask == 4)
        sym = static_cast<int>(ch);
    }
  }
  if (!sym) return {};
  if ((mask & 4) || (sym >= 0xffbe && sym <= 0xffc9 && mask == 0))
    return {sym, mask};
  return {};
}

// Local wall-clock hours since 1601, matching Preferences.LocalHour even
// in time zones whose UTC offsets are not a whole number of hours.
inline UINT appearanceHour() {
  SYSTEMTIME now{};
  FILETIME ft{};
  GetLocalTime(&now);
  SystemTimeToFileTime(&now, &ft);
  return static_cast<UINT>(((static_cast<ULONGLONG>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime) / 36000000000ULL);
}

// Keep in sync with Preferences.HourlyIndex. Odd hours skip both even neighbors.
inline int hourlyIndex(UINT seed, UINT hour, int count) {
  if (count <= 1) return 0;
  auto draw = [seed](UINT h, int n) {
    UINT x = seed + h * 0x9e3779b9u;
    x = (x ^ (x >> 16)) * 0x7feb352du;
    x = (x ^ (x >> 15)) * 0x846ca68bu;
    return static_cast<int>((x ^ (x >> 16)) % n);
  };
  if (count == 2 || !(hour & 1)) return draw(hour, count);
  const int a = draw(hour - 1, count), b = draw(hour + 1, count);
  int index = draw(hour, count - (a == b ? 1 : 2));
  if (index >= std::min(a, b)) ++index;
  if (a != b && index >= std::max(a, b)) ++index;
  return index;
}

struct Appearance {
  std::shared_ptr<const std::wstring> hourlySource;
  UINT hour = 0;
  bool horizontal = true;
  int lines = 1, perLine = 5;
  UINT darkMode = 2;
  UINT japaneseUI = 2;
  bool chineseEnabled = true;
  bool japaneseEnabled = true;
  bool capsSwitch = true; // Caps Lock taps switch languages unless another key is configured.
  bool altShiftSwitch = false; // Clean Alt+Shift release switches languages when configured.
  bool autoPairSymbols = false;
  bool emoji = false;
  std::wstring effect;
  std::wstring font = defaultCandidateFont;
  int fontSize = defaultCandidateFontSize;
  std::wstring colorScheme;
  std::wstring lightBackgroundGradient, darkBackgroundGradient;
  std::wstring lightBackgroundWaves, darkBackgroundWaves;
  std::wstring lightBackground, lightInk, lightSoft, lightTint, lightLine, lightMark, lightAccent;
  std::wstring darkBackground, darkInk, darkSoft, darkTint, darkLine, darkMark, darkAccent;
  std::optional<InputMode> defaultInputMode;
  std::vector<std::pair<std::wstring, InputMode>> appInputModes;
  KeyChord languageKey, prevPageKey, nextPageKey;
  std::vector<KeyChord> luaKeys;
  VoiceSettings voice;
  ImmersiveSettings immersive;

  std::optional<InputMode> appInputMode(std::wstring_view process) const {
    for (const auto &[name, mode] : appInputModes) {
      if (CompareStringOrdinal(name.data(), static_cast<int>(name.size()),
                               process.data(), static_cast<int>(process.size()), TRUE) == CSTR_EQUAL)
        return mode;
    }
    return std::nullopt;
  }
};
// Read appearance.ini as UTF-16 text. The broker returns this text to an
// AppContainer TIP over the input pipe, where the user's profile is unreadable.
inline std::wstring readAppearanceText(const fs::path &ini) {
  HANDLE file = CreateFileW(ini.c_str(), GENERIC_READ,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE)
    return {};
  LARGE_INTEGER size{};
  std::vector<BYTE> raw;
  if (GetFileSizeEx(file, &size) && size.QuadPart > 0 && size.QuadPart <= 65536) {
    raw.resize(static_cast<size_t>(size.QuadPart));
    DWORD read = 0;
    if (!ReadFile(file, raw.data(), static_cast<DWORD>(raw.size()), &read, nullptr))
      raw.clear();
    else
      raw.resize(read);
  }
  CloseHandle(file);
  if (raw.empty())
    return {};
  std::wstring text;
  if (raw.size() >= 2 && raw[0] == 0xFF && raw[1] == 0xFE) {
    size_t chars = (raw.size() - 2) / sizeof(wchar_t);
    text.resize(chars);
    memcpy(text.data(), raw.data() + 2, chars * sizeof(wchar_t));
  } else {
    size_t offset = raw.size() >= 3 && raw[0] == 0xEF && raw[1] == 0xBB && raw[2] == 0xBF ? 3 : 0;
    int len = MultiByteToWideChar(CP_UTF8, 0, reinterpret_cast<const char *>(raw.data() + offset),
                                  static_cast<int>(raw.size() - offset), nullptr, 0);
    if (len <= 0)
      len = MultiByteToWideChar(CP_ACP, 0, reinterpret_cast<const char *>(raw.data() + offset),
                                static_cast<int>(raw.size() - offset), nullptr, 0);
    if (len > 0) {
      text.resize(len);
      if (!MultiByteToWideChar(CP_UTF8, 0, reinterpret_cast<const char *>(raw.data() + offset),
                               static_cast<int>(raw.size() - offset), text.data(), len))
        MultiByteToWideChar(CP_ACP, 0, reinterpret_cast<const char *>(raw.data() + offset),
                            static_cast<int>(raw.size() - offset), text.data(), len);
    }
  }
  return text;
}
// Parse appearance.ini in a single pass instead of ~20 GetPrivateProfile calls.
inline Appearance parseAppearance(std::wstring_view text, UINT hour = appearanceHour()) {
  Appearance result;
  int colorSeed = 0;
  std::wstring colorSection;
  auto trim = [](std::wstring_view s) {
    while (!s.empty() && (s.front() == L' ' || s.front() == L'\t' || s.front() == L'\r'))
      s.remove_prefix(1);
    while (!s.empty() && (s.back() == L' ' || s.back() == L'\t' || s.back() == L'\r'))
      s.remove_suffix(1);
    return s;
  };
  auto parseInt = [](std::wstring_view v, int fallback) {
    if (v.empty())
      return fallback;
    std::wstring copy(v);
    wchar_t *end = nullptr;
    long n = wcstol(copy.c_str(), &end, 10);
    return end == copy.c_str() ? fallback : static_cast<int>(n);
  };
  auto parseInputMode = [](std::wstring_view language) -> std::optional<InputMode> {
    if (language == L"zh") return InputMode::Chinese;
    if (language == L"ja") return InputMode::Japanese;
    if (language == L"en") return InputMode::English;
    return std::nullopt;
  };
  enum class Section { Other, Ui, AppInputModes, KeyBindings, Voice, Immersive };
  Section section = Section::Other;
  size_t pos = 0;
  while (pos < text.size()) {
    size_t eol = text.find(L'\n', pos);
    if (eol == std::wstring::npos)
      eol = text.size();
    auto line = trim(text.substr(pos, eol - pos));
    pos = eol + 1;
    if (line.empty() || line.front() == L';' || line.front() == L'#')
      continue;
    if (line.front() == L'[' && line.back() == L']') {
      auto name = trim(line.substr(1, line.size() - 2));
      section = !colorSection.empty() && name == colorSection ? Section::Ui :
           name == L"app_input_modes" ? Section::AppInputModes :
           name == L"key_bindings" ? Section::KeyBindings :
           name.size() == 2 && _wcsnicmp(name.data(), L"ui", 2) == 0 ? Section::Ui :
           name.size() == 5 && _wcsnicmp(name.data(), L"voice", 5) == 0 ? Section::Voice :
           name.size() == 9 && _wcsnicmp(name.data(), L"immersive", 9) == 0 ? Section::Immersive : Section::Other;
      continue;
    }
    if (section == Section::Other)
      continue;
    size_t eq = line.find(L'=');
    if (eq == std::wstring_view::npos)
      continue;
    auto key = trim(line.substr(0, eq));
    auto value = trim(line.substr(eq + 1));
    if (section == Section::KeyBindings) {
      if (key == L"language") result.languageKey = parseShortcut(value);
      else if (key == L"lua") {
        auto chord = parseShortcut(value);
        if (chord.sym) result.luaKeys.push_back(chord);
      }
      else if (key == L"prev_page") result.prevPageKey = parseShortcut(value);
      else if (key == L"next_page") result.nextPageKey = parseShortcut(value);
      continue;
    }
    if (section == Section::AppInputModes) {
      if (value.empty())
        continue;
      if (auto mode = parseInputMode(key))
        result.appInputModes.emplace_back(value, *mode);
      continue;
    }
    auto isKey = [&](const wchar_t *name) {
      size_t len = wcslen(name);
      return key.size() == len && _wcsnicmp(key.data(), name, len) == 0;
    };
    if (section == Section::Voice) {
      if (isKey(L"enabled")) result.voice.enabled = parseInt(value, 0) != 0;
      else if (isKey(L"hold_key") && !value.empty()) result.voice.holdKey.assign(value);
      else if (isKey(L"toggle_key") && !value.empty()) result.voice.toggleKey.assign(value);
      else if (isKey(L"language") && !value.empty()) result.voice.language.assign(value);
      else if (isKey(L"output_mode"))
        result.voice.outputMode = value == L"live" ? VoiceOutputMode::Live :
                                  value == L"final" ? VoiceOutputMode::Final : VoiceOutputMode::Segment;
      else if (isKey(L"position") && !value.empty()) result.voice.position.assign(value);
      else if (isKey(L"idle_unload")) result.voice.idleUnloadMinutes = std::clamp(parseInt(value, 10), 0, 120);
      else if (isKey(L"preview")) result.voice.showPreview = parseInt(value, 1) != 0;
      else if (isKey(L"sound")) result.voice.soundCue = parseInt(value, 1) != 0;
      else if (isKey(L"post_process")) result.voice.postProcess = parseInt(value, 1) != 0;
      else if (isKey(L"commands")) result.voice.commands = parseInt(value, 1) != 0;
      continue;
    }
    if (section == Section::Immersive) {
      if (isKey(L"enabled")) result.immersive.enabled = parseInt(value, 1) != 0;
      else if (isKey(L"font") && !value.empty() && value.size() < 64) result.immersive.font.assign(value);
      else if (isKey(L"font_size")) {
        int n = parseInt(value, defaultImmersiveFontSize);
        result.immersive.fontSize =
            n >= minImmersiveFontSize && n <= maxImmersiveFontSize ? n : defaultImmersiveFontSize;
      }
      continue;
    }
    if (isKey(L"horizontal")) result.horizontal = parseInt(value, 1) != 0;
    else if (isKey(L"lines")) result.lines = std::clamp(parseInt(value, 1), 1, 3);
    else if (isKey(L"per_line")) {
      int n = parseInt(value, 5);
      result.perLine = n >= 1 && n <= 9 ? n : 5;
    } else if (isKey(L"dark")) result.darkMode = static_cast<UINT>(parseInt(value, 2));
    else if (isKey(L"japanese_ui")) result.japaneseUI = static_cast<UINT>(parseInt(value, 2));
    else if (isKey(L"input_languages")) {
      result.chineseEnabled = value != L"ja";
      result.japaneseEnabled = value != L"zh";
    }
    else if (isKey(L"default_input_language")) result.defaultInputMode = parseInputMode(value);
    else if (isKey(L"caps_switch")) result.capsSwitch = parseInt(value, 1) != 0;
    else if (isKey(L"alt_shift_switch")) result.altShiftSwitch = parseInt(value, 0) != 0;
    else if (isKey(L"auto_pair_symbols")) result.autoPairSymbols = parseInt(value, 0) != 0;
    else if (isKey(L"emoji")) result.emoji = parseInt(value, 0) != 0;
    else if (isKey(L"effect")) result.effect.assign(value);
    else if (isKey(L"font") && !value.empty() && value.size() < LF_FACESIZE) result.font.assign(value);
    else if (isKey(L"font_size")) {
      int n = parseInt(value, defaultCandidateFontSize);
      result.fontSize = n >= 9 && n <= 20 ? n : defaultCandidateFontSize;
    }
    else if (isKey(L"color_seed")) {
      colorSeed = parseInt(value, 0);
      if (colorSeed > 0)
        colorSection = L"hour_color_" + std::to_wstring(hourlyIndex(colorSeed, hour, kRandomColorCount));
    }
    else if (isKey(L"color")) result.colorScheme.assign(value);
    else if (isKey(L"light_background_gradient") || isKey(L"light_background_cycle"))
      result.lightBackgroundGradient.assign(value);
    else if (isKey(L"dark_background_gradient") || isKey(L"dark_background_cycle"))
      result.darkBackgroundGradient.assign(value);
    else if (isKey(L"light_background_waves")) result.lightBackgroundWaves.assign(value);
    else if (isKey(L"dark_background_waves")) result.darkBackgroundWaves.assign(value);
    else if (isKey(L"light_background")) result.lightBackground.assign(value);
    else if (isKey(L"light_ink")) result.lightInk.assign(value);
    else if (isKey(L"light_soft")) result.lightSoft.assign(value);
    else if (isKey(L"light_tint")) result.lightTint.assign(value);
    else if (isKey(L"light_line")) result.lightLine.assign(value);
    else if (isKey(L"light_mark")) result.lightMark.assign(value);
    else if (isKey(L"light_accent")) result.lightAccent.assign(value);
    else if (isKey(L"dark_background")) result.darkBackground.assign(value);
    else if (isKey(L"dark_ink")) result.darkInk.assign(value);
    else if (isKey(L"dark_soft")) result.darkSoft.assign(value);
    else if (isKey(L"dark_tint")) result.darkTint.assign(value);
    else if (isKey(L"dark_line")) result.darkLine.assign(value);
    else if (isKey(L"dark_mark")) result.darkMark.assign(value);
    else if (isKey(L"dark_accent")) result.darkAccent.assign(value);
  }
  if (!colorSection.empty()) {
    result.hourlySource = std::make_shared<const std::wstring>(text);
    result.hour = hour;
  }
  return result;
}

inline bool refreshHourly(Appearance &ui) {
  if (!ui.hourlySource) return false;
  UINT hour = appearanceHour();
  if (ui.hour == hour) return false;
  ui = parseAppearance(*ui.hourlySource, hour);
  return true;
}

inline std::shared_ptr<const Appearance> readAppearancePtr(const fs::path &ini) {
  struct Cache {
    std::mutex mutex;
    fs::path path;
    bool valid = false;
    bool exists = false;
    FILETIME mtime{};
    DWORD sizeLow = 0, sizeHigh = 0;
    std::shared_ptr<const Appearance> value;
  };
  static Cache cache;
  WIN32_FILE_ATTRIBUTE_DATA attr{};
  const bool exists = GetFileAttributesExW(ini.c_str(), GetFileExInfoStandard, &attr) != FALSE;
  {
    std::lock_guard<std::mutex> lock(cache.mutex);
    if (cache.valid && cache.path == ini && cache.exists == exists &&
        (!exists || (cache.mtime.dwLowDateTime == attr.ftLastWriteTime.dwLowDateTime &&
                     cache.mtime.dwHighDateTime == attr.ftLastWriteTime.dwHighDateTime &&
                     cache.sizeLow == attr.nFileSizeLow &&
                     cache.sizeHigh == attr.nFileSizeHigh))) {
      if (cache.value && cache.value->hourlySource && cache.value->hour != appearanceHour()) {
        auto updated = std::make_shared<Appearance>(*cache.value);
        refreshHourly(*updated);
        cache.value = std::move(updated);
      }
      return cache.value;
    }
  }
  auto parsed = std::make_shared<Appearance>(
      exists ? parseAppearance(readAppearanceText(ini)) : Appearance{});
  {
    std::lock_guard<std::mutex> lock(cache.mutex);
    cache.path = ini;
    cache.exists = exists;
    if (exists) {
      cache.mtime = attr.ftLastWriteTime;
      cache.sizeLow = attr.nFileSizeLow;
      cache.sizeHigh = attr.nFileSizeHigh;
    } else {
      cache.mtime = {};
      cache.sizeLow = cache.sizeHigh = 0;
    }
    cache.value = parsed;
    cache.valid = true;
  }
  return parsed;
}
inline Appearance readAppearance(const fs::path &ini) {
  return *readAppearancePtr(ini);
}
inline CandidateGridLayout candidateGridLayout(const Appearance &ui) {
  return ui.horizontal ? CandidateGridLayout{ui.perLine, gridExtent}
                       : CandidateGridLayout{gridExtent, ui.perLine};
}
inline CandidateGridLayout candidateGridLayout(const fs::path &ini) {
  return candidateGridLayout(*readAppearancePtr(ini));
}
inline fs::path moduleDir(HMODULE m = nullptr) {
  wchar_t path[32768];
  DWORD size = GetModuleFileNameW(m, path, 32768);
  return fs::path(std::wstring(path, size)).parent_path();
}
inline std::wstring readCurrentUserRegString64(const wchar_t *subKey,
                                               const wchar_t *valueName) {
  HKEY key = nullptr;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, subKey, 0,
                    KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS)
    return {};
  DWORD type = 0, size = 0;
  std::wstring value;
  if (RegQueryValueExW(key, valueName, nullptr, &type, nullptr, &size) ==
          ERROR_SUCCESS &&
      (type == REG_SZ || type == REG_EXPAND_SZ) && size >= sizeof(wchar_t)) {
    value.resize(size / sizeof(wchar_t));
    if (RegQueryValueExW(key, valueName, nullptr, &type,
                         reinterpret_cast<LPBYTE>(value.data()), &size) ==
        ERROR_SUCCESS) {
      while (!value.empty() && value.back() == L'\0')
        value.pop_back();
    } else {
      value.clear();
    }
  }
  RegCloseKey(key);
  if (type == REG_EXPAND_SZ && !value.empty()) {
    DWORD needed = ExpandEnvironmentStringsW(value.c_str(), nullptr, 0);
    if (needed > 1) {
      std::wstring expanded(needed, L'\0');
      DWORD written = ExpandEnvironmentStringsW(value.c_str(), expanded.data(), needed);
      if (written > 0 && written <= needed) {
        expanded.resize(written - 1);
        value = std::move(expanded);
      }
    }
  }
  while (!value.empty() && (value.front() == L' ' || value.front() == L'\t'))
    value.erase(value.begin());
  while (!value.empty() && (value.back() == L' ' || value.back() == L'\t'))
    value.pop_back();
  return value;
}
inline fs::path registeredInstallDir() {
  if (auto loc = readCurrentUserRegString64(
          L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Finput",
          L"InstallLocation");
      !loc.empty()) {
    if (loc.size() >= 2 && loc.front() == L'"' && loc.back() == L'"')
      loc = loc.substr(1, loc.size() - 2);
    if (!loc.empty())
      return fs::path(loc);
  }
  if (auto server = readCurrentUserRegString64(
          L"Software\\Classes\\CLSID\\{14EF425A-BCCD-4140-A304-1569AB7D28E1}\\LocalServer32",
          nullptr);
      !server.empty()) {
    if (server.size() >= 2 && server.front() == L'"' && server.back() == L'"')
      server = server.substr(1, server.size() - 2);
    fs::path dir = fs::path(server).parent_path();
    if (!dir.empty())
      return dir;
  }
  return {};
}
inline fs::path profileDir(HMODULE m) {
  // The machine TIP lives in Program Files. Its settings still belong to the
  // signed-in user. The in-process desktop regression fixtures use m == null.
  if (!m)
    return moduleDir() / L"profile";
  auto dir = moduleDir(m);
  if (_wcsicmp(dir.parent_path().filename().c_str(), L"Finput Text Service"))
    return dir / L"profile";
  struct Cache {
    std::mutex mutex;
    ULONGLONG tick = 0;
    bool valid = false;
    fs::path path;
  };
  static Cache cache;
  const ULONGLONG now = GetTickCount64();
  {
    std::lock_guard<std::mutex> lock(cache.mutex);
    if (cache.valid && now >= cache.tick && now - cache.tick < 2000)
      return cache.path;
  }
  fs::path resolved;
  if (auto install = registeredInstallDir(); !install.empty()) {
    resolved = install / L"profile";
  } else {
    PWSTR local = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DONT_VERIFY, nullptr, &local))) {
      resolved = fs::path(local) / L"Finput" / L"profile";
      CoTaskMemFree(local);
    } else {
      resolved = dir / L"profile";
    }
  }
  {
    std::lock_guard<std::mutex> lock(cache.mutex);
    cache.path = resolved;
    cache.tick = now;
    cache.valid = true;
  }
  return resolved;
}
inline std::wstring wide(const char *p) {
  if (!p || !*p)
    return {};
  int n = MultiByteToWideChar(CP_UTF8, 0, p, -1, nullptr, 0);
  std::wstring s(n, 0);
  MultiByteToWideChar(CP_UTF8, 0, p, -1, s.data(), n);
  s.pop_back();
  return s;
}
inline std::string narrow(std::wstring_view s) {
  if (s.empty())
    return {};
  int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
                              nullptr, 0, nullptr, nullptr);
  if (n <= 0)
    return {};
  std::string out(n, '\0');
  WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
                      out.data(), n, nullptr, nullptr);
  return out;
}
inline HRESULT call(IDispatch *object, Operation op, VARIANT *result,
                    LONG a = 0, LONG b = 0) {
  VARIANTARG args[2]{};
  args[0].vt = args[1].vt = VT_I4;
  args[0].lVal = b;
  args[1].lVal = a;
  DISPPARAMS params{args, nullptr, 2, 0};
  return object->Invoke(op, IID_NULL, LOCALE_INVARIANT, DISPATCH_METHOD,
                        &params, result, nullptr, nullptr);
}
inline HRESULT callString(IDispatch *object, Operation op, VARIANT *result,
                          std::wstring_view text) {
  BSTR bstr = SysAllocStringLen(text.data(), static_cast<UINT>(text.size()));
  if (!bstr)
    return E_OUTOFMEMORY;
  VARIANTARG arg{};
  arg.vt = VT_BSTR;
  arg.bstrVal = bstr;
  DISPPARAMS params{&arg, nullptr, 1, 0};
  HRESULT hr = object->Invoke(op, IID_NULL, LOCALE_INVARIANT, DISPATCH_METHOD,
                              &params, result, nullptr, nullptr);
  SysFreeString(bstr);
  return hr;
}
template <class T> class Ptr {
  T *p = nullptr;

public:
  Ptr() = default;
  Ptr(const Ptr &) = delete;
  Ptr &operator=(const Ptr &) = delete;
  ~Ptr() { reset(); }
  void reset() {
    if (p) {
      auto old = p;
      p = nullptr;
      old->Release();
    }
  }
  void keep(T *v) {
    if (v)
      v->AddRef();
    reset();
    p = v;
  }
  T *operator->() const { return p; }
  std::shared_ptr<T> detach() {
    T *owned = p;
    p = nullptr;
    return std::shared_ptr<T>(owned, [](T *v) { if (v) v->Release(); });
  }
  operator T *() const { return p; }
  T **out() {
    reset();
    return &p;
  }
};
template <class Product> class Factory final : public IClassFactory {
  std::atomic<ULONG> refs{1};

public:
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
    *out = nullptr;
    if (id != IID_IUnknown && id != IID_IClassFactory)
      return E_NOINTERFACE;
    *out = this;
    AddRef();
    return S_OK;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
  ULONG STDMETHODCALLTYPE Release() override {
    auto n = --refs;
    if (!n)
      delete this;
    return n;
  }
  HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown *outer, REFIID id,
                                           void **out) override {
    if (outer)
      return CLASS_E_NOAGGREGATION;
    try {
      auto p = new Product;
      auto hr = p->QueryInterface(id, out);
      p->Release();
      return hr;
    } catch (...) {
      return E_FAIL;
    }
  }
  HRESULT STDMETHODCALLTYPE LockServer(BOOL) override { return S_OK; }
};
