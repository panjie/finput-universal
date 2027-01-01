#pragma once
#include <cstdlib>
#include <string_view>

namespace finput {
inline bool gnomeWayland() {
  const auto *desktop = std::getenv("XDG_CURRENT_DESKTOP");
  const auto *session = std::getenv("XDG_SESSION_TYPE");
  const bool wayland = session && *session
                           ? std::string_view(session) == "wayland"
                           : std::getenv("WAYLAND_DISPLAY") != nullptr;
  if (!desktop || !wayland)
    return false;
  std::string_view names(desktop);
  while (!names.empty()) {
    auto end = names.find(':');
    if (names.substr(0, end) == "GNOME")
      return true;
    if (end == names.npos)
      break;
    names.remove_prefix(end + 1);
  }
  return false;
}
} // namespace finput
