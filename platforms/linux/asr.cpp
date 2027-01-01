// Finput Linux offline voice engine:
// - Persistent daemon mode (`--daemon`): replicates Windows VoiceAsrEngine + VoiceController
//   (SenseVoice-Small & Qwen3-ASR-0.6B, Silero VAD, live/segment/final output modes,
//   real-time 16-band spectrum overlay, sound cues, post-processing, voice commands, idle unload).
// - Legacy one-shot CLI mode (`<root> <model> <lang>`): preserved for direct invocation.
#include "../windows/third_party/sherpa-onnx-c-api.h"
#include "model/zh_lm.hpp"
#include "settings.hpp"
#include "voice_audio.hpp"
#include "voice_postprocess.hpp"
#include "voice_sound.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <dlfcn.h>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sstream>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <unordered_map>
#include <vector>

extern char **environ;

namespace finput::voice {
namespace {

namespace fs = std::filesystem;

constexpr const char *kRuntimeDir = "runtime-2.0.4";
constexpr const char *kVadFile = "silero_vad.onnx";
constexpr const char *kSenseVoiceId = "sense-voice-small-int8";
constexpr const char *kQwen3Id = "qwen3-asr-0.6b-int8";

enum class VoiceModelKind { Unknown, SenseVoiceSmall, Qwen3Asr06B };
enum class VoiceOutputMode { Live, Segment, Final };

struct VoiceTranscript {
  std::string text;
  std::string lang;
};

std::string jsonEscape(std::string_view s) {
  std::string out;
  out.reserve(s.size() + 8);
  for (unsigned char c : s) {
    switch (c) {
    case '"': out += "\\\""; break;
    case '\\': out += "\\\\"; break;
    case '\b': out += "\\b"; break;
    case '\f': out += "\\f"; break;
    case '\n': out += "\\n"; break;
    case '\r': out += "\\r"; break;
    case '\t': out += "\\t"; break;
    default:
      if (c < 0x20) {
        char buf[8];
        std::snprintf(buf, sizeof buf, "\\u%04x", c);
        out += buf;
      } else {
        out.push_back(static_cast<char>(c));
      }
      break;
    }
  }
  return out;
}

// Lightweight flat JSON object parser (supports string, int, bool values).
struct FlatJson {
  std::unordered_map<std::string, std::string> strings;
  std::unordered_map<std::string, long long> ints;
  std::unordered_map<std::string, bool> bools;

  std::string str(const std::string &k, const std::string &def = {}) const {
    auto it = strings.find(k);
    return it != strings.end() ? it->second : def;
  }
  long long integer(const std::string &k, long long def = 0) const {
    auto it = ints.find(k);
    return it != ints.end() ? it->second : def;
  }
  bool boolean(const std::string &k, bool def = false) const {
    auto it = bools.find(k);
    return it != bools.end() ? it->second : def;
  }
};

bool parseFlatJson(std::string_view s, FlatJson &out) {
  size_t i = 0;
  auto skipWs = [&] {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n'))
      ++i;
  };
  auto parseString = [&](std::string &res) -> bool {
    skipWs();
    if (i >= s.size() || s[i] != '"')
      return false;
    ++i;
    res.clear();
    while (i < s.size()) {
      char c = s[i++];
      if (c == '"')
        return true;
      if (c == '\\' && i < s.size()) {
        char e = s[i++];
        switch (e) {
        case '"': res.push_back('"'); break;
        case '\\': res.push_back('\\'); break;
        case '/': res.push_back('/'); break;
        case 'b': res.push_back('\b'); break;
        case 'f': res.push_back('\f'); break;
        case 'n': res.push_back('\n'); break;
        case 'r': res.push_back('\r'); break;
        case 't': res.push_back('\t'); break;
        case 'u':
          if (i + 4 <= s.size()) {
            unsigned cp = 0;
            for (int k = 0; k < 4; ++k) {
              char h = s[i++];
              cp <<= 4;
              if (h >= '0' && h <= '9') cp |= unsigned(h - '0');
              else if (h >= 'a' && h <= 'f') cp |= unsigned(h - 'a' + 10);
              else if (h >= 'A' && h <= 'F') cp |= unsigned(h - 'A' + 10);
            }
            std::u32string tmp(1, static_cast<char32_t>(cp));
            res += u32ToUtf8(tmp);
          }
          break;
        default: res.push_back(e); break;
        }
      } else {
        res.push_back(c);
      }
    }
    return false;
  };

  skipWs();
  if (i >= s.size() || s[i] != '{')
    return false;
  ++i;
  skipWs();
  if (i < s.size() && s[i] == '}')
    return true;
  while (i < s.size()) {
    std::string key;
    if (!parseString(key))
      return false;
    skipWs();
    if (i >= s.size() || s[i++] != ':')
      return false;
    skipWs();
    if (i >= s.size())
      return false;
    if (s[i] == '"') {
      std::string val;
      if (!parseString(val))
        return false;
      out.strings[key] = std::move(val);
    } else if (s.substr(i).starts_with("true")) {
      out.bools[key] = true;
      i += 4;
    } else if (s.substr(i).starts_with("false")) {
      out.bools[key] = false;
      i += 5;
    } else if (s.substr(i).starts_with("null")) {
      i += 4;
    } else {
      size_t start = i;
      if (s[i] == '-') ++i;
      while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) ++i;
      if (i > start) {
        try {
          out.ints[key] = std::stoll(std::string(s.substr(start, i - start)));
        } catch (...) {
        }
      } else {
        return false;
      }
    }
    skipWs();
    if (i >= s.size())
      return false;
    if (s[i] == '}')
      return true;
    if (s[i++] != ',')
      return false;
  }
  return false;
}

fs::path defaultVoiceRoot() {
  const char *xdg = std::getenv("XDG_DATA_HOME");
  if (xdg && *xdg)
    return fs::path(xdg) / "finput" / "voice";
  const char *home = std::getenv("HOME");
  return fs::path(home && *home ? home : ".") / ".local" / "share" / "finput" / "voice";
}

fs::path defaultDataDir() {
  if (const char *env = std::getenv("FINPUT_DATA"); env && *env)
    return fs::path(env);
#ifdef FINPUT_DATA_DIR
  return fs::path(FINPUT_DATA_DIR);
#else
  return fs::path("/usr/share/finput");
#endif
}

fs::path defaultProfileDir() {
  if (const char *env = std::getenv("FINPUT_PROFILE"); env && *env)
    return fs::path(env);
  const char *xdg = std::getenv("XDG_DATA_HOME");
  if (xdg && *xdg)
    return fs::path(xdg) / "finput" / "profile";
  const char *home = std::getenv("HOME");
  return fs::path(home && *home ? home : ".") / ".local" / "share" / "finput" / "profile";
}

std::string activeModelId(const fs::path &root) {
  std::ifstream in(root / "active");
  if (!in)
    return {};
  std::string line;
  std::getline(in, line);
  while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' '))
    line.pop_back();
  return line;
}

VoiceModelKind modelKindFromId(std::string_view id) {
  if (id == kSenseVoiceId)
    return VoiceModelKind::SenseVoiceSmall;
  if (id == kQwen3Id)
    return VoiceModelKind::Qwen3Asr06B;
  return VoiceModelKind::Unknown;
}

bool checkVoiceFiles(const fs::path &root, std::string_view modelId) {
  std::error_code ec;
  auto hasFile = [&](const fs::path &p, uintmax_t size) {
    return fs::is_regular_file(p, ec) && !fs::is_symlink(p, ec) && fs::file_size(p, ec) == size;
  };
  const auto rt = root / kRuntimeDir;
  if (!hasFile(rt / "libonnxruntime.so", 27026609) ||
      !hasFile(rt / "libsherpa-onnx-c-api.so", 7299880) ||
      !hasFile(root / kVadFile, 643854))
    return false;
  if (modelId == kSenseVoiceId) {
    const auto d = root / kSenseVoiceId;
    return hasFile(d / "model.int8.onnx", 239233841) &&
           hasFile(d / "tokens.txt", 315894);
  }
  if (modelId == kQwen3Id) {
    const auto d = root / kQwen3Id;
    return hasFile(d / "conv_frontend.onnx", 44148281) &&
           hasFile(d / "encoder.int8.onnx", 182491662) &&
           hasFile(d / "decoder.int8.onnx", 755914231) &&
           hasFile(d / "tokenizer" / "merges.txt", 1671853) &&
           hasFile(d / "tokenizer" / "tokenizer_config.json", 12487) &&
           hasFile(d / "tokenizer" / "vocab.json", 2776833);
  }
  return false;
}

std::string cleanRecognizedText(std::string_view raw) {
  std::string cleaned;
  cleaned.reserve(raw.size());
  size_t i = 0;
  while (i < raw.size()) {
    if (i + 1 < raw.size() && raw[i] == '<' && raw[i + 1] == '|') {
      size_t end = raw.find("|>", i + 2);
      if (end != std::string_view::npos) {
        i = end + 2;
        continue;
      }
    }
    cleaned.push_back(raw[i]);
    ++i;
  }
  auto isSpace = [](char ch) {
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
  };
  size_t start = 0;
  while (start < cleaned.size() && isSpace(cleaned[start]))
    ++start;
  size_t stop = cleaned.size();
  while (stop > start && isSpace(cleaned[stop - 1]))
    --stop;
  return cleaned.substr(start, stop - start);
}

