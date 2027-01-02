#pragma once
#include "settings.hpp"
#include <QString>
#include <filesystem>
#include <string>

class QApplication;
class QProcess;

namespace finput::platform {

/// Default settings JSON path for the active platform.
std::filesystem::path defaultSettingsFile(const QString &appDir);

/// Persist settings to disk (syncing with any native platform profile store).
bool saveSettingsFile(const std::filesystem::path &path, const Settings &settings,
                      std::string *error);

/// Input shortcut capabilities for the current platform backend.
bool supportsSwitchNone();
void onSwitchShortcutChanged(Settings &settings);

/// Start a learned-word query or deletion for the active input profile.
void startLearnedWordCommand(QProcess &process, const std::filesystem::path &config,
                             const QString &language, const QString &request);

/// Run the fullscreen immersive editor (--immersive).
int runImmersiveMode(QApplication &app, std::filesystem::path configPath,
                     int commitFd, const QString &renderOut,
                     quint32 foreground = 0, quint32 focus = 0);

} // namespace finput::platform
