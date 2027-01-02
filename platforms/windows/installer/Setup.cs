using System;
using System.Diagnostics;
using System.IO;
using System.IO.Compression;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;

internal static class Setup
{
    [DllImport("user32.dll")]
    static extern bool AllowSetForegroundWindow(uint processId);

    [STAThread]
    static int Main(string[] args)
    {
        if (args.Length == 1 && args[0] == "--register-components") {
            try { InstallEngine.Register(); return 0; }
            catch (Exception error) {
                try {
                    File.WriteAllText(Path.Combine(Path.GetTempPath(), "finput-register-error.txt"),
                        error.Message, Encoding.UTF8);
                } catch (IOException) { }
                return 1;
            }
        }

        try {
            bool install = false;
            string destination = null;
            for (int i = 0; i < args.Length; ++i) {
                if (args[i] == "--install") install = true;
                else if (args[i] == "--dir" && i + 1 < args.Length) destination = args[++i];
                else if (args[i].StartsWith("--dir=", StringComparison.Ordinal)) destination = args[i].Substring(6);
                else throw new ArgumentException("Unknown argument: " + args[i]);
                if (destination != null && String.IsNullOrWhiteSpace(destination))
                    throw new ArgumentException("The installation directory is empty.");
            }
            destination = destination ?? InstallLocation.InitialDestination;
            if (!install)
                return ShowQt(destination);

            bool owner;
            using (var mutex = new Mutex(true, @"Local\Finput.Setup", out owner)) {
                if (!owner)
                    throw new InvalidOperationException(SetupText.System.Pick(
                        "Finput 正在安装或更新，请稍候。", "Finput のインストールまたは更新が進行中です。"));
                try {
                    using (var output = new StreamWriter(Console.OpenStandardOutput(), new UTF8Encoding(false)) { AutoFlush = true }) {
                        InstallEngine.Install(destination, (value, message) => output.WriteLine("{0}% {1}", value, message), SetupText.System);
                    }
                    return 0;
                } finally { mutex.ReleaseMutex(); }
            }
        } catch (Exception error) {
            using (var writer = new StreamWriter(Console.OpenStandardError(), new UTF8Encoding(false)) { AutoFlush = true })
                writer.WriteLine(error.GetBaseException().Message);
            return 1;
        }
    }

    static int ShowQt(string destination)
    {
        var assembly = Assembly.GetExecutingAssembly();
        string temporary = Path.Combine(Path.GetTempPath(), "FinputSetupQt-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(temporary);
        try {
            using (var archive = new ZipArchive(assembly.GetManifestResourceStream("payload.zip"), ZipArchiveMode.Read)) {
                // Extract the Qt application and its runtime from the embedded installation payload.
                foreach (var entry in archive.Entries) {
                    string name = entry.FullName.Replace('\\', '/');
                    if (!name.StartsWith("qt-ui/", StringComparison.Ordinal) ||
                        String.IsNullOrEmpty(entry.Name)) continue;
                    string path = Path.GetFullPath(Path.Combine(temporary, name));
                    if (!path.StartsWith(temporary + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase))
                        throw new InvalidDataException("Invalid installer UI path.");
                    Directory.CreateDirectory(Path.GetDirectoryName(path));
                    entry.ExtractToFile(path);
                }
            }
            string app = Path.Combine(temporary, "qt-ui", "finput-settings.exe");
            string arguments = "--setup-worker " + Quote(assembly.Location) +
                " --setup-directory " + Quote(destination);
            string existing = InstallLocation.FindExisting();
            if (existing != null) arguments += " --setup-existing-directory " + Quote(existing);
            using (var window = Process.Start(new ProcessStartInfo(app, arguments) {
                UseShellExecute = false, WorkingDirectory = Path.GetDirectoryName(app)
            })) {
                AllowSetForegroundWindow((uint)window.Id);
                window.WaitForExit();
                return window.ExitCode;
            }
        } finally {
            try { Directory.Delete(temporary, true); } catch (IOException) { } catch (UnauthorizedAccessException) { }
        }
    }

    static string Quote(string value)
    {
        if (value.Contains("\"")) throw new ArgumentException("Invalid path.");
        int trailing = value.Length - value.TrimEnd('\\').Length;
        return "\"" + value + new string('\\', trailing) + "\"";
    }
}