std::string normalizeDetectedLang(const char *raw) {
  if (!raw || !*raw)
    return {};
  std::string_view sv(raw);
  if (sv.size() >= 4 && sv.substr(0, 2) == "<|" && sv.substr(sv.size() - 2) == "|>")
    sv = sv.substr(2, sv.size() - 4);
  std::string out;
  out.reserve(sv.size());
  for (char ch : sv) {
    if (ch >= 'A' && ch <= 'Z')
      out.push_back(static_cast<char>(ch - 'A' + 'a'));
    else if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9'))
      out.push_back(ch);
  }
  return out;
}

const char *qwen3LanguageName(std::string_view lang) {
  if (lang == "zh") return "Chinese";
  if (lang == "ja") return "Japanese";
  if (lang == "en") return "English";
  return nullptr;
}

void appendVoiceSegment(VoiceTranscript &combined, VoiceTranscript segment) {
  if (segment.text.empty())
    return;
  if (!combined.text.empty()) {
    unsigned char last = static_cast<unsigned char>(combined.text.back());
    unsigned char first = static_cast<unsigned char>(segment.text.front());
    if (last <= 127 && first <= 127 && !std::isspace(last) && !std::isspace(first) &&
        !std::ispunct(first))
      combined.text.push_back(' ');
  }
  combined.text += segment.text;
  if (!segment.lang.empty())
    combined.lang = std::move(segment.lang);
}

// Persistent ASR + Silero VAD engine (exact Linux port of Windows voice_asr.hpp).
class VoiceAsrEngine {
  struct Api {
    decltype(&SherpaOnnxCreateOfflineRecognizer) createRecognizer = nullptr;
    decltype(&SherpaOnnxDestroyOfflineRecognizer) destroyRecognizer = nullptr;
    decltype(&SherpaOnnxCreateOfflineStream) createStream = nullptr;
    decltype(&SherpaOnnxDestroyOfflineStream) destroyStream = nullptr;
    decltype(&SherpaOnnxOfflineStreamSetOption) setStreamOption = nullptr;
    decltype(&SherpaOnnxAcceptWaveformOffline) acceptWaveform = nullptr;
    decltype(&SherpaOnnxDecodeOfflineStream) decodeStream = nullptr;
    decltype(&SherpaOnnxGetOfflineStreamResult) getResult = nullptr;
    decltype(&SherpaOnnxDestroyOfflineRecognizerResult) destroyResult = nullptr;

    decltype(&SherpaOnnxCreateVoiceActivityDetector) createVad = nullptr;
    decltype(&SherpaOnnxDestroyVoiceActivityDetector) destroyVad = nullptr;
    decltype(&SherpaOnnxVoiceActivityDetectorAcceptWaveform) vadAccept = nullptr;
    decltype(&SherpaOnnxVoiceActivityDetectorDetected) vadDetected = nullptr;
    decltype(&SherpaOnnxVoiceActivityDetectorEmpty) vadEmpty = nullptr;
    decltype(&SherpaOnnxVoiceActivityDetectorFront) vadFront = nullptr;
    decltype(&SherpaOnnxVoiceActivityDetectorPop) vadPop = nullptr;
    decltype(&SherpaOnnxDestroySpeechSegment) destroySegment = nullptr;
    decltype(&SherpaOnnxVoiceActivityDetectorReset) vadReset = nullptr;
    decltype(&SherpaOnnxVoiceActivityDetectorFlush) vadFlush = nullptr;

    bool valid() const {
      return createRecognizer && destroyRecognizer && createStream && destroyStream &&
             acceptWaveform && decodeStream && getResult && destroyResult && createVad &&
             destroyVad && vadAccept && vadEmpty && vadFront && vadPop &&
             destroySegment && vadReset && vadFlush;
    }
  };

  void *lib = nullptr;
  Api api{};
  const SherpaOnnxOfflineRecognizer *recognizer = nullptr;
  const SherpaOnnxVoiceActivityDetector *vad = nullptr;
  fs::path loadedRoot;
  std::string loadedModelId;
  VoiceModelKind loadedModel = VoiceModelKind::Unknown;
  std::string loadedLanguage;
  std::string hotwordsCsv;
  std::vector<float> vadTail;
  std::vector<float> draftSamples;
  std::string draftPrefix;
  size_t nextDraftSize = 0;
  size_t draftCooldown = 0;
  uint64_t lastUsedMs = 0;
  std::atomic<bool> runtimeActive{false};

  static constexpr size_t draftInterval = 12800;     // 800 ms at 16 kHz
  static constexpr size_t qwenDraftInterval = 24000; // 1.5 s at 16 kHz
  static constexpr size_t qwenMaxSamples = 10 * 16000;
  static constexpr int qwenMaxTokens = 192;

  static size_t qwenCooldown(uint64_t elapsedMs) {
    return static_cast<size_t>(std::min<uint64_t>(elapsedMs, 1500) * 64);
  }
  size_t currentDraftInterval() const {
    return loadedModel == VoiceModelKind::Qwen3Asr06B ? qwenDraftInterval : draftInterval;
  }
  size_t currentDraftWindow() const {
    return loadedModel == VoiceModelKind::Qwen3Asr06B ? 3 * qwenDraftInterval : 6 * draftInterval;
  }
  void clearDraft() {
    draftSamples.clear();
    draftPrefix.clear();
    nextDraftSize = currentDraftInterval();
  }

  template <typename Fn> static bool loadProc(void *mod, const char *name, Fn &out) {
    out = reinterpret_cast<Fn>(dlsym(mod, name));
    return out != nullptr;
  }

  bool loadApi(const fs::path &root, const std::string &modelId, std::string &errorOut,
               bool japaneseUi) {
    if (lib && loadedRoot == root && api.valid() && checkVoiceFiles(root, modelId))
      return true;
    unloadLibrary();
    if (!checkVoiceFiles(root, modelId)) {
      errorOut = japaneseUi ? "Finput の設定から音声モデルをダウンロードしてください"
                            : "请先在「Finput 设置 → 语音输入」下载离线语音模型";
      return false;
    }
    const auto soPath = (root / kRuntimeDir / "libsherpa-onnx-c-api.so").string();
    lib = dlopen(soPath.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!lib) {
      errorOut = japaneseUi ? "音声ランタイムの読み込みに失敗しました" : "无法加载语音运行库";
      return false;
    }
    Api loaded{};
    bool ok =
        loadProc(lib, "SherpaOnnxCreateOfflineRecognizer", loaded.createRecognizer) &&
        loadProc(lib, "SherpaOnnxDestroyOfflineRecognizer", loaded.destroyRecognizer) &&
        loadProc(lib, "SherpaOnnxCreateOfflineStream", loaded.createStream) &&
        loadProc(lib, "SherpaOnnxDestroyOfflineStream", loaded.destroyStream) &&
        loadProc(lib, "SherpaOnnxAcceptWaveformOffline", loaded.acceptWaveform) &&
        loadProc(lib, "SherpaOnnxDecodeOfflineStream", loaded.decodeStream) &&
        loadProc(lib, "SherpaOnnxGetOfflineStreamResult", loaded.getResult) &&
        loadProc(lib, "SherpaOnnxDestroyOfflineRecognizerResult", loaded.destroyResult) &&
        loadProc(lib, "SherpaOnnxCreateVoiceActivityDetector", loaded.createVad) &&
        loadProc(lib, "SherpaOnnxDestroyVoiceActivityDetector", loaded.destroyVad) &&
        loadProc(lib, "SherpaOnnxVoiceActivityDetectorAcceptWaveform", loaded.vadAccept) &&
        loadProc(lib, "SherpaOnnxVoiceActivityDetectorEmpty", loaded.vadEmpty) &&
        loadProc(lib, "SherpaOnnxVoiceActivityDetectorFront", loaded.vadFront) &&
        loadProc(lib, "SherpaOnnxVoiceActivityDetectorPop", loaded.vadPop) &&
        loadProc(lib, "SherpaOnnxDestroySpeechSegment", loaded.destroySegment) &&
        loadProc(lib, "SherpaOnnxVoiceActivityDetectorReset", loaded.vadReset) &&
        loadProc(lib, "SherpaOnnxVoiceActivityDetectorFlush", loaded.vadFlush);
    if (!ok) {
      unloadLibrary();
      errorOut = japaneseUi ? "音声ランタイムの形式が一致しません" : "语音运行库版本不匹配";
      return false;
    }
    loadProc(lib, "SherpaOnnxOfflineStreamSetOption", loaded.setStreamOption);
    loadProc(lib, "SherpaOnnxVoiceActivityDetectorDetected", loaded.vadDetected);
    api = loaded;
    loadedRoot = root;
    runtimeActive.store(true, std::memory_order_release);
    return true;
  }

  void collectVadSegments(std::vector<std::vector<float>> &out) {
    if (!vad)
      return;
    while (!api.vadEmpty(vad)) {
      const SherpaOnnxSpeechSegment *seg = api.vadFront(vad);
      if (seg) {
        if (seg->samples && seg->n > 0)
          out.emplace_back(seg->samples, seg->samples + seg->n);
        api.destroySegment(seg);
      }
      api.vadPop(vad);
    }
  }

