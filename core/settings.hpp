#pragma once
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace finput {

struct Settings {
  // Appearance & Language (matches Windows finput_settings.json)
  std::string uiLanguage = "System";     // "System" | "zh" | "ja"
  std::string theme = "System";          // "System" | "Light" | "Dark"
  std::string colorScheme = "Green";     // Green, Indigo, Wisteria, Sakura, Amber, Ink
  int colorSeed = 0;
  bool reduceMotion = false;
  std::string effectId = "";             // "" | "None" | seasonal or plugin id
  int effectSeed = 0;
  std::map<std::string, std::map<std::string, std::string>> themeOptions;

  // Candidate Window
  std::string candidateFont = "Noto Sans CJK SC";
  int candidateFontSize = 12;            // 9..20
  bool horizontal = true;
  int candidateLines = 1;                // 1, 2, 3
  int pageSize = 7;                      // 3, 5, 7, 9

  // Input & Switching
  std::string inputLanguages = "both";         // both, zh, ja
  std::string defaultInputLanguage = "system"; // system, zh, ja, en
  std::string hotkey = "CapsLock";
  std::string customHotkey = "";
  std::string switchShortcut = "CapsLock"; // CapsLock, Ctrl+;, Ctrl+J, Alt+Shift, None
  std::string englishShortcut = "Shift";   // Shift, Ctrl+', None
  std::vector<std::pair<std::string, std::string>> appInputModes;

  bool chineseEnabled() const { return inputLanguages != "ja"; }
  bool japaneseEnabled() const { return inputLanguages != "zh"; }
  bool bilingualEnabled() const { return inputLanguages == "both"; }

  // Candidates & Conversion (live-applied in Engine)
  bool candidateRerank = true;
  bool personalLearning = true;
  bool association = true;
  bool completion = true;
  bool englishMixed = true;
  bool uppercaseConversion = true;
  bool numericAssociation = false;
  bool emoji = true;
  bool vvRawMode = true;
  bool continuousPunctuation = true;
  bool autoPairSymbols = false;

  // Chinese
  bool simplification = true;
  bool chineseCorrection = true;
  bool chineseDirectSymbols = true;
  bool fullShape = false;

  // Japanese
  bool japaneseDirectSelect = false;
  bool japaneseCorrection = true;
  bool japaneseDirectSymbols = false;

  // Paging
  std::string prevPage = "[";
  std::string nextPage = "]";

  // Fuzzy
  bool retroflex = false;
  bool initialNL = false;
  bool nasal = false;
  bool japaneseFuzzyVoicing = false;
  bool japaneseFuzzyLongVowel = false;
  bool japaneseFuzzyGeminate = false;
  bool japaneseFuzzyYoon = false;

  // Custom words
  std::string customWords = "";

  // Voice
  bool voiceEnabled = false;
  std::string voiceHoldKey = "Right Alt";
  std::string voiceToggleKey = "Ctrl+Alt+Space";
  std::string voiceLanguage = "auto";
  std::string voiceOutputMode = "segment";
  std::string voiceOverlayPosition = "bottom";
  int voiceIdleUnloadMinutes = 10;
  bool voiceShowPreview = true;
  bool voiceSoundCue = true;
  bool voicePostProcess = true;
  bool voiceCommands = true;

  // Immersive
  bool immersiveEnabled = true;
  std::string immersiveFont = "Noto Serif CJK SC";
  int immersiveFontSize = 22;

  bool operator==(const Settings &) const = default;
};

std::filesystem::path defaultSettingsPath();
std::filesystem::path userThemesDir(const std::filesystem::path &settingsPath = {});
bool isValidThemeId(const std::string &id);
uint64_t settingsFileStamp(const std::filesystem::path &path);
Settings loadSettings(const std::filesystem::path &path);
bool saveSettings(const std::filesystem::path &path, const Settings &settings,
                  std::string *error = nullptr);
void normalizeSettings(Settings &settings);

// Converts a UI paging key (e.g. "[", "]", ",", ".", "Page Up") to Rime key name.
std::string rimePageKey(const std::string &uiKey, const std::string &fallback);

// Builds finput_options.yaml content matching Windows Profile.BuildYaml().
std::string buildOptionsYaml(const Settings &settings);

// Stable signature of schema-level fields (page size, paging, fuzzy, custom words).
std::string schemaSettingsSignature(const Settings &settings);

// True if Chinese fuzzy pinyin algebra differs from default (requires prism compile).
bool hasChineseFuzzy(const Settings &settings);

inline constexpr int kGridExtent = 5;
struct GridLayout {
  int columns = 7;
  int rows = kGridExtent;
  int size() const { return columns * rows; }
};
inline GridLayout candidateGridLayout(const Settings &settings) {
  const int perLine = std::clamp(settings.pageSize, 3, 9);
  return settings.horizontal ? GridLayout{perLine, kGridExtent}
                             : GridLayout{kGridExtent, perLine};
}

} // namespace finput
