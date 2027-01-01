#pragma once
#include "voice/beep.hpp"
#include <windows.h>
#include <mmsystem.h>
#include <atomic>
#include <cstdint>
#include <vector>

namespace voice {

using finput::voice::buildCrispBeepWav;
using finput::voice::buildReadyBeepWav;
using finput::voice::buildStopBeepWav;

class VoiceSoundCue {
  // Buffers must outlive SND_ASYNC playback.
  const std::vector<uint8_t> readyWav;
  const std::vector<uint8_t> stopWav;
  mutable std::atomic<ULONGLONG> lastPlayTick{0};

public:
  VoiceSoundCue() : readyWav(buildReadyBeepWav()), stopWav(buildStopBeepWav()) {}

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