  static bool isNonSpeechEvent(const char *rawEvent) {
    if (!rawEvent || !*rawEvent)
      return false;
    std::string lower;
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(rawEvent); *p; ++p)
      lower.push_back(static_cast<char>(*p >= 'A' && *p <= 'Z' ? *p - 'A' + 'a' : *p));
    if (lower.find("speech") != std::string::npos)
      return false;
    for (const char *tag : {"bgm", "noise", "applause", "laughter", "cough", "sneeze"}) {
      if (lower.find(tag) != std::string::npos)
        return true;
    }
    return false;
  }

  static size_t quietCut(const float *samples, size_t count) {
    const size_t center = std::min(count / 2, qwenMaxSamples - 8000);
    const size_t radius = std::min<size_t>(center / 4, 8000);
    size_t cut = center, run = 0, longest = 0;
    double best = std::numeric_limits<double>::max();
    for (size_t pos = center / 2; pos <= center + radius; pos += 160) {
      double energy = 0;
      for (size_t i = pos - 160; i < pos + 160; ++i)
        energy += samples[i] * samples[i];
      run = energy < 320 * 0.005 * 0.005 ? run + 1 : 0;
      if (run >= 12 && run > longest) {
        longest = run;
        cut = pos - (run - 1) * 80;
      } else if (!longest && pos >= center - radius && energy < best) {
        best = energy;
        cut = pos;
      }
    }
    return cut;
  }

  template <class Decode>
  static VoiceTranscript decodeBounded(const float *samples, size_t count, Decode &decode,
                                       const std::function<bool()> &cancelled) {
    if (cancelled && cancelled()) return {};
    if (count <= qwenMaxSamples) {
      int tokens = 0;
      auto result = decode(samples, count, tokens);
      if (cancelled && cancelled()) return {};
      if (tokens < qwenMaxTokens - 8 || count <= 16000) return result;
    }
    const size_t cut = quietCut(samples, count);
    auto left = decodeBounded(samples, cut, decode, cancelled);
    if (cancelled && cancelled()) return {};
    auto right = decodeBounded(samples + cut, count - cut, decode, cancelled);
    if (cancelled && cancelled()) return {};
    appendVoiceSegment(left, std::move(right));
    return left;
  }

  VoiceTranscript decodeStream(const float *samples, size_t count, bool isDraft, int &tokens) {
    if (!recognizer || !samples || count < 2400)
      return {};
    float peak = 0.0f;
    double sumSq = 0.0;
    for (size_t i = 0; i < count; ++i) {
      const float v = samples[i];
      peak = std::max(peak, std::fabs(v));
      sumSq += static_cast<double>(v) * static_cast<double>(v);
    }
    const float rms = static_cast<float>(std::sqrt(sumSq / static_cast<double>(count)));
    if (peak < 0.008f || rms < 0.002f)
      return {};

    const SherpaOnnxOfflineStream *stream = api.createStream(recognizer);
    if (!stream)
      return {};
    if (loadedModel == VoiceModelKind::Qwen3Asr06B && api.setStreamOption) {
      if (const char *qLang = qwen3LanguageName(loadedLanguage))
        api.setStreamOption(stream, "language", qLang);
      if (!hotwordsCsv.empty())
        api.setStreamOption(stream, "hotwords", hotwordsCsv.c_str());
      if (isDraft)
        api.setStreamOption(stream, "max_new_tokens", "64");
    }
    api.acceptWaveform(stream, 16000, samples, static_cast<int32_t>(count));
    api.decodeStream(recognizer, stream);
    const SherpaOnnxOfflineRecognizerResult *res = api.getResult(stream);
    VoiceTranscript out;
    if (res) {
      tokens = res->count;
      if (!isNonSpeechEvent(res->event)) {
        if (res->text)
          out.text = cleanRecognizedText(res->text);
        if (res->lang && *res->lang)
          out.lang = normalizeDetectedLang(res->lang);
        else if (loadedModel == VoiceModelKind::Qwen3Asr06B && loadedLanguage != "auto")
          out.lang = loadedLanguage;
      }
      api.destroyResult(res);
    }
    api.destroyStream(stream);
    lastUsedMs = monotonicMs();
    return out;
  }

