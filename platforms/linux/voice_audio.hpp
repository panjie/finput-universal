#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

extern char **environ;

namespace finput::voice {

constexpr int kTargetSampleRate = 16000;
constexpr size_t kSpectrumBands = 16;

inline uint64_t monotonicMs() {
  using namespace std::chrono;
  return static_cast<uint64_t>(
      duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

/// Compute 16 perceptual-spaced frequency bar energies in [0, 1] and overall
/// dB-mapped loudness in [0, 1] from a trailing window of 16 kHz mono samples.
/// Exact port of Windows platforms/windows/native/voice_audio.hpp.
inline float computeSpectrumBands(const float *samples, size_t count,
                                  std::array<float, kSpectrumBands> &bands) {
  bands.fill(0.0f);
  if (!samples || count == 0)
    return 0.0f;

  constexpr size_t kWindow = 512;
  const size_t n = std::min(count, kWindow);
  const float *win = samples + (count - n);

  double rmsAcc = 0.0;
  for (size_t i = 0; i < n; ++i)
    rmsAcc += static_cast<double>(win[i]) * static_cast<double>(win[i]);
  const float rms = static_cast<float>(std::sqrt(rmsAcc / static_cast<double>(n)));

  // Map perceptual microphone loudness from -46 dBFS (quiet floor) to -16 dBFS (full voice).
  const float db = 20.0f * std::log10(std::max(rms, 1e-6f));
  const float vol = std::clamp((db + 46.0f) / 30.0f, 0.0f, 1.0f);
  if (vol <= 0.0f)
    return 0.0f;

  static constexpr std::array<float, kSpectrumBands> kBandFreqs = {
      110.f, 160.f, 220.f, 300.f, 400.f, 540.f, 720.f, 950.f,
      1250.f, 1650.f, 2150.f, 2800.f, 3600.f, 4600.f, 5700.f, 6800.f};
  constexpr float kTwoPi = 6.28318530718f;
  constexpr float kPi = 3.14159265359f;

  struct SpectrumTables {
    std::array<float, kWindow> hann512{};
    std::array<float, kSpectrumBands> coeffs{};
    std::array<float, kSpectrumBands> bells{};
    SpectrumTables() {
      const float denom512 = static_cast<float>(kWindow - 1);
      for (size_t i = 0; i < kWindow; ++i)
        hann512[i] = 0.5f * (1.0f - std::cos(kTwoPi * static_cast<float>(i) / denom512));
      for (size_t b = 0; b < kSpectrumBands; ++b) {
        const float omega = kTwoPi * kBandFreqs[b] / static_cast<float>(kTargetSampleRate);
        coeffs[b] = 2.0f * std::cos(omega);
        bells[b] = 0.45f + 0.55f * std::sin(kPi * (static_cast<float>(b) + 0.5f) /
                                            static_cast<float>(kSpectrumBands));
      }
    }
  };
  static const SpectrumTables tables;

  std::array<float, kWindow> windowed{};
  if (n == kWindow) {
    for (size_t i = 0; i < n; ++i)
      windowed[i] = win[i] * tables.hann512[i];
  } else {
    const float denom = n > 1 ? static_cast<float>(n - 1) : 1.0f;
    for (size_t i = 0; i < n; ++i)
      windowed[i] = win[i] * (0.5f * (1.0f - std::cos(kTwoPi * static_cast<float>(i) / denom)));
  }

  const float magScale = static_cast<float>(n) * 0.25f + 1e-6f;
  for (size_t b = 0; b < kSpectrumBands; ++b) {
    const float coeff = tables.coeffs[b];
    float q0 = 0.0f, q1 = 0.0f, q2 = 0.0f;
    for (size_t i = 0; i < n; ++i) {
      q0 = coeff * q1 - q2 + windowed[i];
      q2 = q1;
      q1 = q0;
    }
    const float power = std::max(0.0f, q1 * q1 + q2 * q2 - coeff * q1 * q2);
    const float mag = std::sqrt(power) / magScale;
    const float rel = std::clamp(mag / (rms * 0.45f + 1e-5f), 0.25f, 1.35f);
    bands[b] = std::clamp(vol * tables.bells[b] * (0.45f + 0.55f * rel), 0.0f, 1.0f);
  }
  return vol;
}

class VoiceAudioCapture {
  std::thread worker;
  std::atomic<bool> active{false};
  std::atomic<bool> stopRequested{false};
  std::atomic<uint64_t> suppressUntilMs{0};
  std::atomic<size_t> suppressBudgetSamples{0};
  int wakePipe[2]{-1, -1};
  pid_t recorderPid = -1;
  int audioFd = -1;

  mutable std::mutex mutex;
  std::vector<float> pendingSamples;
  std::vector<float> visWindow;
  std::array<float, kSpectrumBands> smoothedLevels{};
  float smoothedRms = 0.0f;
  std::string runtimeError;

  void pushAudio(const float *data, size_t count) {
    if (!data || count == 0)
      return;
    if (monotonicMs() < suppressUntilMs.load(std::memory_order_acquire)) {
      size_t budget = suppressBudgetSamples.load(std::memory_order_acquire);
      if (budget > 0) {
        const size_t drop = std::min(count, budget);
        suppressBudgetSamples.store(budget - drop, std::memory_order_release);
        data += drop;
        count -= drop;
        if (count == 0) {
          decayLevels();
          return;
        }
      }
    }
    constexpr size_t kVisWindow = 512;
    if (count >= kVisWindow) {
      visWindow.assign(data + (count - kVisWindow), data + count);
    } else {
      visWindow.insert(visWindow.end(), data, data + count);
      if (visWindow.size() > kVisWindow) {
        visWindow.erase(visWindow.begin(),
                        visWindow.begin() + static_cast<ptrdiff_t>(visWindow.size() - kVisWindow));
      }
    }
    std::array<float, kSpectrumBands> instant{};
    const float instantRms = computeSpectrumBands(visWindow.data(), visWindow.size(), instant);
    std::lock_guard<std::mutex> lock(mutex);
    pendingSamples.insert(pendingSamples.end(), data, data + count);
    for (size_t i = 0; i < kSpectrumBands; ++i) {
      const float target = instant[i];
      const float alpha = target > smoothedLevels[i] ? 0.72f : 0.28f;
      smoothedLevels[i] = smoothedLevels[i] + (target - smoothedLevels[i]) * alpha;
    }
    const float rmsAlpha = instantRms > smoothedRms ? 0.72f : 0.30f;
    smoothedRms = smoothedRms + (instantRms - smoothedRms) * rmsAlpha;
  }

  void decayLevels() {
    std::lock_guard<std::mutex> lock(mutex);
    for (float &v : smoothedLevels)
      v *= 0.85f;
    smoothedRms *= 0.85f;
  }

  void terminateRecorder() {
    if (recorderPid > 0) {
      ::kill(recorderPid, SIGTERM);
      bool reaped = false;
      for (int i = 0; i < 20; ++i) {
        int st = 0;
        pid_t r = ::waitpid(recorderPid, &st, WNOHANG);
        if (r == recorderPid || (r < 0 && errno == ECHILD)) {
          reaped = true;
          break;
        }
        usleep(10000);
      }
      if (!reaped) {
        ::kill(recorderPid, SIGKILL);
        ::waitpid(recorderPid, nullptr, 0);
      }
      recorderPid = -1;
    }
    if (audioFd >= 0) {
      ::close(audioFd);
      audioFd = -1;
    }
  }

  void captureLoop(bool japaneseUi) {
    uint8_t rawBuf[2048];
    uint8_t carry = 0;
    bool hasCarry = false;
    std::vector<float> chunk;
    chunk.reserve(1024);

    while (!stopRequested.load(std::memory_order_acquire)) {
      pollfd pfds[2]{};
      pfds[0].fd = wakePipe[0];
      pfds[0].events = POLLIN;
      pfds[1].fd = audioFd;
      pfds[1].events = POLLIN;
      int rc = ::poll(pfds, 2, 30);
      if (rc < 0) {
        if (errno == EINTR)
          continue;
        break;
      }
      if (pfds[0].revents & POLLIN) {
        char dummy[32];
        while (::read(wakePipe[0], dummy, sizeof dummy) > 0) {}
        if (stopRequested.load(std::memory_order_acquire))
          break;
      }
      if (pfds[1].revents & (POLLIN | POLLHUP | POLLERR)) {
        ssize_t n = ::read(audioFd, rawBuf, sizeof rawBuf);
        if (n > 0) {
          chunk.clear();
          size_t idx = 0;
          if (hasCarry) {
            int16_t s = static_cast<int16_t>(
                static_cast<uint16_t>(carry) | (static_cast<uint16_t>(rawBuf[0]) << 8));
            chunk.push_back(static_cast<float>(s) / 32768.0f);
            hasCarry = false;
            idx = 1;
          }
          while (idx + 1 < static_cast<size_t>(n)) {
            int16_t s = static_cast<int16_t>(
                static_cast<uint16_t>(rawBuf[idx]) | (static_cast<uint16_t>(rawBuf[idx + 1]) << 8));
            chunk.push_back(static_cast<float>(s) / 32768.0f);
            idx += 2;
          }
          if (idx < static_cast<size_t>(n)) {
            carry = rawBuf[idx];
            hasCarry = true;
          }
          if (!chunk.empty())
            pushAudio(chunk.data(), chunk.size());
        } else if (n == 0 || (n < 0 && errno != EINTR && errno != EAGAIN)) {
          if (!stopRequested.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> lock(mutex);
            runtimeError = japaneseUi ? "マイクの録音が中断されました"
                                      : "麦克风录音异常中断，请检查 PipeWire 和麦克风";
          }
          break;
        }
      } else {
        decayLevels();
      }
    }
    terminateRecorder();
    active.store(false, std::memory_order_release);
  }

public:
  VoiceAudioCapture() {
    if (::pipe2(wakePipe, O_NONBLOCK | O_CLOEXEC) != 0)
      wakePipe[0] = wakePipe[1] = -1;
  }
  VoiceAudioCapture(const VoiceAudioCapture &) = delete;
  VoiceAudioCapture &operator=(const VoiceAudioCapture &) = delete;
  ~VoiceAudioCapture() {
    stop();
    if (wakePipe[0] >= 0) ::close(wakePipe[0]);
    if (wakePipe[1] >= 0) ::close(wakePipe[1]);
  }

  bool start(bool japaneseUi, std::string &errorOut,
             const std::atomic<uint64_t> *requested = nullptr, uint64_t token = 0) {
    stop();
    {
      std::lock_guard<std::mutex> lock(mutex);
      pendingSamples.clear();
      visWindow.clear();
      smoothedLevels.fill(0.0f);
      smoothedRms = 0.0f;
      runtimeError.clear();
    }
    suppressUntilMs.store(0, std::memory_order_release);
    suppressBudgetSamples.store(0, std::memory_order_release);
    if (wakePipe[0] >= 0) {
      char dummy[64];
      while (::read(wakePipe[0], dummy, sizeof dummy) > 0) {}
    }
    stopRequested.store(false, std::memory_order_release);
    if (requested && requested->load(std::memory_order_acquire) != token)
      return false;

    int pipefd[2]{-1, -1};
    if (::pipe2(pipefd, O_CLOEXEC) != 0) {
      errorOut = japaneseUi ? "録音パイプの作成に失敗しました" : "无法创建录音通道";
      return false;
    }
    int devnull = ::open("/dev/null", O_RDWR | O_CLOEXEC);
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, pipefd[1], STDOUT_FILENO);
    if (devnull >= 0) {
      posix_spawn_file_actions_adddup2(&actions, devnull, STDIN_FILENO);
      posix_spawn_file_actions_adddup2(&actions, devnull, STDERR_FILENO);
    }
    char arg0[] = "pw-record";
    char arg1[] = "--raw";
    char arg2[] = "--rate";
    char arg3[] = "16000";
    char arg4[] = "--channels";
    char arg5[] = "1";
    char arg6[] = "--format";
    char arg7[] = "s16";
    char arg8[] = "-";
    char *argv[] = {arg0, arg1, arg2, arg3, arg4, arg5, arg6, arg7, arg8, nullptr};
    pid_t pid = -1;
    int err = ::posix_spawnp(&pid, "pw-record", &actions, nullptr, argv, environ);
    posix_spawn_file_actions_destroy(&actions);
    if (devnull >= 0)
      ::close(devnull);
    ::close(pipefd[1]);
    if (err != 0 || pid <= 0) {
      ::close(pipefd[0]);
      errorOut = japaneseUi ? "録音を開始できません（pw-record を確認してください）"
                            : "无法启动麦克风录音（请确认已安装 pw-record）";
      return false;
    }
    ::fcntl(pipefd[0], F_SETFL, O_NONBLOCK);
    recorderPid = pid;
    audioFd = pipefd[0];
    active.store(true, std::memory_order_release);
    worker = std::thread([this, japaneseUi] { captureLoop(japaneseUi); });
    return true;
  }

  void requestStop() {
    stopRequested.store(true, std::memory_order_release);
    if (wakePipe[1] >= 0) {
      char b = 1;
      (void)::write(wakePipe[1], &b, 1);
    }
  }

  void stop() {
    requestStop();
    if (worker.joinable())
      worker.join();
    terminateRecorder();
    active.store(false, std::memory_order_release);
  }

  bool running() const { return active.load(std::memory_order_acquire); }

  bool takeRuntimeError(std::string &out) {
    std::lock_guard<std::mutex> lock(mutex);
    if (runtimeError.empty())
      return false;
    out = std::move(runtimeError);
    runtimeError.clear();
    return true;
  }

  void suppressForMs(uint64_t ms) {
    suppressBudgetSamples.store(static_cast<size_t>((ms * kTargetSampleRate) / 1000),
                                std::memory_order_release);
    suppressUntilMs.store(monotonicMs() + ms, std::memory_order_release);
  }

  void drainSamples(std::vector<float> &out) {
    std::lock_guard<std::mutex> lock(mutex);
    if (pendingSamples.empty())
      return;
    if (out.empty()) {
      out.swap(pendingSamples);
      return;
    }
    out.insert(out.end(), pendingSamples.begin(), pendingSamples.end());
    pendingSamples.clear();
  }

  float copyLevels(std::array<float, kSpectrumBands> &out) const {
    std::lock_guard<std::mutex> lock(mutex);
    out = smoothedLevels;
    return smoothedRms;
  }
};

} // namespace finput::voice
