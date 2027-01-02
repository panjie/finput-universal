using System;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;

internal static class UninstallLauncher
{
    [DllImport("user32.dll")]
    static extern bool AllowSetForegroundWindow(uint processId);

    [DllImport("user32.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
    static extern int MessageBoxW(IntPtr owner, string text, string caption, uint type);

    static bool TryShowQtError(string directory, string message)
    {
        string messageFile = null;
        try {
            string qt = Path.Combine(directory, "qt-ui", "finput-settings.exe");
            messageFile = Path.GetTempFileName();
            File.WriteAllText(messageFile, message, new UTF8Encoding(false));
            using (var dialog = Process.Start(new ProcessStartInfo(qt,
                "--maintenance-error --maintenance-message \"" + messageFile + "\"") {
                WorkingDirectory = Path.GetDirectoryName(qt),
                UseShellExecute = false
            })) {
                if (dialog == null) return false;
                AllowSetForegroundWindow((uint)dialog.Id);
                dialog.WaitForExit();
                return dialog.ExitCode == 0;
            }
        } catch (Exception) {
            return false;
        } finally {
            if (messageFile != null) {
                try { File.Delete(messageFile); }
                catch (IOException) { }
                catch (UnauthorizedAccessException) { }
            }
        }
    }

    [STAThread]
    static int Main()
    {
        string directory = AppDomain.CurrentDomain.BaseDirectory;
        bool japanese = CultureInfo.CurrentUICulture.TwoLetterISOLanguageName == "ja";
        try {
            string script = Path.Combine(directory, "Uninstall.ps1");
            if (!File.Exists(script)) {
                string missing = japanese
                    ? "アンインストールスクリプトが見つかりません。" : "找不到卸载脚本。";
                throw new FileNotFoundException(missing + "\n" + script);
            }
            string shell = Path.Combine(Environment.SystemDirectory, @"WindowsPowerShell\v1.0\powershell.exe");
            using (var launcher = Process.GetCurrentProcess())
            using (Process.Start(new ProcessStartInfo(shell,
                "-NoProfile -STA -ExecutionPolicy Bypass -File \"" + script + "\" -LauncherId " + launcher.Id) {
                WorkingDirectory = directory,
                UseShellExecute = false,
                CreateNoWindow = true
            })) { }
            return 0;
        } catch (Exception e) {
            string message = japanese
                ? "アンインストーラーを起動できませんでした。" : "无法启动卸载程序。";
            message += "\n\n" + e.Message;
            // A damaged installation may be unable to start Qt.
            if (!TryShowQtError(directory, message))
                MessageBoxW(IntPtr.Zero, message, "Finput", 0x10);
            return 1;
        }
    }
}