public:
  ~VoiceAsrEngine() { unloadLibrary(); }

  bool hasLoadedRuntime() const { return runtimeActive.load(std::memory_order_acquire); }
  VoiceModelKind activeModelKind() const { return loadedModel; }

  void setHotwords(std::string csv) { hotwordsCsv = std::move(csv); }

  void refreshPackage(const fs::path &root) {
    if (!lib)
      return;
    const std::string cur = activeModelId(root);
    if (cur.empty() || cur != loadedModelId || !checkVoiceFiles(root, cur))
      unloadLibrary();
  }

  bool ensureLoaded(const fs::path &root, const std::string &languageHint, bool japaneseUi,
                    std::string &errorOut) {
    const std::string modelId = activeModelId(root);
    const VoiceModelKind kind = modelKindFromId(modelId);
    if (kind == VoiceModelKind::Unknown || !checkVoiceFiles(root, modelId)) {
      unloadLibrary();
      errorOut = japaneseUi ? "設定の「音声入力」からモデルをダウンロードしてください"
                            : "请先在「Finput 设置 → 语音输入」下载离线语音模型";
      return false;
    }
    if (!loadApi(root, modelId, errorOut, japaneseUi))
      return false;

    const std::string lang = languageHint.empty() ? "auto" : languageHint;
    if (recognizer && vad && loadedModel == kind && loadedModelId == modelId) {
      if (kind == VoiceModelKind::Qwen3Asr06B || loadedLanguage == lang) {
        loadedLanguage = lang;
        lastUsedMs = monotonicMs();
        return true;
      }
    }

    if (recognizer) {
      api.destroyRecognizer(recognizer);
      recognizer = nullptr;
    }
    if (vad && loadedModel != kind) {
      api.destroyVad(vad);
      vad = nullptr;
    }

    const int hwThreads = static_cast<int>(std::thread::hardware_concurrency());
    const int threads = std::clamp(hwThreads > 0 ? hwThreads / 2 : 4, 2, 6);

    SherpaOnnxOfflineRecognizerConfig cfg{};
    std::memset(&cfg, 0, sizeof(cfg));
    cfg.model_config.num_threads = threads;
    cfg.model_config.debug = 0;
    cfg.model_config.provider = "cpu";
    cfg.decoding_method = "greedy_search";

    std::string svModel, svTokens, qConv, qEnc, qDec, qTok;
    if (kind == VoiceModelKind::SenseVoiceSmall) {
      const auto dir = root / kSenseVoiceId;
      svModel = (dir / "model.int8.onnx").string();
      svTokens = (dir / "tokens.txt").string();
      cfg.feat_config.sample_rate = 16000;
      cfg.feat_config.feature_dim = 80;
      cfg.model_config.sense_voice.model = svModel.c_str();
      cfg.model_config.sense_voice.language = lang.c_str();
      cfg.model_config.sense_voice.use_itn = 1;
      cfg.model_config.tokens = svTokens.c_str();
    } else {
      const auto dir = root / kQwen3Id;
      qConv = (dir / "conv_frontend.onnx").string();
      qEnc = (dir / "encoder.int8.onnx").string();
      qDec = (dir / "decoder.int8.onnx").string();
      qTok = (dir / "tokenizer").string();
      cfg.model_config.qwen3_asr.conv_frontend = qConv.c_str();
      cfg.model_config.qwen3_asr.encoder = qEnc.c_str();
      cfg.model_config.qwen3_asr.decoder = qDec.c_str();
      cfg.model_config.qwen3_asr.tokenizer = qTok.c_str();
      cfg.model_config.qwen3_asr.max_total_len = 512;
      cfg.model_config.qwen3_asr.max_new_tokens = qwenMaxTokens;
      cfg.model_config.qwen3_asr.temperature = 1e-6f;
      cfg.model_config.qwen3_asr.top_p = 0.8f;
      cfg.model_config.qwen3_asr.seed = 42;
      cfg.model_config.qwen3_asr.hotwords = "";
    }

    recognizer = api.createRecognizer(&cfg);
    if (!recognizer) {
      unloadLibrary();
      errorOut = japaneseUi ? "音声モデルの初期化に失敗しました" : "离线语音模型初始化失败";
      return false;
    }
    loadedModel = kind;
    loadedModelId = modelId;
    loadedLanguage = lang;

    if (!vad) {
      const std::string vadPath = (root / kVadFile).string();
      SherpaOnnxVadModelConfig vadCfg{};
      std::memset(&vadCfg, 0, sizeof(vadCfg));
      vadCfg.silero_vad.model = vadPath.c_str();
      vadCfg.silero_vad.threshold = 0.50f;
      vadCfg.silero_vad.min_silence_duration = 0.55f;
      vadCfg.silero_vad.min_speech_duration = 0.15f;
      vadCfg.silero_vad.window_size = 512;
      vadCfg.silero_vad.max_speech_duration =
          kind == VoiceModelKind::Qwen3Asr06B ? 10.0f : 20.0f;
      vadCfg.sample_rate = 16000;
      vadCfg.num_threads = 1;
      vadCfg.provider = "cpu";
      vadCfg.debug = 0;
      vad = api.createVad(&vadCfg, 60.0f);
      if (!vad) {
        unloadLibrary();
        errorOut = japaneseUi ? "VAD モデルの初期化に失敗しました" : "语音端点检测模型初始化失败";
        return false;
      }
    }
    lastUsedMs = monotonicMs();
    return true;
  }

  void resetVad(bool primeSilero = true) {
    vadTail.clear();
    draftCooldown = 0;
    clearDraft();
    if (vad) {
      api.vadReset(vad);
      if (primeSilero) {
        // Prime Silero before the first syllable when speech begins immediately on key-down.
        float zeros[512]{};
        for (int i = 0; i < 11; ++i)
          api.vadAccept(vad, zeros, 512);
      }
    }
  }

  void feedVad(const float *samples, size_t count, std::vector<std::vector<float>> &out,
               bool live = false) {
    if (!vad || !samples || count == 0)
      return;
    constexpr size_t kWindow = 512;
    draftCooldown -= std::min(draftCooldown, count);
    vadTail.insert(vadTail.end(), samples, samples + count);
    size_t offset = 0;
    while (offset + kWindow <= vadTail.size()) {
      api.vadAccept(vad, vadTail.data() + offset, static_cast<int32_t>(kWindow));
      if (live && api.vadDetected) {
        if (!api.vadEmpty(vad)) {
          collectVadSegments(out);
          clearDraft();
        }
        if (!api.vadDetected(vad) && draftSamples.size() >= 8192) {
          draftSamples.erase(draftSamples.begin(), draftSamples.end() - (8192 - kWindow));
          nextDraftSize = currentDraftInterval();
        }
        draftSamples.insert(draftSamples.end(), vadTail.data() + offset,
                            vadTail.data() + offset + kWindow);
      }
      offset += kWindow;
    }
    if (offset > 0)
      vadTail.erase(vadTail.begin(), vadTail.begin() + static_cast<ptrdiff_t>(offset));
    collectVadSegments(out);
    lastUsedMs = monotonicMs();
  }

  VoiceTranscript transcribeDraft() {
    if (draftCooldown || draftSamples.size() < nextDraftSize || !api.vadDetected ||
        !api.vadDetected(vad))
      return {};
    const size_t interval = currentDraftInterval();
    const size_t window = currentDraftWindow();
    const size_t count = std::min(window, draftSamples.size());
    const uint64_t start = monotonicMs();
    auto draft = transcribeWithLang(draftSamples.data(), count, true);
    const uint64_t elapsed = monotonicMs() - start;
    if (loadedModel == VoiceModelKind::Qwen3Asr06B)
      draftCooldown = qwenCooldown(elapsed);
    const size_t delay = std::clamp<size_t>(elapsed * 32, interval, interval * 2);
    if (!draft.text.empty()) {
      if (!draftPrefix.empty()) {
        unsigned char b = static_cast<unsigned char>(draftPrefix.back());
        unsigned char f = static_cast<unsigned char>(draft.text.front());
        if (b < 128 && std::isalnum(b) && f < 128 && std::isalnum(f))
          draft.text.insert(0, 1, ' ');
      }
      draft.text.insert(0, draftPrefix);
    }
    if (count == window) {
      if (!draft.text.empty())
        draftPrefix = draft.text;
      draftSamples.erase(draftSamples.begin(), draftSamples.begin() + static_cast<ptrdiff_t>(count));
      nextDraftSize = delay;
    } else {
      nextDraftSize = std::min(window, count + delay);
    }
    return draft;
  }

  void flushVad(std::vector<std::vector<float>> &out) {
    if (!vad)
      return;
    constexpr size_t kWindow = 512;
    if (!vadTail.empty()) {
      vadTail.resize(kWindow, 0.0f);
      api.vadAccept(vad, vadTail.data(), static_cast<int32_t>(kWindow));
      vadTail.clear();
    }
    api.vadFlush(vad);
    collectVadSegments(out);
    resetVad(false);
    lastUsedMs = monotonicMs();
  }

  VoiceTranscript transcribeWithLang(const float *samples, size_t count, bool isDraft = false,
                                     const std::function<bool()> &cancelled = {}) {
    if (!samples || !recognizer)
      return {};
    if (!isDraft && loadedModel == VoiceModelKind::Qwen3Asr06B) {
      auto decode = [this](const float *data, size_t size, int &tokens) {
        return decodeStream(data, size, false, tokens);
      };
      return decodeBounded(samples, count, decode, cancelled);
    }
    int tokens = 0;
    return decodeStream(samples, count, isDraft, tokens);
  }

  void unloadModels() {
    clearDraft();
    vadTail.clear();
    if (vad && api.destroyVad) {
      api.destroyVad(vad);
      vad = nullptr;
    }
    if (recognizer && api.destroyRecognizer) {
      api.destroyRecognizer(recognizer);
      recognizer = nullptr;
    }
    loadedModel = VoiceModelKind::Unknown;
    loadedModelId.clear();
    loadedLanguage.clear();
  }

  void unloadLibrary() {
    unloadModels();
    api = {};
    if (lib) {
      dlclose(lib);
      lib = nullptr;
    }
    loadedRoot.clear();
    runtimeActive.store(false, std::memory_order_release);
  }

  bool checkIdleUnload(int idleMinutes, uint64_t nowMs = monotonicMs()) {
    if (!lib || idleMinutes <= 0)
      return false;
    const uint64_t limitMs = static_cast<uint64_t>(idleMinutes) * 60000ULL;
    if (nowMs >= lastUsedMs && nowMs - lastUsedMs >= limitMs) {
      unloadLibrary();
      return true;
    }
    return false;
  }
};

// Launches and feeds `finput-candidates --voice-overlay` when a graphical display is present.
class VoiceOverlayClient {
  std::string binaryPath;
  pid_t pid = -1;
  int writeFd = -1;
  uint64_t retryAtMs = 0;

  void closeChild() {
    if (writeFd >= 0) {
      ::close(writeFd);
      writeFd = -1;
    }
    if (pid > 0) {
      int st = 0;
      if (::waitpid(pid, &st, WNOHANG) == 0) {
        ::kill(pid, SIGTERM);
        ::waitpid(pid, &st, WNOHANG);
      }
      pid = -1;
    }
  }

  bool ensureRunning() {
    if (pid > 0) {
      int st = 0;
      pid_t r = ::waitpid(pid, &st, WNOHANG);
      if (r == pid || (r < 0 && errno == ECHILD)) {
        pid = -1;
        if (writeFd >= 0) {
          ::close(writeFd);
          writeFd = -1;
        }
      }
    }
    if (writeFd >= 0)
      return true;
    if (monotonicMs() < retryAtMs)
      return false;
    if (!std::getenv("WAYLAND_DISPLAY") && !std::getenv("DISPLAY") &&
        !std::getenv("FINPUT_OVERLAY_FORCE"))
      return false;
    if (binaryPath.empty() || ::access(binaryPath.c_str(), X_OK) != 0)
      return false;

    int pipefd[2]{-1, -1};
    if (::pipe2(pipefd, O_CLOEXEC) != 0)
      return false;
    int devnull = ::open("/dev/null", O_RDWR | O_CLOEXEC);
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, pipefd[0], STDIN_FILENO);
    if (devnull >= 0) {
      posix_spawn_file_actions_adddup2(&actions, devnull, STDOUT_FILENO);
      posix_spawn_file_actions_adddup2(&actions, devnull, STDERR_FILENO);
    }
    std::string binCopy = binaryPath;
    char flag[] = "--voice-overlay";
    char *argv[] = {binCopy.data(), flag, nullptr};
    pid_t child = -1;
    int err = ::posix_spawn(&child, binaryPath.c_str(), &actions, nullptr, argv, environ);
    posix_spawn_file_actions_destroy(&actions);
    if (devnull >= 0)
      ::close(devnull);
    ::close(pipefd[0]);
    if (err != 0 || child <= 0) {
      ::close(pipefd[1]);
      retryAtMs = monotonicMs() + 5000;
      return false;
    }
    ::fcntl(pipefd[1], F_SETFL, O_NONBLOCK);
    pid = child;
    writeFd = pipefd[1];
    return true;
  }

  void sendLine(const std::string &line, bool droppable = false) {
    if (!ensureRunning())
      return;
    std::string msg = line + "\n";
    ssize_t n = ::write(writeFd, msg.data(), msg.size());
    if (n < 0) {
      if (droppable && (errno == EAGAIN || errno == EWOULDBLOCK))
        return;
      if (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK) {
        closeChild();
        retryAtMs = monotonicMs() + 3000;
      }
    }
  }

