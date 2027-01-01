#pragma once
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <signal.h>
#include <spawn.h>
#include <string>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

extern char **environ;

namespace finput::voice {

/// Build an in-memory 16-bit 48 kHz mono RIFF/WAVE PCM beep with continuous
/// phase and smooth attack/decay envelopes (exact port of Windows voice_sound.hpp).
inline std::vector<uint8_t> buildCrispBeepWav(float startFreqHz, float endFreqHz,
                                              int durationMs, float gain,
                                              int glideMs = 18,
                                              int sampleRate = 48000) {
  const int n = std::max(1, (sampleRate * durationMs) / 1000);
  const int glideSamples = std::max(1, std::min(n, (sampleRate * glideMs) / 1000));
  const int fadeIn = std::max(1, std::min(n / 4, (sampleRate * 4) / 1000));
  const int tailSamples = std::max(1, n - fadeIn);

  std::vector<int16_t> pcm(static_cast<size_t>(n));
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
      const float decay = std::exp(-3.2f * t);
      const float endFade = t > 0.72f ? (0.5f + 0.5f * std::cos(kPi * (t - 0.72f) / 0.28f)) : 1.0f;
      env = decay * endFade;
    }

    const float val = std::clamp(static_cast<float>(std::sin(phase)) * gain * env, -0.95f, 0.95f);
    pcm[static_cast<size_t>(i)] = static_cast<int16_t>(val * 32767.0f);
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
  std::string readyPath;
  std::string stopPath;
  mutable std::mutex mutex;
  mutable pid_t playingPid = -1;
  mutable uint64_t lastPlayMs = 0;

  static uint64_t nowMs() {
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
  }

  static std::string writeCueFile(const char *tag, const std::vector<uint8_t> &wav) {
    const char *runtime = std::getenv("XDG_RUNTIME_DIR");
    std::string dir = (runtime && *runtime) ? std::string(runtime) : "/tmp";
    std::string path = dir + "/finput-voice-" + tag + "-" + std::to_string(::getuid()) + ".wav";
    int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0)
      return {};
    size_t written = 0;
    while (written < wav.size()) {
      ssize_t n = ::write(fd, wav.data() + written, wav.size() - written);
      if (n <= 0)
        break;
      written += static_cast<size_t>(n);
    }
    ::close(fd);
    return written == wav.size() ? path : std::string{};
  }

  void reapLocked() const {
    if (playingPid > 0) {
      int st = 0;
      pid_t r = ::waitpid(playingPid, &st, WNOHANG);
      if (r == playingPid || (r < 0 && errno == ECHILD))
        playingPid = -1;
    }
  }

  static bool hasAudioServer() {
    if (const char *pulse = std::getenv("PULSE_SERVER"); pulse && *pulse)
      return true;
    const char *runtime = std::getenv("XDG_RUNTIME_DIR");
    if (!runtime || !*runtime)
      return false;
    struct stat st{};
    const std::string base(runtime);
    return ::stat((base + "/pipewire-0").c_str(), &st) == 0 ||
           ::stat((base + "/pulse/native").c_str(), &st) == 0;
  }

  bool playFile(const std::string &path) const {
    if (path.empty() || !hasAudioServer())
      return false;
    std::lock_guard<std::mutex> lock(mutex);
    reapLocked();
    int devnull = ::open("/dev/null", O_RDWR | O_CLOEXEC);
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    if (devnull >= 0) {
      posix_spawn_file_actions_adddup2(&actions, devnull, STDIN_FILENO);
      posix_spawn_file_actions_adddup2(&actions, devnull, STDOUT_FILENO);
      posix_spawn_file_actions_adddup2(&actions, devnull, STDERR_FILENO);
    }
    auto trySpawn = [&](const char *prog, char *const argv[]) -> pid_t {
      pid_t pid = -1;
      if (::posix_spawnp(&pid, prog, &actions, nullptr, argv, environ) == 0 && pid > 0)
        return pid;
      return -1;
    };
    std::string pCopy = path;
    char pw0[] = "pw-play";
    char pw1[] = "--media-role=Notification";
    char *pwArgs[] = {pw0, pw1, pCopy.data(), nullptr};
    pid_t pid = trySpawn("pw-play", pwArgs);
    if (pid < 0) {
      char pa0[] = "paplay";
      char *paArgs[] = {pa0, pCopy.data(), nullptr};
      pid = trySpawn("paplay", paArgs);
    }
    if (pid < 0) {
      char ap0[] = "aplay";
      char ap1[] = "-q";
      char *apArgs[] = {ap0, ap1, pCopy.data(), nullptr};
      pid = trySpawn("aplay", apArgs);
    }
    posix_spawn_file_actions_destroy(&actions);
    if (devnull >= 0)
      ::close(devnull);
    if (pid > 0) {
      playingPid = pid;
      lastPlayMs = nowMs();
      return true;
    }
    return false;
  }

public:
  VoiceSoundCue() {
    readyPath = writeCueFile("ready", buildCrispBeepWav(860.0f, 940.0f, 68, 0.24f));
    stopPath = writeCueFile("stop", buildCrispBeepWav(660.0f, 540.0f, 52, 0.13f));
  }
  VoiceSoundCue(const VoiceSoundCue &) = delete;
  VoiceSoundCue &operator=(const VoiceSoundCue &) = delete;
  ~VoiceSoundCue() {
    stop();
    if (!readyPath.empty()) ::unlink(readyPath.c_str());
    if (!stopPath.empty()) ::unlink(stopPath.c_str());
  }

  void stop() const {
    std::lock_guard<std::mutex> lock(mutex);
    reapLocked();
    if (playingPid > 0 && lastPlayMs > 0 && nowMs() - lastPlayMs < 300ULL) {
      ::kill(playingPid, SIGTERM);
      ::waitpid(playingPid, nullptr, WNOHANG);
      playingPid = -1;
    }
    lastPlayMs = 0;
  }

  bool playReady() const { return playFile(readyPath); }
  bool playStop() const { return playFile(stopPath); }
};

} // namespace finput::voice
