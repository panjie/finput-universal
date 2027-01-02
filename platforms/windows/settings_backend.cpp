#include "PlatformBackend.hpp"
#include "ImmersiveWindow.hpp"
#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QScreen>
#include <QTemporaryDir>
#include <QTimer>
#include <QWindow>
#include <qt_windows.h>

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

void onSwitchShortcutChanged(Settings &settings) {
  settings.customHotkey = settings.switchShortcut == "Ctrl+;" ? "Ctrl+;" : "";
}

void startLearnedWordCommand(QProcess &process, const std::filesystem::path &config,
                             const QString &language, const QString &request) {
  process.start(windowsHelper(), {"--manage-words", QString::fromStdWString(config.parent_path().wstring()),
                                  language, request});
}

int runImmersiveMode(QApplication &app, std::filesystem::path config, int,
                     const QString &renderOut, quint32 foreground, quint32 focus) {
  ImmersiveWindow editor(std::move(config));
  editor.setWindowsTarget(foreground, focus);
  QObject::connect(&editor, &ImmersiveWindow::dispatched, &app, &QApplication::quit);
  if (!renderOut.isEmpty()) {
    editor.resize(1280, 960);
    editor.show();
    int result = 0;
    QTimer::singleShot(180, &editor, [&] {
      result = editor.grab().save(renderOut) ? 0 : 1;
      app.quit();
    });
    app.exec();
    return result;
  }
  HANDLE activation = CreateEventW(nullptr, FALSE, FALSE, L"Local\\Finput.QtImmersive");
  if (activation && GetLastError() == ERROR_ALREADY_EXISTS) {
    AllowSetForegroundWindow(ASFW_ANY);
    SetEvent(activation);
    CloseHandle(activation);
    return 0;
  }
  const auto target = reinterpret_cast<HWND>(static_cast<ULONG_PTR>(foreground));
  editor.winId();
  MONITORINFOEXW info{};
  info.cbSize = sizeof(info);
  if (target && GetMonitorInfoW(MonitorFromWindow(target, MONITOR_DEFAULTTONEAREST), &info)) {
    const auto device = QString::fromWCharArray(info.szDevice);
    for (auto *screen : app.screens()) {
      if (device.endsWith(screen->name(), Qt::CaseInsensitive)) {
        editor.windowHandle()->setScreen(screen);
        break;
      }
    }
  }
  editor.showFullScreen();
  const auto hwnd = reinterpret_cast<HWND>(editor.winId());
  SetPropW(hwnd, L"Finput.ImmersiveEditor", reinterpret_cast<HANDLE>(1));
  auto activateEditor = [&] {
    editor.raise();
    if (GetForegroundWindow() != hwnd && !SetForegroundWindow(hwnd)) {
      const DWORD foregroundThread = GetWindowThreadProcessId(GetForegroundWindow(), nullptr);
      const DWORD thread = GetCurrentThreadId();
      const bool attached = foregroundThread && foregroundThread != thread &&
                            AttachThreadInput(thread, foregroundThread, TRUE);
      BringWindowToTop(hwnd);
      SetForegroundWindow(hwnd);
      if (attached) AttachThreadInput(thread, foregroundThread, FALSE);
    }
    editor.activateWindow();
  };
  QTimer activate;
  if (activation) {
    QObject::connect(&activate, &QTimer::timeout, &editor, [&] {
      if (editor.isVisible() && WaitForSingleObject(activation, 0) == WAIT_OBJECT_0)
        activateEditor();
    });
    activate.start(150);
  }
  QTimer::singleShot(0, &editor, activateEditor);
  const int result = app.exec();
  RemovePropW(hwnd, L"Finput.ImmersiveEditor");
  if (activation) CloseHandle(activation);
  return result;
}

} // namespace finput::platform