public:
  explicit VoiceOverlayClient(std::string exeDir) {
    if (const char *env = std::getenv("FINPUT_POPUP"); env && *env) {
      binaryPath = env;
    } else if (!exeDir.empty() && ::access((exeDir + "/finput-candidates").c_str(), X_OK) == 0) {
      binaryPath = exeDir + "/finput-candidates";
    }
#ifdef FINPUT_POPUP_PATH
    else {
      binaryPath = FINPUT_POPUP_PATH;
    }
#endif
  }
  ~VoiceOverlayClient() { closeChild(); }

  void setState(const char *state, const std::string &text, const std::string &lang,
                const std::string &pos, bool jaUi, int durationMs = 0) {
    std::ostringstream oss;
    oss << "{\"cmd\":\"state\",\"state\":\"" << state << "\",\"text\":\"" << jsonEscape(text)
        << "\",\"lang\":\"" << jsonEscape(lang) << "\",\"position\":\"" << jsonEscape(pos)
        << "\",\"ja_ui\":" << (jaUi ? "true" : "false");
    if (durationMs > 0)
      oss << ",\"duration_ms\":" << durationMs;
    oss << "}";
    sendLine(oss.str());
  }

  void setLevels(const std::array<float, kSpectrumBands> &bands, float rms) {
    if (writeFd < 0)
      return;
    char buf[512];
    int off = std::snprintf(buf, sizeof buf, "{\"cmd\":\"levels\",\"rms\":%.3f,\"bands\":[", rms);
    for (size_t i = 0; i < kSpectrumBands && off > 0 && off < int(sizeof buf) - 16; ++i)
      off += std::snprintf(buf + off, sizeof buf - size_t(off), "%s%.3f", i ? "," : "", bands[i]);
    if (off > 0 && off < int(sizeof buf) - 3) {
      buf[off++] = ']';
      buf[off++] = '}';
      buf[off] = '\0';
      sendLine(buf, true);
    }
  }

  void sendConfig(const std::string &lang, const std::string &pos, bool jaUi) {
    if (writeFd < 0)
      return;
    std::ostringstream oss;
    oss << "{\"cmd\":\"config\",\"lang\":\"" << jsonEscape(lang) << "\",\"position\":\""
        << jsonEscape(pos) << "\",\"ja_ui\":" << (jaUi ? "true" : "false") << "}";
    sendLine(oss.str());
  }

  void hide() {
    if (writeFd >= 0)
      sendLine("{\"cmd\":\"hide\"}");
  }

  void hideImmediate() {
    if (writeFd >= 0)
      sendLine("{\"cmd\":\"hide_immediate\"}");
  }
};

class VoiceDaemon {
  enum class Phase { Idle, Starting, Recording, Finishing };

  struct WorkerTask {
    enum class Kind { StartCapture, FeedAudio, FinishSession, CancelSession, IdleCheck, Shutdown };
    Kind kind = Kind::IdleCheck;
    uint64_t token = 0;
    std::string language = "auto";
    int idleMinutes = 10;
    bool japaneseUi = false;
    bool activeJapanese = false;
    bool postProcess = true;
    bool commands = true;
    VoiceOutputMode outputMode = VoiceOutputMode::Segment;
    std::vector<float> samples;
  };

  struct WorkerEvent {
    enum class Kind { CaptureReady, ModelReady, DraftText, SegmentText, Command, SessionDone, SessionError };
    Kind kind = Kind::SessionDone;
    uint64_t token = 0;
    std::string text;
    std::string lang;
    VoiceCommand command = VoiceCommand::None;
  };

  static constexpr size_t kMaxQueuedSamples = 30 * kTargetSampleRate;

  int inFd;
  int outFd;
  bool isSocket;
  int eventPipe[2]{-1, -1};
  fs::path voiceRoot;
  fs::path dataDir;
  fs::path configPath;
  fs::path profileDir;

  VoiceAudioCapture audio;
  VoiceSoundCue soundCue;
  VoiceOverlayClient overlay;

  std::atomic<uint64_t> captureRequested{0};
  std::atomic<uint64_t> activeToken{0};
  std::atomic<bool> workerHasRuntime{false};

  Phase phase = Phase::Idle;
  uint64_t recordingToken = 0;
  uint64_t recordingSeq = 0;
  bool recordingIsToggle = false;
  bool inlinePreedit = true;
  bool overlayDraft = false;
  bool showPreview = true;
  bool soundCueEnabled = true;
  bool japaneseUi = false;
  bool voiceEnabled = true;
  int idleUnloadMinutes = 10;
  std::string overlayLang = "auto";
  std::string overlayPosition = "bottom";
  std::string lastCommittedInSession;
  bool hasCommittedInSession = false;

  std::thread workerThread;
  std::mutex queueMutex;
  std::condition_variable queueCv;
  std::deque<WorkerTask> taskQueue;
  size_t queuedSamples = 0;

  std::mutex eventMutex;
  std::deque<WorkerEvent> eventQueue;

  void sendHostJson(const std::string &json) {
    std::string line = json + "\n";
    size_t pos = 0;
    while (pos < line.size()) {
      ssize_t n = isSocket ? ::send(outFd, line.data() + pos, line.size() - pos, MSG_NOSIGNAL)
                           : ::write(outFd, line.data() + pos, line.size() - pos);
      if (n < 0) {
        if (errno == EINTR)
          continue;
        return;
      }
      pos += static_cast<size_t>(n);
    }
  }

  void wakeMain() {
    if (eventPipe[1] >= 0) {
      char b = 1;
      (void)::write(eventPipe[1], &b, 1);
    }
  }

  void postEvent(WorkerEvent ev) {
    {
      std::lock_guard<std::mutex> lock(eventMutex);
      eventQueue.push_back(std::move(ev));
    }
    wakeMain();
  }

  bool pushTask(WorkerTask task) {
    bool full = false;
    {
      std::lock_guard<std::mutex> lock(queueMutex);
      using Kind = WorkerTask::Kind;
      if (task.kind == Kind::CancelSession || task.kind == Kind::Shutdown) {
        taskQueue.erase(std::remove_if(taskQueue.begin(), taskQueue.end(), [&](const WorkerTask &item) {
          if (item.kind != Kind::FeedAudio || (task.kind != Kind::Shutdown && item.token != task.token))
            return false;
          queuedSamples -= item.samples.size();
          return true;
        }), taskQueue.end());
      }
      if (task.kind == Kind::FeedAudio) {
        queuedSamples += task.samples.size();
        full = queuedSamples >= kMaxQueuedSamples;
        if (!taskQueue.empty()) {
          auto &tail = taskQueue.back();
          if (tail.kind == Kind::FeedAudio && tail.token == task.token &&
              tail.samples.size() + task.samples.size() <= kTargetSampleRate / 10) {
            tail.samples.insert(tail.samples.end(), task.samples.begin(), task.samples.end());
            return full;
          }
        }
      }
      taskQueue.push_back(std::move(task));
    }
    queueCv.notify_one();
    return full;
  }

  static VoiceOutputMode parseOutputMode(std::string_view m) {
    if (m == "live") return VoiceOutputMode::Live;
    if (m == "final") return VoiceOutputMode::Final;
    return VoiceOutputMode::Segment;
  }

  const char *recordingOverlayState() const {
    return recordingIsToggle ? "recording_toggle" : "recording_hold";
  }

  void startSession(const FlatJson &cmd) {
    const uint64_t seq = static_cast<uint64_t>(cmd.integer("seq", 0));
    if (phase != Phase::Idle)
      cancelSession(recordingSeq);

    japaneseUi = cmd.boolean("ja_ui", false);
    overlayLang = cmd.str("overlay_lang", cmd.str("lang", "auto"));
    overlayPosition = cmd.str("position", "bottom") == "top" ? "top" : "bottom";
    showPreview = cmd.boolean("show_preview", true);
    soundCueEnabled = cmd.boolean("sound_cue", true);
    idleUnloadMinutes = static_cast<int>(cmd.integer("idle_minutes", idleUnloadMinutes));
    inlinePreedit = cmd.boolean("inline_preedit", true);
    recordingIsToggle = cmd.str("mode", "hold") == "toggle";

    const std::string modelId = activeModelId(voiceRoot);
    if (modelKindFromId(modelId) == VoiceModelKind::Unknown || !checkVoiceFiles(voiceRoot, modelId)) {
      const std::string msg = japaneseUi
                                  ? "設定の「音声入力」からモデルをダウンロードしてください"
                                  : "请先在「Finput 设置 → 语音输入」下载离线语音模型";
      overlay.setState("notice", msg, overlayLang, overlayPosition, japaneseUi, 2600);
      sendHostJson("{\"type\":\"error\",\"seq\":" + std::to_string(seq) + ",\"message\":\"" +
                   jsonEscape(msg) + "\"}");
      return;
    }

    const uint64_t token = activeToken.fetch_add(1, std::memory_order_acq_rel) + 1;
    recordingToken = token;
    recordingSeq = seq;
    phase = Phase::Starting;
    overlayDraft = false;
    lastCommittedInSession.clear();
    hasCommittedInSession = false;

    WorkerTask task;
    captureRequested.store(token, std::memory_order_release);
    task.kind = WorkerTask::Kind::StartCapture;
    task.token = token;
    task.language = cmd.str("lang", "auto");
    task.activeJapanese = cmd.boolean("active_ja", false);
    task.outputMode = parseOutputMode(cmd.str("output_mode", "segment"));
    task.japaneseUi = japaneseUi;
    task.postProcess = cmd.boolean("post_process", true);
    task.commands = cmd.boolean("commands", true);
    pushTask(std::move(task));

    overlay.setState("loading", "", overlayLang, overlayPosition, japaneseUi);
  }

