#pragma once
#include <cstdint>
#include <string_view>

namespace finput {
// Consume one Unicode scalar, replacing malformed input one byte at a time.
inline uint32_t nextCodePoint(std::string_view text, size_t &i) {
  const auto first = static_cast<uint8_t>(text[i]);
  uint32_t cp = first;
  size_t length = 1;
  if (first >= 0xc2 && first <= 0xdf) {
    cp = first & 0x1f;
    length = 2;
  } else if (first >= 0xe0 && first <= 0xef) {
    cp = first & 0x0f;
    length = 3;
  } else if (first >= 0xf0 && first <= 0xf4) {
    cp = first & 0x07;
    length = 4;
  } else if (first >= 0x80) {
    cp = 0xfffd;
  }
  if (length > text.size() - i) {
    cp = 0xfffd;
    length = 1;
  } else if (length > 1) {
    bool valid = true;
    for (size_t j = 1; j < length; ++j) {
      const auto next = static_cast<uint8_t>(text[i + j]);
      if ((next & 0xc0) != 0x80) {
        valid = false;
        break;
      }
      cp = (cp << 6) | (next & 0x3f);
    }
    const uint32_t minimum = length == 2 ? 0x80 : length == 3 ? 0x800 : 0x10000;
    if (!valid || cp < minimum || cp > 0x10ffff ||
        (cp >= 0xd800 && cp <= 0xdfff)) {
      cp = 0xfffd;
      length = 1;
    }
  }
  i += length;
  return cp;
}
} // namespace finput
