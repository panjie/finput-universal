using System;
using System.Collections;
using System.Collections.Generic;
using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Text;
using System.Threading;
using System.Threading.Tasks;
using System.Web.Script.Serialization;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Imaging;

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
            bool unattended = args[0] == "--apply-unattended";
            bool headless = isolated || unattended;
            string planDir = args[1];
            string mutexName = isolated
                ? @"Local\Finput.Updater.Isolated." + Guid.NewGuid().ToString("N")
                : @"Local\Finput.Setup";
            bool owner;
            using (var mutex = new Mutex(true, mutexName, out owner)) {
                if (!owner) {
                    string busy = SetupText.System.Pick("Finput 正在安装或更新，请稍候。", "Finput のインストールまたは更新が進行中です。");
                    if (headless) WriteStdErr(busy);
                    else MessageBox.Show(busy, "Finput");
                    return 1;
                }
                try {
                    InstallEngine.StagedUpdatePlan plan = LoadPlan(planDir);
                    if (headless) return RunConsole(planDir, plan, isolated);
                    return RunInteractive(planDir, plan);
                } catch (Exception ex) {
                    if (headless) {
                        WriteStdErr(ex.Message);
                    } else {
                        MessageBox.Show(ex.Message, SetupText.System.Pick("Finput 更新失败", "Finput の更新に失敗しました"));
                    }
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
                return 0;
            }
        } catch (Exception ex) {
            WriteStdErr(ex.Message);
            return 1;
        }
    }

    static int RunInteractive(string planDir, InstallEngine.StagedUpdatePlan plan)
    {
        var text = SetupText.System;
        var window = new Window {
            Title = text.Pick("Finput 更新", "Finput アップデート"),
            Width = 460,
            SizeToContent = SizeToContent.Height,
            ResizeMode = ResizeMode.CanMinimize,
            WindowStartupLocation = WindowStartupLocation.CenterScreen,
            Background = new SolidColorBrush(Color.FromRgb(0xF8, 0xF8, 0xF4)),
            Foreground = new SolidColorBrush(Color.FromRgb(0x18, 0x2D, 0x25)),
            UseLayoutRounding = true,
            FontFamily = new FontFamily("Noto Sans SC"),
            Language = text.Language
        };

        var assembly = Assembly.GetExecutingAssembly();
        ImageSource iconSource = null;
        using (var iconStream = assembly.GetManifestResourceStream("finput.ico")) {
            if (iconStream != null) {
                iconSource = BitmapFrame.Create(iconStream, BitmapCreateOptions.None, BitmapCacheOption.OnLoad);
                window.Icon = iconSource;
            }
        }

        var root = new StackPanel();
        var header = new Border {
            Background = new SolidColorBrush(Color.FromRgb(0x18, 0x38, 0x2D)),
            Padding = new Thickness(24, 18, 24, 18)
        };
        var headerRow = new StackPanel { Orientation = Orientation.Horizontal };
        if (iconSource != null) {
            headerRow.Children.Add(new Image {
                Source = iconSource,
                Width = 36,
                Height = 36,
                Margin = new Thickness(0, 0, 12, 0)
            });
        }
        var headerTitles = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
        headerTitles.Children.Add(new TextBlock {
            Text = "Finput",
            FontSize = 22,
            FontWeight = FontWeights.SemiBold,
            Foreground = new SolidColorBrush(Color.FromRgb(0xF0, 0xF6, 0xEE))
        });
        string verBadge = String.IsNullOrWhiteSpace(plan.TargetVersion) ? "" : ("v" + plan.TargetVersion);
        headerTitles.Children.Add(new TextBlock {
            Text = text.Pick("正在更新至 " + verBadge, verBadge + " へ更新しています"),
            FontSize = 12,
            Foreground = new SolidColorBrush(Color.FromRgb(0xBB, 0xD3, 0xC3))
        });
        headerRow.Children.Add(headerTitles);
        header.Child = headerRow;
        root.Children.Add(header);

        var body = new StackPanel { Margin = new Thickness(24, 20, 24, 20) };
        var heading = new TextBlock {
            Text = text.Pick("正在应用更新…", "更新を適用しています…"),
            FontSize = 18,
            FontWeight = FontWeights.SemiBold
        };
        body.Children.Add(heading);

        var detail = new TextBlock {
            Text = text.Pick("正在准备更新…", "更新の準備をしています…"),
            FontSize = 13.5,
            Foreground = new SolidColorBrush(Color.FromRgb(0x52, 0x67, 0x5D)),
            TextWrapping = TextWrapping.Wrap,
            Margin = new Thickness(0, 8, 0, 12)
        };
        body.Children.Add(detail);

        var progress = new ProgressBar {
            Height = 6,
            Minimum = 0,
            Maximum = 100,
            Value = 5,
            Foreground = new SolidColorBrush(Color.FromRgb(0x19, 0x5F, 0x48)),
            Background = new SolidColorBrush(Color.FromRgb(0xE4, 0xEF, 0xE7)),
            BorderThickness = new Thickness(0)
        };
        body.Children.Add(progress);

        var closeBtn = new Button {
            Content = text.Pick("关闭", "閉じる"),
            HorizontalAlignment = HorizontalAlignment.Right,
            Margin = new Thickness(0, 16, 0, 0),
            Padding = new Thickness(18, 8, 18, 8),
            Foreground = Brushes.White,
            Background = new SolidColorBrush(Color.FromRgb(0x19, 0x5F, 0x48)),
            BorderThickness = new Thickness(0),
            Visibility = Visibility.Collapsed
        };
        closeBtn.Click += delegate { window.Close(); };
        body.Children.Add(closeBtn);
        root.Children.Add(body);
        window.Content = root;

        bool busy = true;
        int exitCode = 1;
        window.Closing += delegate(object sender, CancelEventArgs e) { e.Cancel = busy; };
        window.ContentRendered += async delegate {
            try {
                await Task.Run(() => InstallEngine.ApplyStagedUpdate(plan, (value, message) => {
                    window.Dispatcher.Invoke(new Action(() => {
                        progress.Value = value;
                        detail.Text = message;
                    }));
                }, text));
                CleanupAppliedPlan(planDir, plan);
                exitCode = 0;
                busy = false;
                if (plan.ReopenSettings && !String.IsNullOrWhiteSpace(plan.InstallDir)) {
                    string settingsExe = Path.Combine(plan.InstallDir, "Finput.Settings.exe");
                    if (File.Exists(settingsExe)) {
                        string args = String.IsNullOrWhiteSpace(plan.TargetVersion)
                            ? ""
                            : "--updated \"" + plan.TargetVersion.Replace("\"", "") + "\"";
                        try {
                            using (Process.Start(new ProcessStartInfo(settingsExe, args) {
                                WorkingDirectory = plan.InstallDir,
                                UseShellExecute = false
                            })) { }
                        } catch { }
                    }
                }
                window.Close();
            } catch (Exception ex) {
                exitCode = 1;
                busy = false;
                heading.Text = text.Pick("更新未完成", "更新を完了できませんでした");
                detail.Foreground = new SolidColorBrush(Color.FromRgb(0xB4, 0x23, 0x18));
                detail.Text = ex.Message;
                progress.Visibility = Visibility.Collapsed;
                closeBtn.Visibility = Visibility.Visible;
            }
        };

        window.ShowDialog();
        return exitCode;
    }
}