  void finishSession(uint64_t seq) {
    if ((phase != Phase::Starting && phase != Phase::Recording) || (seq && seq != recordingSeq))
      return;
    captureRequested.store(0, std::memory_order_release);
    audio.requestStop();
    if (soundCueEnabled)
      soundCue.playStop();

    phase = Phase::Finishing;
    overlayDraft = false;
    overlay.setState("transcribing", "", overlayLang, overlayPosition, japaneseUi);

    WorkerTask fin;
    fin.kind = WorkerTask::Kind::FinishSession;
    fin.token = recordingToken;
    pushTask(std::move(fin));
  }

  void cancelSession(uint64_t seq) {
    if (phase == Phase::Idle || (seq && seq != recordingSeq))
      return;
    activeToken.fetch_add(1, std::memory_order_acq_rel);
    captureRequested.store(0, std::memory_order_release);
    audio.requestStop();
    soundCue.stop();

    WorkerTask cancel;
    cancel.kind = WorkerTask::Kind::CancelSession;
    cancel.token = recordingToken;
    pushTask(std::move(cancel));

    phase = Phase::Idle;
    overlayDraft = false;
    recordingSeq = 0;
    overlay.hide();
  }

  void handleHostCommand(const std::string &line) {
    FlatJson cmd;
    if (!parseFlatJson(line, cmd))
      return;
    const std::string type = cmd.str("cmd");
    if (type == "start") {
      startSession(cmd);
    } else if (type == "stop") {
      finishSession(static_cast<uint64_t>(cmd.integer("seq", 0)));
    } else if (type == "cancel") {
      cancelSession(static_cast<uint64_t>(cmd.integer("seq", 0)));
    } else if (type == "notice") {
      const int dur = static_cast<int>(cmd.integer("duration_ms", 4000));
      overlay.setState("notice", cmd.str("text"), overlayLang, overlayPosition, japaneseUi, dur);
    } else if (type == "config") {
      voiceEnabled = cmd.boolean("enabled", true);
      idleUnloadMinutes = static_cast<int>(cmd.integer("idle_minutes", idleUnloadMinutes));
      overlayPosition = cmd.str("position", overlayPosition) == "top" ? "top" : "bottom";
      overlayLang = cmd.str("overlay_lang", overlayLang);
      japaneseUi = cmd.boolean("ja_ui", japaneseUi);
      overlay.sendConfig(overlayLang, overlayPosition, japaneseUi);
      if (!voiceEnabled && phase != Phase::Idle)
        cancelSession(recordingSeq);
      if (!voiceEnabled && workerHasRuntime.load(std::memory_order_acquire)) {
        WorkerTask idle;
        idle.kind = WorkerTask::Kind::IdleCheck;
        idle.idleMinutes = -1;
        pushTask(std::move(idle));
      }
    }
  }

  void handleWorkerEvents() {
    std::deque<WorkerEvent> events;
    {
      std::lock_guard<std::mutex> lock(eventMutex);
      events.swap(eventQueue);
    }
    const uint64_t current = activeToken.load(std::memory_order_acquire);
    for (auto &ev : events) {
      if (ev.token != current || phase == Phase::Idle || ev.token != recordingToken)
        continue;
      switch (ev.kind) {
      case WorkerEvent::Kind::CaptureReady:
        if (phase == Phase::Starting)
          phase = Phase::Recording;
        break;
      case WorkerEvent::Kind::ModelReady:
        if (phase == Phase::Recording) {
          overlay.setState(recordingOverlayState(), "", overlayLang, overlayPosition, japaneseUi);
          if (soundCueEnabled && soundCue.playReady())
            audio.suppressForMs(110);
          sendHostJson("{\"type\":\"ready\",\"seq\":" + std::to_string(recordingSeq) + "}");
        }
        break;
      case WorkerEvent::Kind::DraftText:
        if (phase == Phase::Recording && !ev.text.empty()) {
          if (inlinePreedit) {
            sendHostJson("{\"type\":\"draft\",\"seq\":" + std::to_string(recordingSeq) +
                         ",\"text\":\"" + jsonEscape(ev.text) + "\"}");
          } else {
            overlayDraft = true;
            overlay.setState(recordingOverlayState(), ev.text, overlayLang, overlayPosition,
                             japaneseUi);
          }
        }
        break;
      case WorkerEvent::Kind::SegmentText:
        if (overlayDraft) {
          overlayDraft = false;
          overlay.setState(phase == Phase::Finishing ? "transcribing" : recordingOverlayState(),
                           "", overlayLang, overlayPosition, japaneseUi);
        }
        if (!ev.text.empty()) {
          lastCommittedInSession = ev.text;
          hasCommittedInSession = true;
        }
        sendHostJson("{\"type\":\"commit\",\"seq\":" + std::to_string(recordingSeq) +
                     ",\"text\":\"" + jsonEscape(ev.text) + "\",\"lang\":\"" +
                     jsonEscape(ev.lang) + "\"}");
        break;
      case WorkerEvent::Kind::Command: {
        if (overlayDraft) {
          overlayDraft = false;
          overlay.setState(phase == Phase::Finishing ? "transcribing" : recordingOverlayState(),
                           "", overlayLang, overlayPosition, japaneseUi);
        }
        const char *cmdName = ev.command == VoiceCommand::Newline        ? "newline"
                              : ev.command == VoiceCommand::UndoLast     ? "undo_last"
                              : ev.command == VoiceCommand::ClearSession ? "clear_session"
                                                                         : "";
        if (*cmdName) {
          sendHostJson("{\"type\":\"command\",\"seq\":" + std::to_string(recordingSeq) +
                       ",\"cmd\":\"" + cmdName + "\"}");
        }
        break;
      }
      case WorkerEvent::Kind::SessionDone: {
        if (phase != Phase::Finishing)
          break;
        if (!ev.text.empty()) {
          lastCommittedInSession = ev.text;
          hasCommittedInSession = true;
        }
        const uint64_t seq = recordingSeq;
        phase = Phase::Idle;
        overlayDraft = false;
        recordingSeq = 0;
        sendHostJson("{\"type\":\"done\",\"seq\":" + std::to_string(seq) + ",\"text\":\"" +
                     jsonEscape(ev.text) + "\",\"lang\":\"" + jsonEscape(ev.lang) + "\"}");
        if (showPreview && !lastCommittedInSession.empty()) {
          overlay.setState("preview", lastCommittedInSession, overlayLang, overlayPosition,
                           japaneseUi, 950);
        } else {
          overlay.hide();
        }
        break;
      }
      case WorkerEvent::Kind::SessionError: {
        const uint64_t seq = recordingSeq;
        cancelSession(seq);
        overlay.setState("notice", ev.text, overlayLang, overlayPosition, japaneseUi, 2500);
        sendHostJson("{\"type\":\"error\",\"seq\":" + std::to_string(seq) + ",\"message\":\"" +
                     jsonEscape(ev.text) + "\"}");
        break;
      }
      }
    }
  }

  void pumpAudio() {
    if (phase != Phase::Recording)
      return;
    std::string audioErr;
    if (audio.takeRuntimeError(audioErr)) {
      const uint64_t seq = recordingSeq;
      cancelSession(seq);
      overlay.setState("notice", audioErr, overlayLang, overlayPosition, japaneseUi, 3000);
      sendHostJson("{\"type\":\"error\",\"seq\":" + std::to_string(seq) + ",\"message\":\"" +
                   jsonEscape(audioErr) + "\"}");
      return;
    }
    std::array<float, kSpectrumBands> levels{};
    const float rms = audio.copyLevels(levels);
    overlay.setLevels(levels, rms);

    std::vector<float> chunk;
    audio.drainSamples(chunk);
    if (!chunk.empty()) {
      WorkerTask task;
      task.kind = WorkerTask::Kind::FeedAudio;
      task.token = recordingToken;
      task.samples = std::move(chunk);
      if (pushTask(std::move(task))) {
        finishSession(recordingSeq);
        const std::string msg =
            japaneseUi ? "認識が遅れているため録音を停止しました。残りの音声を処理中です"
                       : "识别进度落后，已停止录音，正在处理已录内容";
        overlay.setState("notice", msg, overlayLang, overlayPosition, japaneseUi, 4000);
      }
    }
  }

