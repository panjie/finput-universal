#pragma once
#include "common.hpp"
#include "../third_party/sherpa-onnx-c-api.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <fstream>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace voice {

// Keep the package layout in sync with settings/VoiceAssets.cs. The active
// pointer is replaced atomically; legacy flat files are never load candidates.
inline std::optional<fs::path> activeVoicePackage(const fs::path &voiceDir) {
  const auto marker = voiceDir / L"active.txt";
  HANDLE file = CreateFileW(marker.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) {
    const DWORD err = GetLastError();
    if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND)
      return fs::path{};
    return std::nullopt;
  }
  char id[34]{};
  DWORD count = 0;
  const bool valid = ReadFile(file, id, sizeof(id), &count, nullptr) && count == 33 &&
                     id[32] == '\n' && std::all_of(id, id + 32, [](char c) {
                       return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
                     });
  CloseHandle(file);
  if (!valid)
    return std::nullopt;
  return voiceDir / L"packages" / std::string(id, 32);
}

inline std::string toUtf8(std::wstring_view w) {
  if (w.empty())
    return {};
  int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                              nullptr, 0, nullptr, nullptr);
  if (n <= 0)
    return {};
  std::string out(n, '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                      out.data(), n, nullptr, nullptr);
  return out;
}

inline std::wstring cleanRecognizedText(std::wstring_view raw) {
  std::wstring cleaned;
  cleaned.reserve(raw.size());
  size_t i = 0;
  while (i < raw.size()) {
    if (i + 1 < raw.size() && raw[i] == L'<' && raw[i + 1] == L'|') {
      size_t end = raw.find(L"|>", i + 2);
      if (end != std::wstring_view::npos) {
        i = end + 2;
        continue;
      }
    }
    cleaned.push_back(raw[i]);
    ++i;
  }
  auto isSpace = [](wchar_t ch) {
    return ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n';
  };
  size_t start = 0;
  while (start < cleaned.size() && isSpace(cleaned[start]))
    ++start;
  size_t stop = cleaned.size();
  while (stop > start && isSpace(cleaned[stop - 1]))
    --stop;
  return cleaned.substr(start, stop - start);
}

inline std::string normalizeLanguageHint(std::wstring_view lang, bool activeJapanese) {
  if (lang == L"follow")
    return activeJapanese ? "ja" : "zh";
  if (lang == L"zh" || lang == L"ja" || lang == L"en")
    return toUtf8(lang);
  return "auto";
}

struct VoiceTranscript {
  std::wstring text;
  std::string lang;
};

inline void appendVoiceSegment(VoiceTranscript &combined, VoiceTranscript segment) {
  if (segment.text.empty())
    return;
  if (!combined.text.empty() && combined.text.back() <= 127 &&
      segment.text.front() <= 127 && !iswspace(combined.text.back()) &&
      !iswspace(segment.text.front()) && !iswpunct(segment.text.front()))
    combined.text.push_back(L' ');
  combined.text += segment.text;
  if (!segment.lang.empty())
    combined.lang = std::move(segment.lang);
}

