using System;
using System.Collections;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Text;
using System.Threading;
using System.Web.Script.Serialization;

internal static class Updater
{
    [STAThread]
    static int Main(string[] args)
    {
        if (args.Length == 3 && args[0] == "--register-tip-archive") {
            try {
                InstallEngine.RegisterTipArchive(args[1], args[2]);
                return 0;
            } catch (Exception ex) {
                try {
                    File.WriteAllText(Path.Combine(Path.GetTempPath(), "finput-register-error.txt"),
                        ex.Message, Encoding.UTF8);
                } catch { }
                return 1;
            }
        }

        if (args.Length == 2 && (args[0] == "--apply" || args[0] == "--apply-unattended" || args[0] == "--apply-isolated")) {
            bool isolated = args[0] == "--apply-isolated";
            string planDir = args[1];
            string mutexName = isolated
                ? @"Local\Finput.Updater.Isolated." + Guid.NewGuid().ToString("N")
                : @"Local\Finput.Setup";
            bool owner;
            using (var mutex = new Mutex(true, mutexName, out owner)) {
                if (!owner) {
                    string busy = SetupText.System.Pick("Finput 正在安装或更新，请稍候。", "Finput のインストールまたは更新が進行中です。");
                    WriteStdErr(busy);
                    return 1;
                }
                try {
                    InstallEngine.StagedUpdatePlan plan = LoadPlan(planDir);
                    return RunConsole(planDir, plan, isolated);
                } catch (Exception ex) {
                    WriteStdErr(ex.Message);
                    return 1;
                } finally {
                    mutex.ReleaseMutex();
                }
            }
        }

        WriteStdErr("Usage: Finput.Updater.exe --apply <planDir> | --apply-unattended <planDir> | --apply-isolated <planDir> | --register-tip-archive <zip> <sha256>");
        return 1;
    }

    static void WriteStdErr(string message)
    {
        try {
            using (var err = new StreamWriter(Console.OpenStandardError(), new UTF8Encoding(false)) { AutoFlush = true })
                err.WriteLine(message);
        } catch { }
    }

    static string GetString(Dictionary<string, object> dict, string key)
    {
        object value;
        return dict != null && dict.TryGetValue(key, out value) && value != null ? Convert.ToString(value) : null;
    }

    static int GetInt(Dictionary<string, object> dict, string key)
    {
        object value;
        if (dict == null || !dict.TryGetValue(key, out value) || value == null) return 0;
        int parsed;
        return Int32.TryParse(Convert.ToString(value), out parsed) ? parsed : 0;
    }

    static bool GetBool(Dictionary<string, object> dict, string key)
    {
        object value;
        if (dict == null || !dict.TryGetValue(key, out value) || value == null) return false;
        bool parsed;
        return Boolean.TryParse(Convert.ToString(value), out parsed) && parsed;
    }

    static string[] GetStringArray(Dictionary<string, object> dict, string key)
    {
        object value;
        if (dict == null || !dict.TryGetValue(key, out value) || value == null) return new string[0];
        var list = value as IEnumerable;
        if (list == null || value is string) return new string[0];
        var items = new List<string>();
        foreach (var item in list) {
            if (item != null) items.Add(Convert.ToString(item));
        }
        return items.ToArray();
    }

    internal static InstallEngine.StagedUpdatePlan LoadPlan(string planDir)
    {
        if (String.IsNullOrWhiteSpace(planDir) || !Directory.Exists(planDir))
            throw new IOException("Update plan directory not found.");
        string planFile = Path.Combine(planDir, "plan.json");
        if (!File.Exists(planFile))
            throw new IOException("Update plan file not found.");
        var serializer = new JavaScriptSerializer { MaxJsonLength = 4 * 1024 * 1024 };
        var data = serializer.Deserialize<Dictionary<string, object>>(File.ReadAllText(planFile, Encoding.UTF8));
        if (data == null) throw new InvalidDataException("Invalid update plan JSON.");
        string stageDir = GetString(data, "stageDir");
        if (String.IsNullOrWhiteSpace(stageDir)) stageDir = Path.Combine(planDir, "stage");
        object files;
        var expected = data.TryGetValue("stagedFiles", out files)
            ? serializer.ConvertToType<InstallEngine.StagedFile[]>(files)
            : InstallEngine.LegacyStagedFiles(Path.Combine(planDir, "archives"));
        if (expected == null) throw new InvalidDataException("Missing staged file list.");
        return new InstallEngine.StagedUpdatePlan {
            StagedFiles = expected,
            InstallDir = GetString(data, "installDir"),
            StageDir = stageDir,
            TargetVersion = GetString(data, "targetVersion"),
            TipVersion = GetString(data, "tipVersion"),
            TipArchivePath = GetString(data, "tipArchivePath"),
            TipArchiveSha256 = GetString(data, "tipArchiveSha256"),
            ParentPid = GetInt(data, "parentPid"),
            ReopenSettings = GetBool(data, "reopenSettings"),
            RetiredFiles = GetStringArray(data, "retiredFiles")
        };
    }

