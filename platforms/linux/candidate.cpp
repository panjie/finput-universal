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
  const std::string_view mode = argc > 1 ? argv[1] : "";
  const bool fallback = mode == "--voice-overlay-fallback";
  const bool voice = mode == "--voice-overlay" || fallback;
  const bool shell = !fallback && finput::gnomeShellPanel();
  const auto originalPlatform = qgetenv("QT_QPA_PLATFORM");
  if (shell) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
  } else if (finput::gnomeXwaylandPopup()) {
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
    std::unique_ptr<finput::ShellPanel> panel;
    if (shell) {
      panel = std::make_unique<finput::ShellPanel>();
      if (!panel->start(true)) {
        // A previous extension may still be loaded after an RPM upgrade.
        // No input has been read yet. Keep the original pipe and Qt backend.
        if (originalPlatform.isNull())
          qunsetenv("QT_QPA_PLATFORM");
        else
          qputenv("QT_QPA_PLATFORM", originalPlatform);
        execl("/proc/self/exe", argv[0], "--voice-overlay-fallback", nullptr);
        return 1;
      }
    }
    finput::VoiceOverlayWindow overlay(0, panel.get());
    return app.exec();
  }
  finput::Popup popup(0);
  return app.exec();
}