inline std::string normalizeDetectedLang(const char *raw) {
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

inline LANGID detectTargetLangId(std::wstring_view text, std::string_view langHint,
                                 bool activeJapanese = false) {
  bool hasKana = false;
  bool hasHan = false;
  for (wchar_t ch : text) {
    if ((ch >= 0x3040 && ch <= 0x309F) || (ch >= 0x30A0 && ch <= 0x30FF) ||
        (ch >= 0xFF66 && ch <= 0xFF9F)) {
      hasKana = true;
      break;
    }
    if ((ch >= 0x4E00 && ch <= 0x9FFF) || (ch >= 0x3400 && ch <= 0x4DBF) ||
        (ch >= 0xF900 && ch <= 0xFAFF)) {
      hasHan = true;
    }
  }
  if (hasKana)
    return japaneseLanguage;
  if (langHint == "ja")
    return japaneseLanguage;
  if (langHint == "zh" || langHint == "yue")
    return chineseLanguage;
  if (hasHan && langHint.empty())
    return activeJapanese ? japaneseLanguage : chineseLanguage;
  return 0;
}

enum class VoiceModelKind { Unknown, SenseVoiceSmall, Qwen3Asr06B };

inline VoiceModelKind detectVoiceModel(const fs::path &voiceDir) {
  const auto marker = voiceDir / L"model.txt";
  HANDLE file = CreateFileW(marker.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) {
    const DWORD err = GetLastError();
    if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
      std::error_code ec;
      if (fs::is_regular_file(voiceDir / L"sense-voice" / L"model.int8.onnx", ec))
        return VoiceModelKind::SenseVoiceSmall;
    }
    return VoiceModelKind::Unknown;
  }
  char buf[64]{};
  DWORD count = 0;
  const bool ok = ReadFile(file, buf, sizeof(buf), &count, nullptr) && count > 0 && count < sizeof(buf);
  CloseHandle(file);
  if (!ok)
    return VoiceModelKind::Unknown;
  std::string_view sv(buf, count);
  if (sv == "sense-voice-small-int8\n")
    return VoiceModelKind::SenseVoiceSmall;
  if (sv == "qwen3-asr-0.6b-int8\n")
    return VoiceModelKind::Qwen3Asr06B;
  return VoiceModelKind::Unknown;
}

inline const char *qwen3LanguageName(std::string_view lang) {
  if (lang == "zh")
    return "Chinese";
  if (lang == "ja")
    return "Japanese";
  if (lang == "en")
    return "English";
  return nullptr;
}

class VoiceAsrEngine {
  friend struct VoiceControllerTest;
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

  HMODULE dll = nullptr;
  // Removal first deletes version.txt, which cannot succeed until the last
  // broker holding this package releases its file handle after FreeLibrary.
  HANDLE packageLease = INVALID_HANDLE_VALUE;
  Api api{};
  const SherpaOnnxOfflineRecognizer *recognizer = nullptr;
  const SherpaOnnxVoiceActivityDetector *vad = nullptr;
  fs::path loadedDir;
  VoiceModelKind loadedModel = VoiceModelKind::Unknown;
  std::string loadedLanguage;
  std::string hotwordsCsv;
  std::vector<float> vadTail;
  std::vector<float> draftSamples;
  size_t nextDraftSize = 0;
  size_t draftCooldown = 0;
  static constexpr size_t draftInterval = 12800; // 800 ms at 16 kHz
  static constexpr size_t qwenDraftInterval = 24000; // 1.5 s at 16 kHz for autoregressive LLM
  static constexpr size_t qwenMaxSamples = 10 * 16000;
  static constexpr int qwenMaxTokens = 192;
  // Reserve most of the worker for final recognition on slower CPUs.
  // Count audio, not wall time, so queued packets cannot trigger a burst.
  static size_t qwenCooldown(ULONGLONG elapsedMs) {
    return static_cast<size_t>(std::min<ULONGLONG>(elapsedMs, 1500) * 64);
  }
  std::wstring draftPrefix;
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
  ULONGLONG lastUsedTick = 0;

  template <typename Fn> static bool loadProc(HMODULE mod, const char *name, Fn &out) {
    out = reinterpret_cast<Fn>(GetProcAddress(mod, name));
    return out != nullptr;
  }

