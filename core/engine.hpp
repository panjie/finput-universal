#pragma once
#include "settings.hpp"
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace finput {
enum class Language : uint32_t { Chinese, Japanese, English };
enum class Op : uint32_t {
  Key,
  Select,
  Reset,
  Drop,
  Ping,
  State,
  Grid,
  GridKey,
  SelectAbsolute,
  SegmentHit,
  MoveCaret,
  CommitLetters
};
enum CandidateMark : uint8_t {
  NoMark = 0,
  UserWordMark = 1,
  LearnedWordMark = 2,
  ModelWordMark = 3,
  CompletionMark = 4
};
enum class MenuHint : uint32_t {
  None = 0,
  SegmentOnly = 1,
  SegmentAndCtrlDigit = 2,
  Numeric = 3,
  CtrlDigitOnly = 4,
  RawMode = 5
};
namespace StudioAction {
inline constexpr int32_t FocusBase = -1000;
inline constexpr int32_t Shrink = -2001;
inline constexpr int32_t Expand = -2002;
inline constexpr int32_t ToggleLock = -2003;
inline constexpr int32_t CommitAll = -2004;
inline constexpr int32_t AcceptPick = -2005;
inline constexpr int32_t focusClause(int32_t oneBasedIndex) {
  return FocusBase - oneBasedIndex;
}
} // namespace StudioAction
struct Request {
  uint32_t id;
  Language language;
  Op op;
  uint32_t key = 0, modifiers = 0;
  // Snapshot only at composition start. Offsets in the client are code points.
  uint32_t snapshot = 0;
  char application[17]{}, legacyApplication[17]{}, left[257]{}, right[26]{};
};
struct Result {
  bool handled = false;
  bool grid = false;
  bool segmented = false;
  bool numeric = false;
  bool ctrlDigit = false;
  bool rawPlaceholder = false;
  bool japanese = false;
  int cursor = 0, selected = 0;
  int commitBack = 0;
  int gridPages = 1;
  int pinyinCaret = -1;
  MenuHint hint = MenuHint::None;
  std::string preedit, commit, layout;
  std::vector<std::string> candidates;
  std::vector<uint8_t> marks;
};
class Engine {
  struct Session {
    uintptr_t handle;
    Language language;
    std::vector<int> pinyinStops;
    size_t pinyinCursor = std::string::npos;
    uint32_t cancelCount = 0;
  };
  std::unordered_map<uint32_t, Session> sessions;
  std::string data, profile;
  std::filesystem::path settingsPath;
  Settings settings;
  uint64_t settingsStamp = 0;
  bool schemaPending = false;
  std::chrono::steady_clock::time_point retryAfter{};
  std::chrono::steady_clock::time_point lastSettingsCheck{};
  void initRime(bool firstTime);
  bool syncSchemaBuild();
  void refreshSettings(bool force = false);
  void applySettings(uintptr_t handle, Language language) const;

public:
  Engine(std::string data, std::string profile);
  ~Engine();
  Engine(const Engine &) = delete;
  Engine &operator=(const Engine &) = delete;
  Result process(Request request);
  std::string manageWords(Language language, const std::string &request);
  const std::string &profileDir() const { return profile; }
};
} // namespace finput
