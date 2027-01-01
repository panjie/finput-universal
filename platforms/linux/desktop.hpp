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
// Mutter has no layer-shell. An XWayland tool window can use the same
// non-focusable popup as an X11 desktop.
inline bool gnomeXwaylandPopup() {
  const auto *display = std::getenv("DISPLAY");
  const auto *platform = std::getenv("QT_QPA_PLATFORM");
  return gnomeWayland() && display && *display &&
         (!platform || !*platform || std::string_view(platform) == "xcb");
}
} // namespace finput