  bool loadApi(const fs::path &voiceDir, std::wstring &errorOut, bool japaneseUi) {
    if (dll && loadedDir == voiceDir && api.valid())
      return true;
    unloadLibrary();
    const auto versionPath = voiceDir / L"version.txt";
    packageLease = CreateFileW(versionPath.c_str(), GENERIC_READ, FILE_SHARE_READ,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (packageLease == INVALID_HANDLE_VALUE || !isInstalled(voiceDir)) {
      unloadLibrary();
      errorOut = japaneseUi ? L"Finput の設定から音声モデルをダウンロードしてください"
                            : L"请先在 Finput 设置中下载离线语音模型";
      return false;
    }
    const auto dllPath = voiceDir / L"sherpa-onnx-c-api.dll";
    dll = LoadLibraryExW(dllPath.c_str(), nullptr,
                         LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll) {
      unloadLibrary();
      errorOut = japaneseUi ? L"音声ランタイムの読み込みに失敗しました" : L"无法加载语音运行库";
      return false;
    }
    Api loaded{};
    bool ok =
        loadProc(dll, "SherpaOnnxCreateOfflineRecognizer", loaded.createRecognizer) &&
        loadProc(dll, "SherpaOnnxDestroyOfflineRecognizer", loaded.destroyRecognizer) &&
        loadProc(dll, "SherpaOnnxCreateOfflineStream", loaded.createStream) &&
        loadProc(dll, "SherpaOnnxDestroyOfflineStream", loaded.destroyStream) &&
        loadProc(dll, "SherpaOnnxAcceptWaveformOffline", loaded.acceptWaveform) &&
        loadProc(dll, "SherpaOnnxDecodeOfflineStream", loaded.decodeStream) &&
        loadProc(dll, "SherpaOnnxGetOfflineStreamResult", loaded.getResult) &&
        loadProc(dll, "SherpaOnnxDestroyOfflineRecognizerResult", loaded.destroyResult) &&
        loadProc(dll, "SherpaOnnxCreateVoiceActivityDetector", loaded.createVad) &&
        loadProc(dll, "SherpaOnnxDestroyVoiceActivityDetector", loaded.destroyVad) &&
        loadProc(dll, "SherpaOnnxVoiceActivityDetectorAcceptWaveform", loaded.vadAccept) &&
        loadProc(dll, "SherpaOnnxVoiceActivityDetectorEmpty", loaded.vadEmpty) &&
        loadProc(dll, "SherpaOnnxVoiceActivityDetectorFront", loaded.vadFront) &&
        loadProc(dll, "SherpaOnnxVoiceActivityDetectorPop", loaded.vadPop) &&
        loadProc(dll, "SherpaOnnxDestroySpeechSegment", loaded.destroySegment) &&
        loadProc(dll, "SherpaOnnxVoiceActivityDetectorReset", loaded.vadReset) &&
        loadProc(dll, "SherpaOnnxVoiceActivityDetectorFlush", loaded.vadFlush);
    if (!ok) {
      unloadLibrary();
      errorOut = japaneseUi ? L"音声ランタイムの形式が一致しません" : L"语音运行库版本不匹配";
      return false;
    }
    // Optional per-stream options and VAD activity probe.
    loadProc(dll, "SherpaOnnxOfflineStreamSetOption", loaded.setStreamOption);
    loadProc(dll, "SherpaOnnxVoiceActivityDetectorDetected", loaded.vadDetected);
    api = loaded;
    loadedDir = voiceDir;
    runtimeActive.store(true, std::memory_order_release);
    return true;
  }

  void unloadLibrary() {
    unloadModels();
    api = {};
    if (dll) {
      FreeLibrary(dll);
      dll = nullptr;
    }
    if (packageLease != INVALID_HANDLE_VALUE) {
      CloseHandle(packageLease);
      packageLease = INVALID_HANDLE_VALUE;
    }
    loadedDir.clear();
    runtimeActive.store(false, std::memory_order_release);
  }

  void releasePackage(const std::optional<fs::path> &current) {
    auto old = loadedDir;
    unloadLibrary();
    if (!old.empty() && current && old != *current) {
      std::error_code ec;
      // Only remove packages explicitly marked retired by VoiceAssets.
      // Switching to another installed model leaves the previous model intact.
      if (fs::is_regular_file(old / L"retired.txt", ec) &&
          DeleteFileW((old / L"version.txt").c_str())) {
        fs::remove_all(old, ec);
      }
    }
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

public:
  VoiceAsrEngine() = default;
  VoiceAsrEngine(const VoiceAsrEngine &) = delete;
  VoiceAsrEngine &operator=(const VoiceAsrEngine &) = delete;
  ~VoiceAsrEngine() { shutdown(); }

  static bool isInstalled(const fs::path &voiceDir) {
    std::error_code ec;
    auto hasFile = [&](const fs::path &p, uintmax_t bytes) {
      return fs::is_regular_file(p, ec) && fs::file_size(p, ec) == bytes;
    };
    const DWORD dirAttributes = GetFileAttributesW(voiceDir.c_str());
    if (dirAttributes == INVALID_FILE_ATTRIBUTES || (dirAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        !hasFile(voiceDir / L"version.txt", 7) ||
#if defined(__aarch64__) || defined(_M_ARM64)
        !hasFile(voiceDir / L"sherpa-onnx-c-api.dll", 5853184) ||
        !hasFile(voiceDir / L"onnxruntime.dll", 17635328) ||
        !hasFile(voiceDir / L"onnxruntime_providers_shared.dll", 104448) ||
#else
        !hasFile(voiceDir / L"sherpa-onnx-c-api.dll", 5864960) ||
        !hasFile(voiceDir / L"onnxruntime.dll", 17799168) ||
        !hasFile(voiceDir / L"onnxruntime_providers_shared.dll", 104960) ||
#endif
        !hasFile(voiceDir / L"silero_vad.onnx", 643854)) {
      return false;
    }
    const VoiceModelKind kind = detectVoiceModel(voiceDir);
    if (kind == VoiceModelKind::SenseVoiceSmall) {
      if (!hasFile(voiceDir / L"sense-voice" / L"model.int8.onnx", 239233841) ||
          !hasFile(voiceDir / L"sense-voice" / L"tokens.txt", 315894))
        return false;
    } else if (kind == VoiceModelKind::Qwen3Asr06B) {
      const auto qdir = voiceDir / L"qwen3-asr";
      const auto tdir = qdir / L"tokenizer";
      if (!hasFile(qdir / L"conv_frontend.onnx", 44148281) ||
          !hasFile(qdir / L"encoder.int8.onnx", 182491662) ||
          !hasFile(qdir / L"decoder.int8.onnx", 755914231) ||
          !hasFile(tdir / L"merges.txt", 1671853) ||
          !hasFile(tdir / L"tokenizer_config.json", 12487) ||
          !hasFile(tdir / L"vocab.json", 2776833))
        return false;
    } else {
      return false;
    }
    HANDLE ver = CreateFileW((voiceDir / L"version.txt").c_str(), GENERIC_READ, FILE_SHARE_READ,
                             nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (ver == INVALID_HANDLE_VALUE)
      return false;
    char bytes[7]{};
    DWORD count = 0;
    const bool valid = ReadFile(ver, bytes, sizeof(bytes), &count, nullptr) &&
                       count == sizeof(bytes) && std::string_view(bytes, count) == "v2.0.4\n";
    CloseHandle(ver);
    return valid;
  }

  std::atomic<bool> runtimeActive{false};
  bool modelsLoaded() const { return recognizer != nullptr && vad != nullptr; }
  bool hasLoadedRuntime() const { return runtimeActive.load(std::memory_order_acquire); }
  VoiceModelKind activeModelKind() const { return loadedModel; }

  void setHotwords(std::string csv) { hotwordsCsv = std::move(csv); }

  void refreshPackage(const std::optional<fs::path> &current) {
    if (current && !loadedDir.empty() && loadedDir != *current)
      releasePackage(current);
  }

  bool ensureLoaded(const fs::path &voiceDir, const std::string &languageHint,
                    bool japaneseUi, std::wstring &errorOut) {
    if (!loadApi(voiceDir, errorOut, japaneseUi))
      return false;

    const VoiceModelKind kind = detectVoiceModel(voiceDir);
    if (kind == VoiceModelKind::Unknown) {
      unloadLibrary();
      errorOut = japaneseUi ? L"音声モデルの形式が一致しません" : L"离线语音模型类型不受支持";
      return false;
    }

    const std::string lang = languageHint.empty() ? "auto" : languageHint;
    if (recognizer && vad && loadedModel == kind) {
      // Qwen3-ASR applies language hints per stream; no need to reload the model.
      if (kind == VoiceModelKind::Qwen3Asr06B || loadedLanguage == lang) {
        loadedLanguage = lang;
        lastUsedTick = GetTickCount64();
        return true;
      }
    }

    if (recognizer) {
      api.destroyRecognizer(recognizer);
      recognizer = nullptr;
    }

    const int hwThreads = static_cast<int>(std::thread::hardware_concurrency());
    const int threads = std::clamp(hwThreads > 0 ? hwThreads / 2 : 4, 2, 6);

    SherpaOnnxOfflineRecognizerConfig cfg{};
    std::memset(&cfg, 0, sizeof(cfg));
    cfg.model_config.num_threads = threads;
    cfg.model_config.debug = 0;
    cfg.model_config.provider = "cpu";
    cfg.decoding_method = "greedy_search";

    std::string svModelUtf8, svTokensUtf8;
    std::string qConvUtf8, qEncUtf8, qDecUtf8, qTokUtf8;
    if (kind == VoiceModelKind::SenseVoiceSmall) {
      svModelUtf8 = toUtf8((voiceDir / L"sense-voice" / L"model.int8.onnx").wstring());
      svTokensUtf8 = toUtf8((voiceDir / L"sense-voice" / L"tokens.txt").wstring());
      cfg.feat_config.sample_rate = 16000;
      cfg.feat_config.feature_dim = 80;
      cfg.model_config.sense_voice.model = svModelUtf8.c_str();
      cfg.model_config.sense_voice.language = lang.c_str();
      cfg.model_config.sense_voice.use_itn = 1;
      cfg.model_config.tokens = svTokensUtf8.c_str();
    } else if (kind == VoiceModelKind::Qwen3Asr06B) {
      const auto qdir = voiceDir / L"qwen3-asr";
      qConvUtf8 = toUtf8((qdir / L"conv_frontend.onnx").wstring());
      qEncUtf8 = toUtf8((qdir / L"encoder.int8.onnx").wstring());
      qDecUtf8 = toUtf8((qdir / L"decoder.int8.onnx").wstring());
      qTokUtf8 = toUtf8((qdir / L"tokenizer").wstring());
      cfg.model_config.qwen3_asr.conv_frontend = qConvUtf8.c_str();
      cfg.model_config.qwen3_asr.encoder = qEncUtf8.c_str();
      cfg.model_config.qwen3_asr.decoder = qDecUtf8.c_str();
      cfg.model_config.qwen3_asr.tokenizer = qTokUtf8.c_str();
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
      errorOut = japaneseUi ? L"音声モデルの初期化に失敗しました" : L"离线语音模型初始化失败";
      return false;
    }
    loadedModel = kind;
    loadedLanguage = lang;

    if (!vad) {
      const auto vadUtf8 = toUtf8((voiceDir / L"silero_vad.onnx").wstring());
      SherpaOnnxVadModelConfig vadCfg{};
      std::memset(&vadCfg, 0, sizeof(vadCfg));
      vadCfg.silero_vad.model = vadUtf8.c_str();
      vadCfg.silero_vad.threshold = 0.50f;
      vadCfg.silero_vad.min_silence_duration = 0.55f;
      vadCfg.silero_vad.min_speech_duration = 0.15f;
      vadCfg.silero_vad.window_size = 512;
      vadCfg.silero_vad.max_speech_duration = kind == VoiceModelKind::Qwen3Asr06B ? 10.0f : 20.0f;
      vadCfg.sample_rate = 16000;
      vadCfg.num_threads = 1;
      vadCfg.provider = "cpu";
      vadCfg.debug = 0;
      vad = api.createVad(&vadCfg, 60.0f);
      if (!vad) {
        unloadLibrary();
        errorOut = japaneseUi ? L"VAD モデルの初期化に失敗しました" : L"语音端点检测模型初始化失败";
        return false;
      }
    }

    lastUsedTick = GetTickCount64();
    return true;
  }

  void resetVad() {
    vadTail.clear();
    draftCooldown = 0;
    clearDraft();
    if (vad)
      api.vadReset(vad);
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
        // Keep a short lead-in while waiting for VAD to confirm speech.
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
    lastUsedTick = GetTickCount64();
  }

  VoiceTranscript transcribeDraft() {
    if (draftCooldown || draftSamples.size() < nextDraftSize || !api.vadDetected || !api.vadDetected(vad))
      return {};
    return decodeDraft([this](const float *samples, size_t count) {
      return transcribeWithLang(samples, count, true);
    });
  }

private:
  template <typename Decode>
  VoiceTranscript decodeDraft(Decode decode) {
    // Freeze completed preview blocks only. VAD retains the original audio
    // and the endpoint decode replaces the entire provisional transcript.
    const size_t interval = currentDraftInterval();
    const size_t window = currentDraftWindow();
    const size_t count = std::min(window, draftSamples.size());
    const auto start = GetTickCount64();
    auto draft = decode(draftSamples.data(), count);
    const auto elapsed = GetTickCount64() - start;
    if (loadedModel == VoiceModelKind::Qwen3Asr06B)
      draftCooldown = qwenCooldown(elapsed);
    const size_t delay = std::clamp<size_t>(elapsed * 32, interval, interval * 2);
    if (!draft.text.empty()) {
      if (!draftPrefix.empty() && iswalnum(draftPrefix.back()) && draftPrefix.back() < 128 &&
          draft.text.front() < 128 && iswalnum(draft.text.front()))
        draft.text.insert(0, 1, L' ');
      draft.text.insert(0, draftPrefix);
    }
    if (count == window) {
      if (!draft.text.empty()) draftPrefix = draft.text;
      draftSamples.erase(draftSamples.begin(), draftSamples.begin() + count);
      nextDraftSize = delay;
    } else {
      nextDraftSize = std::min(window, count + delay);
    }
    return draft;
  }

public:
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
    resetVad();
    lastUsedTick = GetTickCount64();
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

private:
  // Prefer the middle of a pause of at least 120 ms. On continuous speech
  // use the quietest 20 ms near the target instead.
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

  // VAD can exceed its target duration. Keep every sample and discard the
  // capped first pass before retrying shorter chunks.
  template<class Decode>
  static VoiceTranscript decodeBounded(const float *samples, size_t count, Decode &decode,
                                       const std::function<bool()> &cancelled) {
    if (cancelled && cancelled()) return {};
    if (count <= qwenMaxSamples) {
      int tokens = 0;
      auto result = decode(samples, count, tokens);
      // Auto language adds a prefix that sherpa strips from the returned count.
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

public:
  VoiceTranscript transcribeWithLang(const float *samples, size_t count, bool isDraft = false,
                                      const std::function<bool()> &cancelled = {}) {
    if (!samples || !recognizer) return {};
    if (!isDraft && loadedModel == VoiceModelKind::Qwen3Asr06B) {
      auto decode = [this](const float *data, size_t size, int &tokens) {
        return decodeStream(data, size, false, tokens);
      };
      return decodeBounded(samples, count, decode, cancelled);
    }
    int tokens = 0;
    return decodeStream(samples, count, isDraft, tokens);
  }

private:
  VoiceTranscript decodeStream(const float *samples, size_t count, bool isDraft, int &tokens) {
    if (!recognizer || !samples || count < 2400) // < 150 ms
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
          out.text = cleanRecognizedText(wide(res->text));
        if (res->lang && *res->lang)
          out.lang = normalizeDetectedLang(res->lang);
        else if (loadedModel == VoiceModelKind::Qwen3Asr06B && loadedLanguage != "auto")
          out.lang = loadedLanguage;
      }
      api.destroyResult(res);
    }
    api.destroyStream(stream);
    lastUsedTick = GetTickCount64();
    return out;
  }

public:
  std::wstring transcribe(const float *samples, size_t count) {
    return transcribeWithLang(samples, count).text;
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
    loadedLanguage.clear();
  }

  void shutdown(const std::optional<fs::path> &current = std::nullopt) { releasePackage(current); }

  bool checkIdleUnload(int idleMinutes, ULONGLONG now = GetTickCount64()) {
    if (!dll || idleMinutes <= 0)
      return false;
    const ULONGLONG limitMs = static_cast<ULONGLONG>(idleMinutes) * 60000ULL;
    if (now - lastUsedTick >= limitMs) {
      unloadLibrary();
      return true;
    }
    return false;
  }
};

} // namespace voice
