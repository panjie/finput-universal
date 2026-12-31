#pragma once
#include "common.hpp"
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace voice {

constexpr int kTargetSampleRate = 16000;
constexpr size_t kSpectrumBands = 16;

// Define Core Audio and WaveFormatExtensible GUIDs inline so MinGW builds do not
// depend on extra import libraries beyond ole32.
inline constexpr CLSID kClsidMMDeviceEnumerator = {
    0xbcde0395, 0xe52f, 0x467c, {0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e}};
inline constexpr IID kIidIMMDeviceEnumerator = {
    0xa95664d2, 0x9614, 0x4f35, {0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6}};
inline constexpr IID kIidIAudioClient = {
    0x1cb9ad4c, 0xdbfa, 0x4c32, {0xb1, 0x78, 0xc2, 0xf5, 0x68, 0xa7, 0x03, 0xb2}};
inline constexpr IID kIidIAudioCaptureClient = {
    0xc8adbd64, 0xe71e, 0x48a0, {0xa4, 0xde, 0x18, 0x5c, 0x39, 0x5c, 0xd3, 0x17}};
inline constexpr GUID kSubformatPcm = {
    0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
inline constexpr GUID kSubformatIeeeFloat = {
    0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};

enum class PcmEncoding { Unsupported, Float32, Int16, Int24, Int32 };

/// Reference-counted manual-reset Win32 event so a timed-out waiter never
/// closes a HANDLE before the background thread finishes signaling it.
struct SharedEvent {
  HANDLE handle = nullptr;
  SharedEvent() : handle(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}
  SharedEvent(const SharedEvent &) = delete;
  SharedEvent &operator=(const SharedEvent &) = delete;
  ~SharedEvent() {
    if (handle)
      CloseHandle(handle);
  }
  explicit operator bool() const { return handle != nullptr; }
  void signal() const {
    if (handle)
      SetEvent(handle);
  }
};

struct AudioFormatInfo {
  int sampleRate = 0;
  int channels = 0;
  PcmEncoding encoding = PcmEncoding::Unsupported;
};

inline AudioFormatInfo inspectWaveFormat(const WAVEFORMATEX *wf) {
  AudioFormatInfo info;
  if (!wf || wf->nChannels == 0 || wf->nSamplesPerSec == 0)
    return info;
  info.sampleRate = static_cast<int>(wf->nSamplesPerSec);
  info.channels = static_cast<int>(wf->nChannels);
  if (wf->wFormatTag == WAVE_FORMAT_IEEE_FLOAT && wf->wBitsPerSample == 32) {
    info.encoding = PcmEncoding::Float32;
    return info;
  }
  if (wf->wFormatTag == WAVE_FORMAT_PCM) {
    if (wf->wBitsPerSample == 16)
      info.encoding = PcmEncoding::Int16;
    else if (wf->wBitsPerSample == 24)
      info.encoding = PcmEncoding::Int24;
    else if (wf->wBitsPerSample == 32)
      info.encoding = PcmEncoding::Int32;
    return info;
  }
  if (wf->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
      wf->cbSize >= sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX)) {
    const auto *ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE *>(wf);
    if (IsEqualGUID(ext->SubFormat, kSubformatIeeeFloat) && wf->wBitsPerSample == 32) {
      info.encoding = PcmEncoding::Float32;
    } else if (IsEqualGUID(ext->SubFormat, kSubformatPcm)) {
      if (wf->wBitsPerSample == 16)
        info.encoding = PcmEncoding::Int16;
      else if (wf->wBitsPerSample == 24)
        info.encoding = PcmEncoding::Int24;
      else if (wf->wBitsPerSample == 32)
        info.encoding = PcmEncoding::Int32;
    }
  }
  return info;
}

inline float readPcmSample(const uint8_t *frame, int channel, PcmEncoding encoding) {
  switch (encoding) {
  case PcmEncoding::Float32: {
    float v = 0.0f;
    std::memcpy(&v, frame + channel * 4, 4);
    return std::clamp(v, -1.0f, 1.0f);
  }
  case PcmEncoding::Int16: {
    int16_t v = 0;
    std::memcpy(&v, frame + channel * 2, 2);
    return static_cast<float>(v) / 32768.0f;
  }
  case PcmEncoding::Int24: {
    const uint8_t *p = frame + channel * 3;
    int32_t v = static_cast<int32_t>(p[0] | (p[1] << 8) | (p[2] << 16));
    if (v & 0x800000)
      v |= ~0xFFFFFF;
    return static_cast<float>(v) / 8388608.0f;
  }
  case PcmEncoding::Int32: {
    int32_t v = 0;
    std::memcpy(&v, frame + channel * 4, 4);
    return static_cast<float>(static_cast<double>(v) / 2147483648.0);
  }
  default:
    return 0.0f;
  }
}

inline int bytesPerSample(PcmEncoding encoding) {
  switch (encoding) {
  case PcmEncoding::Float32:
  case PcmEncoding::Int32:
    return 4;
  case PcmEncoding::Int24:
    return 3;
  case PcmEncoding::Int16:
    return 2;
  default:
    return 0;
  }
}

/// Convert interleaved PCM frames at an arbitrary sample rate/channel count to
/// 16 kHz mono float32 in [-1, 1] using linear interpolation and box-average
/// downsampling.
struct ResampleState {
  double phase = 0.0;
  std::vector<float> tail;
};

inline void resampleTo16kMono(const void *rawBytes, size_t frameCount,
                              const AudioFormatInfo &fmt,
                              std::vector<float> &out, ResampleState &state,
                              std::vector<float> *monoScratch = nullptr) {
  if (!rawBytes || frameCount == 0 || fmt.sampleRate <= 0 || fmt.channels <= 0)
    return;
  const int bps = bytesPerSample(fmt.encoding);
  if (bps == 0)
    return;
  const int stride = bps * fmt.channels;
  const auto *bytes = static_cast<const uint8_t *>(rawBytes);

  std::vector<float> localMono;
  std::vector<float> &mono = monoScratch ? *monoScratch : localMono;
  mono.resize(frameCount);
  const float invChannels = 1.0f / static_cast<float>(fmt.channels);
  for (size_t i = 0; i < frameCount; ++i) {
    const uint8_t *frame = bytes + i * stride;
    float sum = 0.0f;
    for (int ch = 0; ch < fmt.channels; ++ch)
      sum += readPcmSample(frame, ch, fmt.encoding);
    mono[i] = sum * invChannels;
  }

  auto saveTail = [&](size_t keep) {
    if (frameCount >= keep) {
      state.tail.assign(mono.end() - static_cast<ptrdiff_t>(keep), mono.end());
    } else {
      state.tail.insert(state.tail.end(), mono.begin(), mono.end());
      if (state.tail.size() > keep) {
        state.tail.erase(state.tail.begin(),
                         state.tail.end() - static_cast<ptrdiff_t>(keep));
      }
    }
  };

  if (fmt.sampleRate == kTargetSampleRate) {
    out.insert(out.end(), mono.begin(), mono.end());
    saveTail(2);
    state.phase = 0.0;
    return;
  }

  constexpr double kEps = 1e-9;
  const double step = static_cast<double>(fmt.sampleRate) / static_cast<double>(kTargetSampleRate);
  double pos = state.phase;
  auto sampleAt = [&](int idx) -> float {
    if (idx < 0) {
      if (state.tail.empty())
        return mono[0];
      const int tailIdx = static_cast<int>(state.tail.size()) + idx;
      return tailIdx >= 0 ? state.tail[static_cast<size_t>(tailIdx)] : state.tail.front();
    }
    if (static_cast<size_t>(idx) >= frameCount)
      return mono.back();
    return mono[static_cast<size_t>(idx)];
  };

  if (step > 1.5) {
    while (pos + step <= static_cast<double>(frameCount) + kEps) {
      const double endPos = std::min(pos + step, static_cast<double>(frameCount));
      const int startIdx = static_cast<int>(std::floor(pos));
      const int endIdx = static_cast<int>(std::floor(endPos));
      double acc = 0.0;
      double weightSum = 0.0;
      for (int j = startIdx; j <= endIdx; ++j) {
        const double segStart = std::max(pos, static_cast<double>(j));
        const double segEnd = std::min(endPos, static_cast<double>(j + 1));
        const double w = segEnd - segStart;
        if (w > 0.0) {
          acc += static_cast<double>(sampleAt(j)) * w;
          weightSum += w;
        }
      }
      out.push_back(weightSum > 0.0 ? static_cast<float>(acc / weightSum) : sampleAt(startIdx));
      pos += step;
    }
  } else {
    while (pos < static_cast<double>(frameCount) - 1.0 + kEps) {
      const int idx = static_cast<int>(std::floor(pos));
      const double frac = pos - static_cast<double>(idx);
      const float a = sampleAt(idx);
      const float b = sampleAt(idx + 1);
      out.push_back(static_cast<float>(a + (b - a) * frac));
      pos += step;
    }
  }
  const double nextPhase = pos - static_cast<double>(frameCount);
  state.phase = std::abs(nextPhase) <= kEps ? 0.0 : nextPhase;
  const size_t keep = std::max<size_t>(2, static_cast<size_t>(std::ceil(step)) + 2);
  saveTail(keep);
}

inline void resampleTo16kMono(const void *rawBytes, size_t frameCount,
                               const AudioFormatInfo &fmt,
                               std::vector<float> &out, double &phase) {
  ResampleState state{phase, {}};
  resampleTo16kMono(rawBytes, frameCount, fmt, out, state, nullptr);
  phase = state.phase < 0.0 ? 0.0 : state.phase;
}

/// Compute 16 perceptual-spaced frequency bar energies in [0, 1] and overall
/// dB-mapped loudness in [0, 1] from a trailing window of 16 kHz mono samples.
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

  // Perceptual center frequencies across speech spectrum (110 Hz .. 6800 Hz).
  static constexpr std::array<float, kSpectrumBands> kBandFreqs = {
      110.f, 160.f, 220.f, 300.f, 400.f, 540.f, 720.f, 950.f,
      1250.f, 1650.f, 2150.f, 2800.f, 3600.f, 4600.f, 5700.f, 6800.f};
  constexpr float kTwoPi = 6.28318530718f;
  constexpr float kPi = 3.14159265359f;

  // Precompute Hann window (for the steady-state 512-sample window) and
  // Goertzel resonator / bell constants once instead of 8,192 cos() per packet.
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

  // Apply the Hann window once into a stack buffer, then run the 16 Goertzel filters.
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
  std::atomic<bool> startSucceeded{false};
  std::atomic<bool> stopRequested{false};
  std::atomic<ULONGLONG> suppressUntilTick{0};
  // The broker can signal cancellation while the ASR worker is starting
  // or joining the capture thread. Keep the event alive across sessions.
  SharedEvent stopEvent;

  mutable std::mutex mutex;
  std::vector<float> pendingSamples;
  std::vector<float> visWindow;
  std::array<float, kSpectrumBands> smoothedLevels{};
  float smoothedRms = 0.0f;
  std::wstring lastError;
  std::wstring runtimeError;

  static std::wstring formatAudioError(HRESULT hr, bool japaneseUi) {
    if (hr == HRESULT_FROM_WIN32(ERROR_NOT_FOUND) || hr == AUDCLNT_E_DEVICE_INVALIDATED) {
      return japaneseUi ? L"マイクが見つかりません" : L"未检测到可用的麦克风";
    }
    if (hr == E_ACCESSDENIED) {
      return japaneseUi ? L"マイクへのアクセスが拒否されました" : L"没有麦克风访问权限";
    }
    return japaneseUi ? L"マイクの初期化に失敗しました" : L"麦克风启动失败";
  }

  static std::wstring formatRuntimeAudioError(HRESULT hr, bool japaneseUi) {
    if (hr == AUDCLNT_E_DEVICE_INVALIDATED) {
      return japaneseUi ? L"マイクが切断されたか、使用できなくなりました"
                        : L"麦克风已断开或不可用";
    }
    return japaneseUi ? L"マイクの録音が中断されました" : L"麦克风录音异常中断";
  }

  void setRuntimeError(HRESULT hr, bool japaneseUi) {
    std::lock_guard<std::mutex> lock(mutex);
    runtimeError = formatRuntimeAudioError(hr, japaneseUi);
  }

  void pushAudio(const std::vector<float> &chunk) {
    if (chunk.empty())
      return;
    if (GetTickCount64() < suppressUntilTick.load(std::memory_order_acquire)) {
      decayLevels();
      return;
    }
    constexpr size_t kVisWindow = 512;
    if (chunk.size() >= kVisWindow) {
      visWindow.assign(chunk.end() - static_cast<ptrdiff_t>(kVisWindow), chunk.end());
    } else {
      visWindow.insert(visWindow.end(), chunk.begin(), chunk.end());
      if (visWindow.size() > kVisWindow) {
        visWindow.erase(visWindow.begin(),
                        visWindow.begin() + static_cast<ptrdiff_t>(visWindow.size() - kVisWindow));
      }
    }
    std::array<float, kSpectrumBands> instant{};
    const float instantRms = computeSpectrumBands(visWindow.data(), visWindow.size(), instant);
    std::lock_guard<std::mutex> lock(mutex);
    pendingSamples.insert(pendingSamples.end(), chunk.begin(), chunk.end());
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

  void captureLoop(bool japaneseUi, std::shared_ptr<SharedEvent> ready) {
    struct ReadyGuard {
      std::shared_ptr<SharedEvent> event;
      ~ReadyGuard() {
        if (event)
          event->signal();
      }
    } readyOnExit{std::move(ready)};

    struct ComScope {
      HRESULT hr = E_FAIL;
      ComScope() { hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED); }
      ~ComScope() {
        if (SUCCEEDED(hr))
          CoUninitialize();
      }
    } com;

    Ptr<IMMDeviceEnumerator> enumerator;
    HRESULT hr = CoCreateInstance(kClsidMMDeviceEnumerator, nullptr, CLSCTX_ALL,
                                  kIidIMMDeviceEnumerator,
                                  reinterpret_cast<void **>(enumerator.out()));
    if (FAILED(hr)) {
      std::lock_guard<std::mutex> lock(mutex);
      lastError = formatAudioError(hr, japaneseUi);
      return;
    }

    Ptr<IMMDevice> device;
    hr = enumerator->GetDefaultAudioEndpoint(eCapture, eConsole, device.out());
    if (FAILED(hr))
      hr = enumerator->GetDefaultAudioEndpoint(eCapture, eCommunications, device.out());
    if (FAILED(hr)) {
      std::lock_guard<std::mutex> lock(mutex);
      lastError = formatAudioError(hr, japaneseUi);
      return;
    }

    Ptr<IAudioClient> client;
    hr = device->Activate(kIidIAudioClient, CLSCTX_ALL, nullptr,
                          reinterpret_cast<void **>(client.out()));
    if (FAILED(hr)) {
      std::lock_guard<std::mutex> lock(mutex);
      lastError = formatAudioError(hr, japaneseUi);
      return;
    }

    WAVEFORMATEX *mixFormat = nullptr;
    hr = client->GetMixFormat(&mixFormat);
    if (FAILED(hr) || !mixFormat) {
      std::lock_guard<std::mutex> lock(mutex);
      lastError = formatAudioError(hr, japaneseUi);
      return;
    }
    struct WaveFree {
      WAVEFORMATEX *p;
      ~WaveFree() {
        if (p)
          CoTaskMemFree(p);
      }
    } waveGuard{mixFormat};

    const AudioFormatInfo fmt = inspectWaveFormat(mixFormat);
    if (fmt.encoding == PcmEncoding::Unsupported) {
      std::lock_guard<std::mutex> lock(mutex);
      lastError = japaneseUi ? L"非対応のマイク音声形式です" : L"不支持当前麦克风音频格式";
      return;
    }

    constexpr REFERENCE_TIME kBufferDuration = 1000000; // 100 ms in 100ns units
    bool eventDriven = true;
    hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                            kBufferDuration, 0, mixFormat, nullptr);
    if (FAILED(hr)) {
      eventDriven = false;
      hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, kBufferDuration, 0, mixFormat, nullptr);
    }
    if (FAILED(hr)) {
      std::lock_guard<std::mutex> lock(mutex);
      lastError = formatAudioError(hr, japaneseUi);
      return;
    }

    HANDLE sampleEvent = nullptr;
    if (eventDriven) {
      sampleEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
      if (!sampleEvent || FAILED(client->SetEventHandle(sampleEvent))) {
        if (sampleEvent) {
          CloseHandle(sampleEvent);
          sampleEvent = nullptr;
        }
        eventDriven = false;
      }
    }
    struct EventGuard {
      HANDLE h;
      ~EventGuard() {
        if (h)
          CloseHandle(h);
      }
    } sampleEventGuard{sampleEvent};

    Ptr<IAudioCaptureClient> capture;
    hr = client->GetService(kIidIAudioCaptureClient, reinterpret_cast<void **>(capture.out()));
    if (FAILED(hr)) {
      std::lock_guard<std::mutex> lock(mutex);
      lastError = formatAudioError(hr, japaneseUi);
      return;
    }

    if (stopRequested.load(std::memory_order_acquire))
      return;

    hr = client->Start();
    if (FAILED(hr)) {
      std::lock_guard<std::mutex> lock(mutex);
      lastError = formatAudioError(hr, japaneseUi);
      return;
    }

    active.store(true, std::memory_order_release);
    startSucceeded.store(true, std::memory_order_release);
    if (readyOnExit.event) {
      readyOnExit.event->signal();
      readyOnExit.event.reset();
    }

    ResampleState resampleState{};
    std::vector<float> chunk, monoScratch;
    chunk.reserve(1024);
    monoScratch.reserve(2048);

    while (!stopRequested.load(std::memory_order_acquire)) {
      if (eventDriven && sampleEvent) {
        HANDLE handles[2] = {stopEvent.handle, sampleEvent};
        DWORD wait = WaitForMultipleObjects(2, handles, FALSE, 50);
        if (wait == WAIT_OBJECT_0)
          break;
      } else {
        if (WaitForSingleObject(stopEvent.handle, 15) == WAIT_OBJECT_0)
          break;
      }

      UINT32 packetFrames = 0;
      bool hadData = false;
      bool deviceFailed = false;
      for (;;) {
        hr = capture->GetNextPacketSize(&packetFrames);
        if (FAILED(hr)) {
          setRuntimeError(hr, japaneseUi);
          deviceFailed = true;
          break;
        }
        if (packetFrames == 0)
          break;
        BYTE *data = nullptr;
        UINT32 numFrames = 0;
        DWORD flags = 0;
        hr = capture->GetBuffer(&data, &numFrames, &flags, nullptr, nullptr);
        if (FAILED(hr)) {
          setRuntimeError(hr, japaneseUi);
          deviceFailed = true;
          break;
        }
        chunk.clear();
        if (flags & AUDCLNT_BUFFERFLAGS_SILENT) {
          const size_t outCount = static_cast<size_t>(
              (static_cast<double>(numFrames) * kTargetSampleRate) / fmt.sampleRate);
          chunk.assign(outCount, 0.0f);
          resampleState = {};
        } else if (data && numFrames > 0) {
          resampleTo16kMono(data, numFrames, fmt, chunk, resampleState, &monoScratch);
        }
        capture->ReleaseBuffer(numFrames);
        if (!chunk.empty()) {
          pushAudio(chunk);
          hadData = true;
        }
      }
      if (deviceFailed)
        break;
      if (!hadData)
        decayLevels();
    }

    client->Stop();
    active.store(false, std::memory_order_release);
  }

