// One isolated process per utterance. Use the same pinned C ABI as Windows.
#include "../windows/third_party/sherpa-onnx-c-api.h"
#include <algorithm>
#include <cctype>
#include <dlfcn.h>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

int main(int argc, char **argv) {
  if (argc != 4)
    return 2;
  const std::string root = argv[1], model = argv[2], lang = argv[3];
  const bool qwen = model == "qwen3-asr-0.6b-int8";
  if (!qwen && model != "sense-voice-small-int8")
    return 2;
  void *lib = dlopen((root + "/runtime-2.0.4/libsherpa-onnx-c-api.so").c_str(),
                     RTLD_NOW | RTLD_LOCAL);
  if (!lib) {
    std::cerr << dlerror() << '\n';
    return 1;
  }
#define LOAD(name) \
  auto name = reinterpret_cast<decltype(&SherpaOnnx##name)>(dlsym(lib, "SherpaOnnx" #name)); \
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
  const auto silero = root + "/silero_vad.onnx";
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
  // Prime Silero before the first syllable, even if speech starts on key-down.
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
  std::string text;
  while (!VoiceActivityDetectorEmpty(vad)) {
    auto segment = VoiceActivityDetectorFront(vad);
    auto stream = CreateOfflineStream(recognizer);
    if (!segment || !stream)
      return 1;
    if (qwen && lang != "auto")
      OfflineStreamSetOption(stream, "language", lang == "zh" ? "Chinese" :
                             lang == "ja" ? "Japanese" : "English");
    AcceptWaveformOffline(stream, 16000, segment->samples, segment->n);
    DecodeOfflineStream(recognizer, stream);
    auto result = GetOfflineStreamResult(stream);
    if (!result)
      return 1;
    std::string event = result->event ? result->event : "";
    for (auto &c : event)
      c = std::tolower(static_cast<unsigned char>(c));
    bool noise = false;
    for (auto tag : {"bgm", "noise", "applause", "laughter", "cough", "sneeze"})
      noise |= event.find(tag) != std::string::npos;
    if (result->text && (!noise || event.find("speech") != std::string::npos)) {
      if (!text.empty() && std::isalpha(static_cast<unsigned char>(*result->text)) &&
          static_cast<unsigned char>(text.back()) < 128 && text.back() != ' ')
        text += ' ';
      text += result->text;
    }
    DestroyOfflineRecognizerResult(result);
    DestroyOfflineStream(stream);
    DestroySpeechSegment(segment);
    VoiceActivityDetectorPop(vad);
  }
  DestroyOfflineRecognizer(recognizer);
  DestroyVoiceActivityDetector(vad);
  std::cout << text;
}
