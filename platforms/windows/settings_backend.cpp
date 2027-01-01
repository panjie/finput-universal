#include "PlatformBackend.hpp"
#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QTemporaryDir>

namespace finput::platform {

namespace {

QString windowsHelper() {
  return QDir(QCoreApplication::applicationDirPath())
      .absoluteFilePath(QStringLiteral("../Finput.Settings.exe"));
}

} // namespace

std::filesystem::path defaultSettingsFile(const QString &appDir) {
  return QFileInfo(appDir).filesystemFilePath().parent_path() / "profile" /
         "finput_settings.json";
}

bool saveSettingsFile(const std::filesystem::path &path, const Settings &settings,
                      std::string *error) {
  const auto installed = std::filesystem::path(windowsHelper().toStdWString())
                             .lexically_normal()
                             .parent_path() /
                         "profile" / "finput_settings.json";
  if (path.lexically_normal() != installed)
    return saveSettings(path, settings, error);
  QTemporaryDir temp;
  if (!temp.isValid()) {
    if (error)
      *error = temp.errorString().toStdString();
    return false;
  }
  const auto patch = temp.filePath(QStringLiteral("preferences.json"));
  if (!saveSettings(std::filesystem::path(patch.toStdWString()), settings, error))
    return false;
  if (QProcess::execute(windowsHelper(), {QStringLiteral("--apply-qt"), patch}) == 0)
    return true;
  if (error)
    *error = "Finput.Settings.exe could not apply the Windows profile";
  return false;
}

bool supportsSwitchNone() { return false; }
bool supportsEnglishShortcutSelection() { return false; }

void onSwitchShortcutChanged(Settings &settings) {
  settings.customHotkey = settings.switchShortcut == "Ctrl+;" ? "Ctrl+;" : "";
}

bool usesNativeUpdater() { return true; }
void openNativeUpdater() {
  QProcess::startDetached(windowsHelper(), {QStringLiteral("--native")});
}

bool usesNativeVoiceManager() { return true; }
void openNativeVoiceManager() {
  QProcess::startDetached(windowsHelper(),
                          {QStringLiteral("--native"), QStringLiteral("Voice")});
}

bool usesNativeWordsManager() { return true; }
void openNativeWordsManager() {
  QProcess::startDetached(windowsHelper(),
                          {QStringLiteral("--native"), QStringLiteral("Words")});
}

int runImmersiveMode(QApplication &app, std::filesystem::path, int, const QString &) {
  return QProcess::startDetached(
             QDir(app.applicationDirPath())
                 .absoluteFilePath(QStringLiteral("../Finput.Settings.exe")),
             {QStringLiteral("--immersive")})
             ? 0
             : 1;
}

} // namespace finput::platform
