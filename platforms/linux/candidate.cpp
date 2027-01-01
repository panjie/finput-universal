#include "CandidateWindow.hpp"
#include "VoiceOverlayWindow.hpp"
#include "desktop.hpp"
#include <string_view>
int main(int argc, char **argv) {
  // The panel never accepts text input and must not create its own Fcitx
  // session.
  qputenv("QT_IM_MODULE", "compose");
  const bool voice = argc > 1 && std::string_view(argv[1]) == "--voice-overlay";
  // Use the existing non-focusable X11 overlay via XWayland on Mutter.
  if (voice && finput::gnomeWayland() && qEnvironmentVariableIsSet("DISPLAY") &&
      !qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
    qputenv("QT_QPA_PLATFORM", "xcb");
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
