#pragma once
#include <windows.h>
#include <mmsystem.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace voice {

/// Build an in-memory 16-bit 48 kHz mono RIFF/WAVE PCM beep with continuous
/// phase and smooth attack/decay envelopes (crisp single "boop" without clicks).
inline std::vector<uint8_t> buildCrispBeepWav(float startFreqHz, float endFreqHz,
                                              int durationMs, float gain,
                                              int glideMs = 18,
                                              int sampleRate = 48000) {
  const int n = std::max(1, (sampleRate * durationMs) / 1000);
  const int glideSamples = std::max(1, std::min(n, (sampleRate * glideMs) / 1000));
  const int fadeIn = std::max(1, std::min(n / 4, (sampleRate * 4) / 1000));
  const int tailSamples = std::max(1, n - fadeIn);

  std::vector<int16_t> pcm(n);
  constexpr float kTwoPi = 6.28318530718f;
  constexpr float kPi = 3.14159265359f;
  double phase = 0.0;

  for (int i = 0; i < n; ++i) {
    const float g = std::min(1.0f, static_cast<float>(i) / static_cast<float>(glideSamples));
    const float smoothG = 0.5f - 0.5f * std::cos(kPi * g);
    const float freq = startFreqHz + (endFreqHz - startFreqHz) * smoothG;
    phase += static_cast<double>(kTwoPi) * static_cast<double>(freq) / static_cast<double>(sampleRate);

    float env = 1.0f;
    if (i < fadeIn) {
      const float t = static_cast<float>(i) / static_cast<float>(fadeIn);
      env = 0.5f - 0.5f * std::cos(kPi * t);
    } else {
      const float t = static_cast<float>(i - fadeIn) / static_cast<float>(tailSamples);
      // Smooth exponential decay combined with a gentle final cosine taper to zero.
      const float decay = std::exp(-3.2f * t);
      const float endFade = t > 0.72f ? (0.5f + 0.5f * std::cos(kPi * (t - 0.72f) / 0.28f)) : 1.0f;
      env = decay * endFade;
    }

    const float val = std::clamp(static_cast<float>(std::sin(phase)) * gain * env, -0.95f, 0.95f);
    pcm[i] = static_cast<int16_t>(val * 32767.0f);
  }

  const uint32_t dataBytes = static_cast<uint32_t>(pcm.size() * sizeof(int16_t));
  const uint32_t riffSize = 36 + dataBytes;
  const uint16_t channels = 1;
  const uint32_t sr = static_cast<uint32_t>(sampleRate);
  const uint32_t byteRate = sr * channels * 2;
  const uint16_t blockAlign = 2;
  const uint16_t bits = 16;
  const uint32_t fmtSize = 16;
  const uint16_t pcmTag = 1;

  std::vector<uint8_t> wav(44 + dataBytes);
  auto put = [&](size_t off, const void *src, size_t len) {
    std::memcpy(wav.data() + off, src, len);
  };
  put(0, "RIFF", 4);
  put(4, &riffSize, 4);
  put(8, "WAVE", 4);
  put(12, "fmt ", 4);
  put(16, &fmtSize, 4);
  put(20, &pcmTag, 2);
  put(22, &channels, 2);
  put(24, &sr, 4);
  put(28, &byteRate, 4);
  put(32, &blockAlign, 2);
  put(34, &bits, 2);
  put(36, "data", 4);
  put(40, &dataBytes, 4);
  if (dataBytes > 0)
    put(44, pcm.data(), dataBytes);
  return wav;
}

class VoiceSoundCue {
  // Buffers must outlive SND_ASYNC playback.
  const std::vector<uint8_t> readyWav;
  const std::vector<uint8_t> stopWav;
  mutable std::atomic<ULONGLONG> lastPlayTick{0};

public:
  VoiceSoundCue()
      : readyWav(buildCrispBeepWav(860.0f, 940.0f, 68, 0.24f)),
        stopWav(buildCrispBeepWav(660.0f, 540.0f, 52, 0.13f)) {}

  VoiceSoundCue(const VoiceSoundCue &) = delete;
  VoiceSoundCue &operator=(const VoiceSoundCue &) = delete;

  ~VoiceSoundCue() { stop(); }

  void stop() const {
    const ULONGLONG started = lastPlayTick.exchange(0, std::memory_order_acq_rel);
    if (started && GetTickCount64() - started < 300ULL)
      PlaySoundW(nullptr, nullptr, 0);
  }

  void playReady() const {
    if (!readyWav.empty()) {
      lastPlayTick.store(GetTickCount64(), std::memory_order_release);
      PlaySoundW(reinterpret_cast<LPCWSTR>(readyWav.data()), nullptr,
                 SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
    }
  }

  void playStop() const {
    if (!stopWav.empty()) {
      lastPlayTick.store(GetTickCount64(), std::memory_order_release);
      PlaySoundW(reinterpret_cast<LPCWSTR>(stopWav.data()), nullptr,
                 SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
    }
  }
};

} // namespace voice
