#include "PlatformBackend.hpp"
#include "SettingsWindow.hpp"
#include "ThemePlugin.hpp"
#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QFileInfo>
#include <QPixmap>
#include <QTimer>
#include <QUrl>
#include <iostream>

int main(int argc, char **argv) {
  QApplication app(argc, argv);
  app.setApplicationName("finput-settings");
  app.setApplicationDisplayName("Finput · 设置");
  app.setApplicationVersion(
#ifdef FINPUT_VERSION
      QStringLiteral(FINPUT_VERSION)
#else
      QStringLiteral("0.1.0")
#endif
  );
  app.setDesktopFileName("finput-settings");

  QCommandLineParser parser;
  parser.setApplicationDescription("Finput Universal 设置窗口");
  parser.addHelpOption();
  parser.addVersionOption();
  QCommandLineOption configOpt("config", "Path to finput_settings.json", "path");
  QCommandLineOption pageOpt("page", "Initial page index (0-7)", "index");
  QCommandLineOption renderOpt("render", "Render window to PNG and exit", "file");
  QCommandLineOption immersiveOpt("immersive",
                                  "Launch fullscreen A4 immersive editor");
  QCommandLineOption commitFdOpt("commit-socket",
                                 "Socket for acknowledged immersive commits",
                                 "fd");
  QCommandLineOption installThemeOpt("install-theme",
                                     "Install a .finput-theme package and exit",
                                     "path");
  QCommandLineOption themeGestureOpt(
      "theme-gesture",
      "Cycle double-click option on active theme (left|right)", "side");
  parser.addOption(configOpt);
  parser.addOption(pageOpt);
  parser.addOption(renderOpt);
  parser.addOption(immersiveOpt);
  parser.addOption(commitFdOpt);
  parser.addOption(installThemeOpt);
  parser.addOption(themeGestureOpt);
  parser.addPositionalArgument(
      "theme", "Optional .finput-theme file(s) to import and enable",
      "[file...]");
  parser.process(app);

  auto path = finput::platform::defaultSettingsFile(app.applicationDirPath());
  if (parser.isSet(configOpt))
    path = QFileInfo(parser.value(configOpt)).filesystemFilePath();

  if (parser.isSet(installThemeOpt)) {
    std::string id, err;
    if (!finput::ui::installThemePackage(
            QFileInfo(parser.value(installThemeOpt)).filesystemFilePath(),
            finput::userThemesDir(path), &id, &err)) {
      std::cerr << err << '\n';
      return 1;
    }
    std::cout << id << '\n';
    return 0;
  }

  if (parser.isSet(themeGestureOpt)) {
    bool right = parser.value(themeGestureOpt).toLower() == "right";
    auto s = finput::loadSettings(path);
    finput::ui::ThemeRuntime rt;
    rt.sync(s, finput::userThemesDir(path), s.theme == "Dark");
    if (rt.applyDoubleClick(right, s))
      finput::saveSettings(path, s);
    return 0;
  }

  if (parser.isSet(immersiveOpt)) {
    const int fd = parser.isSet(commitFdOpt) ? parser.value(commitFdOpt).toInt() : -1;
    const QString outFile = parser.isSet(renderOpt) ? parser.value(renderOpt) : QString();
    return finput::platform::runImmersiveMode(app, std::move(path), fd, outFile);
  }

  finput::SettingsWindow win(std::move(path));
  const QStringList posArgs = parser.positionalArguments();
  bool importedFromArgs = false;
  for (const QString &arg : posArgs) {
    QString localPath = arg;
    if (arg.startsWith(QStringLiteral("file://"), Qt::CaseInsensitive)) {
      QUrl u(arg);
      if (u.isLocalFile())
        localPath = u.toLocalFile();
    }
    if (!localPath.isEmpty()) {
      win.importThemeFromFile(QFileInfo(localPath).absoluteFilePath());
      importedFromArgs = true;
    }
  }
  if (parser.isSet(pageOpt))
    win.selectPage(parser.value(pageOpt).toInt());
  else if (importedFromArgs)
    win.selectPage(1);

  win.show();
  if (parser.isSet(renderOpt)) {
    const QString outFile = parser.value(renderOpt);
    QTimer::singleShot(120, &win, [&win, &app, outFile]() {
      QPixmap shot = win.grab();
      shot.save(outFile);
      app.quit();
    });
  }
  return app.exec();
}
