#include "CandidateWindow.hpp"
#include "VoiceOverlayWindow.hpp"
#include "desktop.hpp"
#include <string_view>
namespace {
bool empty(const char *value) { return !value || !*value; }
} // namespace
int main(int argc, char **argv) {
  // The panel never accepts text input and must not create its own Fcitx
  // session.
  qputenv("QT_IM_MODULE", "compose");
  const bool voice = argc > 1 && std::string_view(argv[1]) == "--voice-overlay";
  if (finput::gnomeXwaylandPopup()) {
    // Mutter offers no layer-shell fallback. Leave quietly on a display
    // without XWayland instead of letting Qt abort.
    if (!finput::xDisplayReachable())
      return 1;
    qputenv("QT_QPA_PLATFORM", "xcb");
  } else if (empty(getenv("QT_QPA_PLATFORM")) && !empty(getenv("DISPLAY")) &&
             !finput::xDisplayReachable()) {
    // Qt would select xcb and abort on the dead display.
#ifdef FINPUT_LAYER
    if (empty(getenv("WAYLAND_DISPLAY")))
      return 1;
    qputenv("QT_QPA_PLATFORM", "wayland");
#else
    return 1;
#endif
  }
  QApplication app(argc, argv);
  app.setQuitOnLastWindowClosed(false);
  auto name = app.platformName();
  if (name != "xcb" && name != "offscreen"
#ifdef FINPUT_LAYER
      && !name.startsWith("wayland")
#endif
  )
    return 1;
  if (voice) {
    finput::VoiceOverlayWindow overlay(0);
    return app.exec();
  }
  finput::Popup popup(0);
  return app.exec();
}