  void workerMain() {
    VoiceAsrEngine asr;
    VoiceLexicon lexicon;
    std::unique_ptr<zhLm::Model> zhModel;
    bool zhModelTried = false;

    auto ensureZhModel = [&]() -> LmScorer {
      if (!zhModel && !zhModelTried) {
        zhModelTried = true;
        std::error_code ec;
        const fs::path lmPath = dataDir / "finput-zh-v1.safetensors";
        if (fs::is_regular_file(lmPath, ec)) {
          auto m = std::make_unique<zhLm::Model>();
          if (m->load(lmPath))
            zhModel = std::move(m);
        }
      }
      if (!zhModel)
        return {};
      return [&zhModel](const std::string &ctx, const std::vector<std::string> &cands) {
        return zhModel ? zhModel->scoreVoice(ctx, cands) : std::vector<double>{};
      };
    };

    uint64_t sessionToken = 0;
    VoiceOutputMode outputMode = VoiceOutputMode::Segment;
    bool postProcessEnabled = true;
    bool commandsEnabled = true;
    std::vector<VoiceTranscript> finalSegments;
    std::string lastDraft;

    auto tokenCancelled = [&](uint64_t tok) {
      return tok != activeToken.load(std::memory_order_acquire);
    };

    auto joinFinalSegments = [&]() {
      VoiceTranscript merged;
      for (auto &seg : finalSegments) {
        if (seg.text == "\n") {
          merged.text.push_back('\n');
          continue;
        }
        if (!merged.text.empty() && merged.text.back() == '\n') {
          merged.text += seg.text;
          if (!seg.lang.empty())
            merged.lang = seg.lang;
        } else {
          appendVoiceSegment(merged, std::move(seg));
        }
      }
      finalSegments.clear();
      return merged;
    };

    auto handleFinalizedSegment = [&](uint64_t tok, VoiceTranscript vt, bool forceBuffer) {
      if (tokenCancelled(tok))
        return;
      if (vt.text.empty()) {
        if (!forceBuffer && !lastDraft.empty() && !tokenCancelled(tok))
          postEvent({WorkerEvent::Kind::SegmentText, tok, {}, {}});
        return;
      }
      if (commandsEnabled) {
        const VoiceCommand cmd = detectVoiceCommandUtf8(vt.text);
        if (cmd != VoiceCommand::None) {
          if (outputMode == VoiceOutputMode::Final) {
            if (cmd == VoiceCommand::Newline)
              finalSegments.push_back({"\n", {}});
            else if (cmd == VoiceCommand::UndoLast && !finalSegments.empty())
              finalSegments.pop_back();
            else if (cmd == VoiceCommand::ClearSession)
              finalSegments.clear();
          } else if (!tokenCancelled(tok)) {
            postEvent({WorkerEvent::Kind::Command, tok, {}, {}, cmd});
          }
          return;
        }
      }
      if (postProcessEnabled)
        vt.text = postProcessVoiceText(vt.text, &lexicon, ensureZhModel(), true);
      if (asr.activeModelKind() == VoiceModelKind::Qwen3Asr06B)
        lexicon.noteHotwordUsage(vt.text);
      if (forceBuffer || outputMode == VoiceOutputMode::Final) {
        if (!vt.text.empty())
          finalSegments.push_back(std::move(vt));
      } else if ((!vt.text.empty() || !lastDraft.empty()) && !tokenCancelled(tok)) {
        postEvent({WorkerEvent::Kind::SegmentText, tok, std::move(vt.text), std::move(vt.lang)});
      }
    };

    for (;;) {
      WorkerTask task;
      {
        std::unique_lock<std::mutex> lock(queueMutex);
        queueCv.wait(lock, [&]() { return !taskQueue.empty(); });
        task = std::move(taskQueue.front());
        taskQueue.pop_front();
        if (task.kind == WorkerTask::Kind::FeedAudio)
          queuedSamples -= task.samples.size();
      }
      if (task.kind == WorkerTask::Kind::Shutdown)
        break;

      if (task.kind == WorkerTask::Kind::IdleCheck) {
        if (!sessionToken && asr.hasLoadedRuntime()) {
          asr.refreshPackage(voiceRoot);
          bool unloaded = false;
          if (task.idleMinutes < 0) {
            asr.unloadLibrary();
            unloaded = true;
          } else {
            unloaded = asr.checkIdleUnload(task.idleMinutes);
          }
          if (unloaded) {
            zhModel.reset();
            zhModelTried = false;
          }
          workerHasRuntime.store(asr.hasLoadedRuntime(), std::memory_order_release);
        }
        continue;
      }

      if (task.kind == WorkerTask::Kind::CancelSession) {
        audio.stop();
        std::vector<float> discard;
        audio.drainSamples(discard);
        if (task.token == sessionToken) {
          sessionToken = 0;
          finalSegments.clear();
          lastDraft.clear();
          asr.resetVad(false);
        }
        continue;
      }

      if (tokenCancelled(task.token))
        continue;

      if (task.kind == WorkerTask::Kind::StartCapture) {
        sessionToken = 0;
        std::string err;
        if (!audio.start(task.japaneseUi, err, &captureRequested, task.token)) {
          if (!tokenCancelled(task.token)) {
            if (captureRequested.load(std::memory_order_acquire) != task.token)
              postEvent({WorkerEvent::Kind::SessionDone, task.token, {}});
            else
              postEvent({WorkerEvent::Kind::SessionError, task.token, std::move(err)});
          }
          continue;
        }
        if (tokenCancelled(task.token))
          continue;
        postEvent({WorkerEvent::Kind::CaptureReady, task.token, {}});

        asr.refreshPackage(voiceRoot);
        asr.ensureLoaded(voiceRoot, task.language, task.japaneseUi, err);
        workerHasRuntime.store(asr.hasLoadedRuntime(), std::memory_order_release);
        if (!err.empty()) {
          audio.stop();
          if (!tokenCancelled(task.token))
            postEvent({WorkerEvent::Kind::SessionError, task.token, std::move(err)});
          continue;
        }
        if (tokenCancelled(task.token)) {
          audio.stop();
          continue;
        }
        const bool qwen = asr.activeModelKind() == VoiceModelKind::Qwen3Asr06B;
        if (task.postProcess || qwen)
          lexicon.ensureLoaded(dataDir, configPath, profileDir);
        asr.setHotwords(qwen ? lexicon.customHotwordsCsv(128, task.language, task.activeJapanese)
                             : std::string{});
        asr.resetVad(true);
        outputMode = task.outputMode;
        postProcessEnabled = task.postProcess;
        commandsEnabled = task.commands;
        finalSegments.clear();
        lastDraft.clear();
        sessionToken = task.token;
        postEvent({WorkerEvent::Kind::ModelReady, task.token, {}});
      } else if (task.kind == WorkerTask::Kind::FeedAudio) {
        if (task.token != sessionToken)
          continue;
        std::vector<std::vector<float>> segments;
        const bool live = outputMode == VoiceOutputMode::Live;
        asr.feedVad(task.samples.data(), task.samples.size(), segments, live);
        for (const auto &seg : segments) {
          if (tokenCancelled(task.token))
            break;
          handleFinalizedSegment(task.token,
                                 asr.transcribeWithLang(seg.data(), seg.size(), false,
                                                        [&] { return tokenCancelled(task.token); }),
                                 false);
          lastDraft.clear();
        }
        if (live && !tokenCancelled(task.token)) {
          bool caughtUp = false;
          {
            std::lock_guard<std::mutex> lock(queueMutex);
            caughtUp = taskQueue.empty();
          }
          if (caughtUp) {
            auto draft = asr.transcribeDraft();
            if (!draft.text.empty() && draft.text != lastDraft && !tokenCancelled(task.token)) {
              lastDraft = draft.text;
              postEvent({WorkerEvent::Kind::DraftText, task.token, std::move(draft.text), {}});
            }
          }
        }
      } else if (task.kind == WorkerTask::Kind::FinishSession) {
        if (task.token != sessionToken)
          continue;
        std::vector<std::vector<float>> segments;
        audio.stop();
        std::vector<float> tail;
        audio.drainSamples(tail);
        asr.feedVad(tail.data(), tail.size(), segments);
        asr.flushVad(segments);

        for (const auto &seg : segments) {
          if (tokenCancelled(task.token))
            break;
          handleFinalizedSegment(task.token,
                                 asr.transcribeWithLang(seg.data(), seg.size(), false,
                                                        [&] { return tokenCancelled(task.token); }),
                                 outputMode == VoiceOutputMode::Final);
        }

        VoiceTranscript combined = joinFinalSegments();
        sessionToken = 0;
        if (!tokenCancelled(task.token))
          postEvent({WorkerEvent::Kind::SessionDone, task.token, std::move(combined.text),
                     std::move(combined.lang)});
      }
    }

    audio.stop();
    asr.unloadLibrary();
    zhModel.reset();
  }

public:
  VoiceDaemon(int in, int out, bool sock, std::string exeDir)
      : inFd(in), outFd(out), isSocket(sock), voiceRoot(defaultVoiceRoot()),
        dataDir(defaultDataDir()), configPath(defaultSettingsPath()),
        profileDir(defaultProfileDir()), overlay(std::move(exeDir)) {
    if (::pipe2(eventPipe, O_NONBLOCK | O_CLOEXEC) != 0)
      eventPipe[0] = eventPipe[1] = -1;
  }

  ~VoiceDaemon() {
    activeToken.fetch_add(1, std::memory_order_acq_rel);
    captureRequested.store(0, std::memory_order_release);
    audio.requestStop();
    soundCue.stop();
    if (workerThread.joinable()) {
      WorkerTask shut;
      shut.kind = WorkerTask::Kind::Shutdown;
      pushTask(std::move(shut));
      workerThread.join();
    }
    audio.stop();
    overlay.hideImmediate();
    if (eventPipe[0] >= 0) ::close(eventPipe[0]);
    if (eventPipe[1] >= 0) ::close(eventPipe[1]);
  }

