#pragma once
#include "wire.hpp"
namespace finput {
enum class Placement : int32_t { Global, Relative, Unknown, Native };
struct Anchor {
  uint64_t serial;
  int32_t x, y, height;
  Placement placement;
  double scale;
};
enum class Action : int32_t {
  Ready,
  Select,
  Previous,
  Next,
  Paint,
  SegmentHit,
  MoveCaret
};
struct Feedback {
  uint64_t serial;
  Action action;
  int32_t index;
};
inline std::string popupPacket(Anchor a, const Result &r) {
  return std::string(reinterpret_cast<const char *>(&a), sizeof a) + encode(r);
}
} // namespace finput
