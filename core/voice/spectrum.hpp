#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace finput::voice {

inline constexpr int kTargetSampleRate = 16000;
inline constexpr size_t kSpectrumBands = 16;

/// Compute 16 perceptual-spaced frequency bar energies in [0, 1] and overall
/// dB-mapped loudness in [0, 1] from a trailing window of 16 kHz mono samples.
/// Shared by Linux (PipeWire) and Windows (WASAPI) voice capture backends.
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

} // namespace finput::voice
