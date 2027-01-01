#pragma once
#include <algorithm>
#include <cstdint>

namespace finput::voice {

/// Shared visual & animation specification for the floating voice capsule overlay.
/// Consumed by both Linux (Qt/LayerShellQt) and Windows (Direct2D) overlay windows.
struct OverlaySpec {
  static constexpr int kAnimIntervalMs = 16;
  static constexpr float kMarginDip = 14.0f;
  static constexpr float kPillHeightDip = 46.0f;
  static constexpr float kTopEdgeOffsetDip = 22.0f;
  static constexpr float kBottomEdgeOffsetDip = 26.0f;
  static constexpr float kFadeInMs = 140.0f;
  static constexpr float kFadeOutMs = 170.0f;
  static constexpr uint64_t kReadyBurstMs = 380;
  static constexpr int kDefaultPreviewMs = 950;
  static constexpr int kDefaultNoticeMs = 2400;
  static constexpr float kMinBarHDip = 4.0f;
  static constexpr float kMaxBarHDip = 28.0f;

  static float easeOutCubic(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    const float inv = 1.0f - t;
    return 1.0f - inv * inv * inv;
  }
};

} // namespace finput::voice
