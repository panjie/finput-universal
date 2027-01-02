#include "PlatformBackend.hpp"
#include "ImmersiveWindow.hpp"
#include <QApplication>
#include <QPixmap>
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>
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
void onSwitchShortcutChanged(Settings &) {}

void startLearnedWordCommand(QProcess &process, const std::filesystem::path &,
                             const QString &language, const QString &request) {
  auto cli = QDir(QCoreApplication::applicationDirPath()).filePath("finput-cli");
  if (!QFileInfo::exists(cli))
    cli = QStandardPaths::findExecutable("finput-cli");
  if (cli.isEmpty()) {
    const auto local = QDir::home().filePath(".local/bin/finput-cli");
    cli = QFileInfo::exists(local) ? local : QStringLiteral("finput-cli");
  }
  process.start(cli, {"--manage-words", language, request});
}

int runImmersiveMode(QApplication &app, std::filesystem::path configPath,
                     int commitFd, const QString &renderOut, quint32, quint32) {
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
