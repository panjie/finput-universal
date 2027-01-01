#include "PlatformBackend.hpp"
#include "ImmersiveWindow.hpp"
#include <QApplication>
#include <QPixmap>
#include <QTimer>
#include <QWindow>

namespace finput::platform {

std::filesystem::path defaultSettingsFile(const QString &) {
  return defaultSettingsPath();
}

bool saveSettingsFile(const std::filesystem::path &path, const Settings &settings,
                      std::string *error) {
  return saveSettings(path, settings, error);
}

bool supportsSwitchNone() { return true; }
bool supportsEnglishShortcutSelection() { return true; }
void onSwitchShortcutChanged(Settings &) {}

bool usesNativeUpdater() { return false; }
void openNativeUpdater() {}

bool usesNativeVoiceManager() { return false; }
void openNativeVoiceManager() {}

bool usesNativeWordsManager() { return false; }
void openNativeWordsManager() {}

int runImmersiveMode(QApplication &app, std::filesystem::path configPath,
                     int commitFd, const QString &renderOut) {
  ImmersiveWindow imm(std::move(configPath), commitFd);
  QObject::connect(&imm, &ImmersiveWindow::dispatched, &app, &QApplication::quit);
  if (!renderOut.isEmpty()) {
    imm.resize(1280, 960);
    imm.show();
    QTimer::singleShot(120, &imm, [&imm, &app, renderOut]() {
      QPixmap shot = imm.grab();
      shot.save(renderOut);
      app.quit();
    });
  } else if (app.platformName().startsWith("wayland") && app.screens().size() > 1) {
    // Let the compositor place the editor on the focused output before
    // requesting fullscreen. An unmapped Qt window can target the primary.
    imm.show();
    QObject::connect(imm.windowHandle(), &QWindow::activeChanged, &imm, [&imm] {
      if (imm.windowHandle()->isActive() && !imm.isFullScreen())
        QTimer::singleShot(60, &imm, [&imm] {
          if (imm.isVisible() && imm.isActiveWindow())
            imm.showFullScreen();
        });
    });
  } else {
    imm.showFullScreen();
  }
  return app.exec();
}

} // namespace finput::platform
