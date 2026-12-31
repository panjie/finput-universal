using System;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Windows.Forms;

internal static class UninstallLauncher
{
    [STAThread]
    static int Main()
    {
        try {
            string directory = AppDomain.CurrentDomain.BaseDirectory;
            string script = Path.Combine(directory, "Uninstall.ps1");
            if (!File.Exists(script)) throw new FileNotFoundException(script);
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
            string message = CultureInfo.CurrentUICulture.TwoLetterISOLanguageName == "ja"
                ? "アンインストーラーを起動できませんでした。" : "无法启动卸载程序。";
            MessageBox.Show(message + "\n\n" + e.Message, "Finput", MessageBoxButtons.OK, MessageBoxIcon.Error);
            return 1;
        }
    }
}