  int run() {
    ::signal(SIGPIPE, SIG_IGN);
    ::fcntl(inFd, F_SETFL, O_NONBLOCK);
    workerThread = std::thread([this] { workerMain(); });

    std::string readBuf;
    uint64_t lastIdleCheckMs = monotonicMs();
    uint64_t lastPumpMs = monotonicMs();

    for (;;) {
      const int timeoutMs = (phase == Phase::Recording) ? 33 : 1000;
      pollfd pfds[2]{};
      pfds[0].fd = inFd;
      pfds[0].events = POLLIN;
      pfds[1].fd = eventPipe[0];
      pfds[1].events = POLLIN;
      int rc = ::poll(pfds, 2, timeoutMs);
      if (rc < 0) {
        if (errno == EINTR)
          continue;
        break;
      }

      if (pfds[1].revents & POLLIN) {
        char dummy[64];
        while (::read(eventPipe[0], dummy, sizeof dummy) > 0) {}
        handleWorkerEvents();
      }

      if (pfds[0].revents & (POLLIN | POLLHUP | POLLERR)) {
        char buf[8192];
        ssize_t n = isSocket ? ::recv(inFd, buf, sizeof buf, MSG_DONTWAIT)
                             : ::read(inFd, buf, sizeof buf);
        if (n > 0) {
          readBuf.append(buf, static_cast<size_t>(n));
          size_t nl = 0;
          while ((nl = readBuf.find('\n')) != std::string::npos) {
            std::string line = readBuf.substr(0, nl);
            readBuf.erase(0, nl + 1);
            if (!line.empty() && line.back() == '\r')
              line.pop_back();
            if (!line.empty())
              handleHostCommand(line);
          }
        } else if (n == 0 || (n < 0 && errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK)) {
          break;
        }
      }

      const uint64_t now = monotonicMs();
      if (phase == Phase::Recording && now - lastPumpMs >= 30) {
        lastPumpMs = now;
        pumpAudio();
      }
      if (now - lastIdleCheckMs >= 1000) {
        lastIdleCheckMs = now;
        if (phase == Phase::Idle && workerHasRuntime.load(std::memory_order_acquire)) {
          WorkerTask idle;
          idle.kind = WorkerTask::Kind::IdleCheck;
          idle.idleMinutes = voiceEnabled ? idleUnloadMinutes : -1;
          pushTask(std::move(idle));
        }
      }
    }
    return 0;
  }
};

int runOneShot(const std::string &root, const std::string &model, const std::string &lang) {
  const bool qwen = model == kQwen3Id;
  if (!qwen && model != kSenseVoiceId)
    return 2;
  void *lib = dlopen((root + "/" + kRuntimeDir + "/libsherpa-onnx-c-api.so").c_str(),
                     RTLD_NOW | RTLD_LOCAL);
  if (!lib) {
    std::cerr << dlerror() << '\n';
    return 1;
  }
#define LOAD(name)                                                                                 \
  auto name = reinterpret_cast<decltype(&SherpaOnnx##name)>(dlsym(lib, "SherpaOnnx" #name));       \
  if (!name) return 1
  LOAD(CreateOfflineRecognizer);
  LOAD(DestroyOfflineRecognizer);
  LOAD(CreateOfflineStream);
  LOAD(DestroyOfflineStream);
  LOAD(OfflineStreamSetOption);
  LOAD(AcceptWaveformOffline);
  LOAD(DecodeOfflineStream);
  LOAD(GetOfflineStreamResult);
  LOAD(DestroyOfflineRecognizerResult);
  LOAD(CreateVoiceActivityDetector);
  LOAD(DestroyVoiceActivityDetector);
  LOAD(VoiceActivityDetectorAcceptWaveform);
  LOAD(VoiceActivityDetectorFlush);
  LOAD(VoiceActivityDetectorEmpty);
  LOAD(VoiceActivityDetectorFront);
  LOAD(VoiceActivityDetectorPop);
  LOAD(DestroySpeechSegment);
#undef LOAD

  SherpaOnnxVadModelConfig vadCfg{};
  const auto silero = root + "/" + kVadFile;
  auto &v = vadCfg.silero_vad;
  v.model = silero.c_str();
  v.threshold = 0.50f;
  v.min_silence_duration = 0.55f;
  v.min_speech_duration = 0.15f;
  v.window_size = 512;
  v.max_speech_duration = qwen ? 10.f : 20.f;
  vadCfg.sample_rate = 16000;
  vadCfg.num_threads = 1;
  vadCfg.provider = "cpu";
  auto vad = CreateVoiceActivityDetector(&vadCfg, 125.f);
  if (!vad)
    return 1;
  int16_t pcm[512];
  float samples[512]{};
  for (int i = 0; i < 11; ++i)
    VoiceActivityDetectorAcceptWaveform(vad, samples, 512);
  while (std::cin.read(reinterpret_cast<char *>(pcm), sizeof pcm) || std::cin.gcount()) {
    auto n = std::cin.gcount() / 2;
    std::transform(pcm, pcm + n, samples, [](auto x) { return x / 32768.f; });
    VoiceActivityDetectorAcceptWaveform(vad, samples, n);
  }
  VoiceActivityDetectorFlush(vad);
  if (VoiceActivityDetectorEmpty(vad)) {
    DestroyVoiceActivityDetector(vad);
    return 0;
  }

  SherpaOnnxOfflineRecognizerConfig cfg{};
  auto &m = cfg.model_config;
  m.num_threads = std::clamp(int(std::thread::hardware_concurrency()) / 2, 2, 6);
  m.provider = "cpu";
  cfg.decoding_method = "greedy_search";
  const auto dir = root + "/" + model + "/";
  const auto sv = dir + "model.int8.onnx", tokens = dir + "tokens.txt";
  const auto conv = dir + "conv_frontend.onnx", enc = dir + "encoder.int8.onnx";
  const auto dec = dir + "decoder.int8.onnx", tokenizer = dir + "tokenizer";
  if (qwen) {
    auto &q = m.qwen3_asr;
    q.conv_frontend = conv.c_str();
    q.encoder = enc.c_str();
    q.decoder = dec.c_str();
    q.tokenizer = tokenizer.c_str();
    q.max_total_len = 512;
    q.max_new_tokens = 192;
    q.temperature = 1e-6f;
    q.top_p = 0.8f;
    q.seed = 42;
    q.hotwords = "";
  } else {
    cfg.feat_config.sample_rate = 16000;
    cfg.feat_config.feature_dim = 80;
    m.sense_voice.model = sv.c_str();
    m.sense_voice.language = lang.c_str();
    m.sense_voice.use_itn = 1;
    m.tokens = tokens.c_str();
  }
  auto recognizer = CreateOfflineRecognizer(&cfg);
  if (!recognizer)
    return 1;
  VoiceTranscript combined;
  while (!VoiceActivityDetectorEmpty(vad)) {
    auto segment = VoiceActivityDetectorFront(vad);
    auto stream = CreateOfflineStream(recognizer);
    if (!segment || !stream)
      return 1;
    if (qwen && lang != "auto")
      OfflineStreamSetOption(stream, "language", qwen3LanguageName(lang));
    AcceptWaveformOffline(stream, 16000, segment->samples, segment->n);
    DecodeOfflineStream(recognizer, stream);
    auto result = GetOfflineStreamResult(stream);
    if (!result)
      return 1;
    std::string event = result->event ? result->event : "";
    for (auto &c : event)
      c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    bool noise = false;
    for (auto tag : {"bgm", "noise", "applause", "laughter", "cough", "sneeze"})
      noise |= event.find(tag) != std::string::npos;
    if (result->text && (!noise || event.find("speech") != std::string::npos))
      appendVoiceSegment(combined, {cleanRecognizedText(result->text), {}});
    DestroyOfflineRecognizerResult(result);
    DestroyOfflineStream(stream);
    DestroySpeechSegment(segment);
    VoiceActivityDetectorPop(vad);
  }
  DestroyOfflineRecognizer(recognizer);
  DestroyVoiceActivityDetector(vad);
  std::cout << combined.text;
  return 0;
}

} // namespace
} // namespace finput::voice

int main(int argc, char **argv) {
  if (argc >= 2 && std::string_view(argv[1]) == "--daemon") {
    std::string exeDir;
    std::error_code ec;
    auto self = std::filesystem::read_symlink("/proc/self/exe", ec);
    if (!ec && self.has_parent_path())
      exeDir = self.parent_path().string();
    else if (argc > 0 && argv[0])
      exeDir = std::filesystem::path(argv[0]).parent_path().string();

    sockaddr sa{};
    socklen_t len = sizeof sa;
    const bool isSocket = ::getsockname(STDIN_FILENO, &sa, &len) == 0 && sa.sa_family == AF_UNIX;
    finput::voice::VoiceDaemon daemon(STDIN_FILENO, isSocket ? STDIN_FILENO : STDOUT_FILENO,
                                      isSocket, std::move(exeDir));
    return daemon.run();
  }
  if (argc == 4)
    return finput::voice::runOneShot(argv[1], argv[2], argv[3]);
  return 2;
}
