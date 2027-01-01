#pragma once
#include "settings.hpp"
#include "voice/postprocess.hpp"
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <opencc/opencc.h>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace finput::voice {

namespace fs = std::filesystem;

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

inline void loadLinuxVoiceLexicon(VoiceLexicon &lexicon, const fs::path &dataDir,
                                  const fs::path &configPath, const fs::path &profileDir) {
  const uint64_t cfgStamp = settingsFileStamp(configPath);
  lexicon.ensureLoaded(
      dataDir, profileDir, toSimplifiedChineseUtf8,
      {fs::path("/usr/share/rime-data/luna_pinyin.dict.yaml")}, cfgStamp,
      [&](VoiceLexicon &lex) {
        if (!cfgStamp)
          return;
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
            lex.addCustomWord(lang == "ja", reading, utf8ToU32(word));
        }
      });
}

} // namespace finput::voice
