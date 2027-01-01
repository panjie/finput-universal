#pragma once
#include "settings.hpp"
#include <QString>
#include <filesystem>
#include <string>

class QApplication;

namespace finput::platform {

/// Default settings JSON path for the active platform.
std::filesystem::path defaultSettingsFile(const QString &appDir);

/// Persist settings to disk (syncing with any native platform profile store).
bool saveSettingsFile(const std::filesystem::path &path, const Settings &settings,
                      std::string *error);

/// Input shortcut capabilities for the current platform backend.
bool supportsSwitchNone();
bool supportsEnglishShortcutSelection();
void onSwitchShortcutChanged(Settings &settings);

/// Whether update checking/installation is delegated to a native platform UI.
bool usesNativeUpdater();
void openNativeUpdater();

/// Whether voice model download/management is delegated to a native platform UI.
bool usesNativeVoiceManager();
void openNativeVoiceManager();

/// Whether learned user-word management is delegated to a native platform UI.
bool usesNativeWordsManager();
void openNativeWordsManager();

/// Run the fullscreen immersive editor (--immersive).
int runImmersiveMode(QApplication &app, std::filesystem::path configPath,
                     int commitFd, const QString &renderOut);

} // namespace finput::platform
