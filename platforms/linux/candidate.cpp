#include "CandidateWindow.hpp"
int main(int argc, char **argv) {
  // The panel never accepts text input and must not create its own Fcitx
  // session.
  qputenv("QT_IM_MODULE", "compose");
  QApplication app(argc, argv);
  app.setQuitOnLastWindowClosed(false);
  auto name = app.platformName();
  if (name != "xcb" && name != "offscreen"
#ifdef FINPUT_LAYER
      && !name.startsWith("wayland")
#endif
  )
    return 1;
  finput::Popup popup(0);
  return app.exec();
}