    static void TryDeleteFile(string path)
    {
        try {
            if (!String.IsNullOrWhiteSpace(path) && File.Exists(path) &&
                (File.GetAttributes(path) & FileAttributes.ReparsePoint) == 0)
                File.Delete(path);
        } catch (IOException) { } catch (UnauthorizedAccessException) { }
    }

    static void TryDeleteDirectory(string path)
    {
        try {
            if (!String.IsNullOrWhiteSpace(path) && Directory.Exists(path) &&
                (File.GetAttributes(path) & FileAttributes.ReparsePoint) == 0)
                Directory.Delete(path, true);
        } catch (IOException) { } catch (UnauthorizedAccessException) { }
    }

    static bool IsInsideDirectory(string candidate, string root)
    {
        if (String.IsNullOrWhiteSpace(candidate) || String.IsNullOrWhiteSpace(root)) return false;
        try {
            string fullRoot = Path.GetFullPath(root).TrimEnd('\\') + "\\";
            string fullCandidate = Path.GetFullPath(candidate);
            return fullCandidate.StartsWith(fullRoot, StringComparison.OrdinalIgnoreCase);
        } catch { return false; }
    }

    // Remove the bulk update payload right after a successful apply so hundreds of
    // megabytes of archives/staged files do not linger in %TEMP% while waiting for
    // Finput.Settings.exe's stale-directory sweep.
    static void CleanupAppliedPlan(string planDir, InstallEngine.StagedUpdatePlan plan)
    {
        if (String.IsNullOrWhiteSpace(planDir) || !Directory.Exists(planDir)) return;
        if ((File.GetAttributes(planDir) & FileAttributes.ReparsePoint) != 0) return;
        TryDeleteDirectory(Path.Combine(planDir, "archives"));
        if (plan != null && IsInsideDirectory(plan.StageDir, planDir))
            TryDeleteDirectory(plan.StageDir);
        else
            TryDeleteDirectory(Path.Combine(planDir, "stage"));
        if (plan != null && IsInsideDirectory(plan.TipArchivePath, planDir))
            TryDeleteFile(plan.TipArchivePath);
        TryDeleteFile(Path.Combine(planDir, "tip.zip"));
        TryDeleteFile(Path.Combine(planDir, "plan.json"));
    }

    static int RunConsole(string planDir, InstallEngine.StagedUpdatePlan plan, bool skipSystemHooks)
    {
        try {
            using (var output = new StreamWriter(Console.OpenStandardOutput(), new UTF8Encoding(false)) { AutoFlush = true })
            using (var error = new StreamWriter(Console.OpenStandardError(), new UTF8Encoding(false)) { AutoFlush = true }) {
                Console.SetOut(output);
                Console.SetError(error);
                InstallEngine.ApplyStagedUpdate(plan, (value, message) => Console.WriteLine(value + "% " + message),
                    SetupText.System, null, skipSystemHooks);
                CleanupAppliedPlan(planDir, plan);
                if (!skipSystemHooks && plan.ReopenSettings) {
                    string settings = Path.Combine(plan.InstallDir, "Finput.Settings.exe");
                    try {
                        using (Process.Start(new ProcessStartInfo(settings) { UseShellExecute = false })) { }
                    } catch (System.ComponentModel.Win32Exception) { }
                }
                return 0;
            }
        } catch (Exception ex) {
            WriteStdErr(ex.Message);
            return 1;
        }
    }

}