public:
  VoiceAudioCapture() = default;
  VoiceAudioCapture(const VoiceAudioCapture &) = delete;
  VoiceAudioCapture &operator=(const VoiceAudioCapture &) = delete;
  ~VoiceAudioCapture() { stop(); }

  bool start(bool japaneseUi, std::wstring &errorOut,
             const std::atomic<uint64_t> *requested = nullptr, uint64_t token = 0) {
    stop();
    {
      std::lock_guard<std::mutex> lock(mutex);
      pendingSamples.clear();
      visWindow.clear();
      smoothedLevels.fill(0.0f);
      smoothedRms = 0.0f;
      lastError.clear();
      runtimeError.clear();
    }
    startSucceeded.store(false, std::memory_order_release);
    suppressUntilTick.store(0, std::memory_order_release);
    auto ready = std::make_shared<SharedEvent>();
    if (!stopEvent || !*ready) {
      errorOut = japaneseUi ? L"録音スレッドの作成に失敗しました" : L"无法创建录音事件";
      return false;
    }
    ResetEvent(stopEvent.handle);
    stopRequested.store(false);
    // Recheck after resetting the event, so an early key release cannot
    // be lost even when the worker was busy finishing a previous session.
    if (requested && requested->load() != token)
      return false;
    worker = std::thread([this, japaneseUi, ready]() {
      captureLoop(japaneseUi, ready);
    });
    const DWORD waitRes = WaitForSingleObject(ready->handle, 4000);
    ready.reset();
    if (waitRes != WAIT_OBJECT_0 || !startSucceeded.load(std::memory_order_acquire)) {
      {
        std::lock_guard<std::mutex> lock(mutex);
        errorOut = lastError;
      }
      if (errorOut.empty())
        errorOut = japaneseUi ? L"マイクの開始に失敗しました" : L"麦克风启动失败";
      stop();
      return false;
    }
    return true;
  }

  void requestStop() {
    stopRequested.store(true);
    stopEvent.signal();
  }

  void stop() {
    requestStop();
    if (worker.joinable())
      worker.join();
    active.store(false, std::memory_order_release);
  }

  bool running() const { return active.load(std::memory_order_acquire); }

  bool takeRuntimeError(std::wstring &out) {
    std::lock_guard<std::mutex> lock(mutex);
    if (runtimeError.empty())
      return false;
    out = std::move(runtimeError);
    runtimeError.clear();
    return true;
  }

  void suppressForMs(DWORD ms) {
    suppressUntilTick.store(GetTickCount64() + static_cast<ULONGLONG>(ms),
                            std::memory_order_release);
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

} // namespace voice
