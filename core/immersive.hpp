#pragma once
#include <cstddef>

namespace finput {
// The editor sends NUL-terminated UTF-8 then half-closes its socket. Only the original
// focused context may acknowledge dispatch to Fcitx.
inline constexpr std::size_t immersiveLimit = 512 * 1024;
inline constexpr char immersiveAck = '1';
}
