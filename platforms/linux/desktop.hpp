#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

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
inline bool gnomeShellPanel() {
  const auto *mode = std::getenv("FINPUT_GNOME_PANEL");
  return gnomeWayland() && mode && std::string_view(mode) == "shell";
}
// Mutter has no layer-shell. An XWayland tool window can use the same
// non-focusable popup as an X11 desktop.
inline bool gnomeXwaylandPopup() {
  const auto *display = std::getenv("DISPLAY");
  const auto *platform = std::getenv("QT_QPA_PLATFORM");
  return gnomeWayland() && display && *display &&
         (!platform || !*platform || std::string_view(platform) == "xcb");
}
// Whether an X server accepts connections on $DISPLAY. Only local displays
// are probed; a remote name counts as reachable.
inline bool xDisplayReachable() {
  const auto *display = std::getenv("DISPLAY");
  if (!display || !*display)
    return false;
  const std::string_view name(display);
  const auto colon = name.rfind(':');
  if (colon == std::string_view::npos)
    return true;
  const auto host = name.substr(0, colon);
  if (!host.empty() && host != "unix")
    return true;
  auto number = name.substr(colon + 1);
  if (const auto dot = number.find('.'); dot != std::string_view::npos)
    number = number.substr(0, dot);
  if (number.empty() || number.size() > 9 ||
      !std::all_of(number.begin(), number.end(),
                   [](char c) { return c >= '0' && c <= '9'; }))
    return false;
  const std::string path = "/tmp/.X11-unix/X" + std::string(number);
  // X servers listen on the abstract socket and on a filesystem socket. The
  // probe never waits for a full backlog.
  for (const bool abstract : {true, false}) {
    const int fd = ::socket(
        AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0)
      return true; // Cannot tell; leave the choice to Qt.
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    const size_t offset = abstract ? 1 : 0;
    std::memcpy(address.sun_path + offset, path.c_str(), path.size());
    const bool connected =
        ::connect(fd, reinterpret_cast<sockaddr *>(&address),
                  socklen_t(offsetof(sockaddr_un, sun_path) + offset +
                            path.size() + (abstract ? 0 : 1))) == 0;
    ::close(fd);
    if (connected)
      return true;
  }
  return false;
}
} // namespace finput
