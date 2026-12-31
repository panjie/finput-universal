using System;
using System.IO;
using System.Runtime.InteropServices;
using System.Security.Principal;
using System.Text;
using System.Threading;
using System.Windows;
using System.Windows.Interop;
using System.Windows.Threading;

namespace Finput
{
    internal static class Program
    {
        [DllImport("user32.dll")]
        static extern bool AllowSetForegroundWindow(uint dwProcessId);
        [DllImport("user32.dll")]
        static extern bool ShowWindow(IntPtr hWnd, int nCmdShow);
        [DllImport("user32.dll")]
        static extern bool IsIconic(IntPtr hWnd);
        [DllImport("user32.dll")]
        static extern bool SetForegroundWindow(IntPtr hWnd);
        [DllImport("user32.dll")]
        static extern IntPtr GetForegroundWindow();

        static bool TryParseHwnd(string value, out IntPtr hwnd)
        {
            ulong parsed;
            if (UInt64.TryParse(value, out parsed) && parsed != 0)
            {
                hwnd = unchecked((IntPtr)(long)parsed);
                return true;
            }
            hwnd = IntPtr.Zero;
            return false;
        }

        [STAThread]
        static int Main(string[] args)
        {
            NativeThemeRenderer.EnsureInitialized();
            bool prepare = args.Length == 1 && args[0] == "--prepare-profile";
            bool gesture = args.Length == 3 && args[0] == "--theme-gesture";
            bool deploy = args.Length == 2 && (args[0] == "--initialize-index" || args[0] == "--update-index");
            bool immersive = args.Length >= 1 && args[0] == "--immersive";
            bool installTheme = args.Length >= 2 && args[0] == "--install-theme";
            bool validateTheme = args.Length == 2 && args[0] == "--validate-theme";
            bool packTheme = args.Length == 3 && args[0] == "--pack-theme";
            bool listThemes = args.Length == 1 && args[0] == "--list-themes";
            string updatedVersion = (args.Length == 2 && args[0] == "--updated") ? args[1] : null;
            bool restoreAppearance = args.Length == 1 && args[0] == "--restore-appearance";
            string setTheme = null, setMode = null, setEffect = null;
            bool setAppearance = false, setAppearanceEphemeral = false;
            if (args.Length >= 2 && (args[0] == "--ephemeral" || args[0] == "--set-theme" || args[0] == "--set-mode" || args[0] == "--set-effect"))
            {
                bool validPairs = true;
                bool hasOption = false;
                for (int i = 0; validPairs && i < args.Length; )
                {
                    if (args[i] == "--ephemeral") { setAppearanceEphemeral = true; i += 1; }
                    else if (i + 1 < args.Length && args[i] == "--set-theme") { setTheme = args[i + 1]; hasOption = true; i += 2; }
                    else if (i + 1 < args.Length && args[i] == "--set-mode") { setMode = args[i + 1]; hasOption = true; i += 2; }
                    else if (i + 1 < args.Length && args[i] == "--set-effect") { setEffect = args[i + 1]; hasOption = true; i += 2; }
                    else validPairs = false;
                }
                setAppearance = validPairs && hasOption;
            }
            string openSection = "Input";
            try
            {
                string installDir = AppDomain.CurrentDomain.BaseDirectory;
                string directory = Path.Combine(installDir, "profile");
                // Keep deployment, rollback and Windows-only profile fields in one place.
                if (args.Length == 2 && args[0] == "--apply-qt")
                {
                    Profile.ApplyQt(directory, args[1], Path.Combine(installDir, "FinputEngine.exe"));
                    return 0;
                }
                if (args.Length == 2 && args[0] == "--native" &&
                    (args[1] == "Voice" || args[1] == "Words"))
                    openSection = args[1];
                string qt = Path.Combine(installDir, "qt-ui", "finput-settings.exe");
                if (args.Length == 0 && File.Exists(qt))
                {
                    try
                    {
                        using (var process = System.Diagnostics.Process.Start(qt))
                            if (process != null && (!process.WaitForExit(500) || process.ExitCode == 0))
                                return 0;
                    }
                    catch (System.ComponentModel.Win32Exception) { }
                }
                if (validateTheme)
                {
                    var res = ThemeManager.ValidatePath(args[1]);
                    if (!res.Valid)
                    {
                        using (var error = new StreamWriter(Console.OpenStandardError(), new UTF8Encoding(false)))
                            error.WriteLine(res.Error);
                        return 1;
                    }
                    Console.WriteLine("OK " + res.Plugin.Id + " (" + res.Plugin.Kind + " v" + res.Plugin.Version + ")");
                    return 0;
                }
                if (packTheme)
                {
                    var res = ThemeManager.PackTheme(args[1], args[2]);
                    if (!res.Valid)
                    {
                        using (var error = new StreamWriter(Console.OpenStandardError(), new UTF8Encoding(false)))
                            error.WriteLine(res.Error);
                        return 1;
                    }
                    Console.WriteLine("PACKED " + res.Plugin.Id + " -> " + args[2]);
                    return 0;
                }
                if (listThemes)
                {
                    var catalog = ThemeManager.LoadCatalog(directory);
                    foreach (var t in catalog.Themes)
                        Console.WriteLine(t.Kind + "\t" + t.Id + "\t" + t.Version + "\t" + (t.IsBuiltIn ? "builtin" : "user"));
                    foreach (var e in catalog.Effects)
                        Console.WriteLine(e.Kind + "\t" + e.Id + "\t" + e.Version + "\t" + (e.IsBuiltIn ? "builtin" : "user"));
                    return 0;
                }
                if (installTheme)
                {
                    bool quiet = args.Length >= 3 && args[2] == "--quiet";
                    string pkgPath = args[1];
                    Preferences previewPrefs = null;
                    if (!quiet)
                    {
                        try { previewPrefs = Profile.Load(directory); }
                        catch { previewPrefs = new Preferences(); }
                    }
                    var preview = quiet
                        ? ThemeManager.ValidatePath(pkgPath)
                        : ThemeManager.ValidateForInstall(pkgPath, previewPrefs);
                    if (!preview.Valid)
                    {
                        if (quiet)
                        {
                            using (var error = new StreamWriter(Console.OpenStandardError(), new UTF8Encoding(false)))
                                error.WriteLine(preview.Error);
                        }
                        else
                        {
                            ThemeInstallDialog.ShowError(directory, preview.Error);
                        }
                        return 1;
                    }
                    Func<ThemeValidationResult> installAndActivate = () => {
                        var installed = ThemeManager.InstallPackage(directory, pkgPath);
                        if (!installed.Valid) return installed;
                        var prefs = Profile.Load(directory);
                        if (installed.Plugin.IsEffect)
                        {
                            prefs.EffectSeed = 0;
                            prefs.EffectId = installed.Plugin.Id;
                        }
                        else
                        {
                            prefs.ColorSeed = 0;
                            prefs.ColorScheme = installed.Plugin.Id;
                        }
                        prefs.WriteAppearance(directory);
                        Profile.Write(directory, "finput_settings.json", Profile.Serialize(prefs));
                        return installed;
                    };
                    if (!quiet)
                    {
                        var outcome = ThemeInstallDialog.ShowInstall(directory, preview, installAndActivate);
                        if (outcome != ThemeInstallOutcome.Installed)
                            return outcome == ThemeInstallOutcome.Failed ? 1 : 0;
                        openSection = "Appearance";
                    }
                    else
                    {
                        var quietResult = installAndActivate();
                        if (!quietResult.Valid)
                        {
                            using (var error = new StreamWriter(Console.OpenStandardError(), new UTF8Encoding(false)))
                                error.WriteLine(quietResult.Error);
                            return 1;
                        }
                        Console.WriteLine("INSTALLED " + quietResult.Plugin.Id);
                        return 0;
                    }
                }
                if (prepare)
                {
                    Profile.Prepare(directory);
                    VoiceAssets.TryMigrateLegacy(installDir);
                    return 0;
                }
                if (gesture) return Profile.ThemeGesture(directory, args[1], args[2]) ? 0 : 1;
                if (restoreAppearance) return Profile.RestoreAppearance(directory) ? 0 : 1;
                if (setAppearance)
                {
                    if (Profile.ApplyAppearance(directory, setTheme, setMode, setEffect, setAppearanceEphemeral)) return 0;
                    using (var error = new StreamWriter(Console.OpenStandardError(), new UTF8Encoding(false)))
                        error.WriteLine("Invalid theme, mode, or effect.");
                    return 1;
                }
                if (deploy)
                {
                    bool initialize = args[0] == "--initialize-index";
                    IndexCache.Deploy(directory, args[1], initialize, !initialize);
                    return 0;
                }
                if (immersive)
                {
                    IntPtr targetFg = IntPtr.Zero, targetFocus = IntPtr.Zero;
                    for (int i = 1; i + 1 < args.Length; ++i)
                    {
                        IntPtr parsed;
                        if (args[i] == "--target" && TryParseHwnd(args[i + 1], out parsed))
                            targetFg = parsed;
                        else if (args[i] == "--focus" && TryParseHwnd(args[i + 1], out parsed))
                            targetFocus = parsed;
                    }
                    string immersiveEventName = @"Local\Finput.Immersive." + WindowsIdentity.GetCurrent().User.Value;
                    bool firstImmersive;
                    using (var activateImmersive = new EventWaitHandle(false, EventResetMode.AutoReset, immersiveEventName, out firstImmersive))
                    {
                        if (!firstImmersive) { AllowSetForegroundWindow(0xFFFFFFFFu); activateImmersive.Set(); return 0; }
                        var editor = new ImmersiveEditorWindow(directory, targetFg, targetFocus);
                        var timer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(150) };
                        timer.Tick += delegate {
                            if (!activateImmersive.WaitOne(0)) return;
                            editor.BringToFront();
                        };
                        timer.Start();
                        try { editor.Window.ShowDialog(); }
                        finally { timer.Stop(); }
                    }
                    return 0;
                }

                string userSid = WindowsIdentity.GetCurrent().User.Value;
                string name = @"Local\Finput.Settings." + userSid;
                string appearanceEventName = @"Local\Finput.Settings.Appearance." + userSid;
                bool first;
                using (var activate = new EventWaitHandle(false, EventResetMode.AutoReset, name, out first))
                using (var activateAppearance = new EventWaitHandle(false, EventResetMode.AutoReset, appearanceEventName))
                {
                    if (!first)
                    {
                        AllowSetForegroundWindow(0xFFFFFFFFu);
                        if (openSection == "Appearance") activateAppearance.Set();
                        activate.Set();
                        return 0;
                    }
                    var settings = new SettingsWindow(directory, openSection, updatedVersion);
                    var window = settings.Window;
                    var timer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(150) };
                    timer.Tick += delegate {
                        bool jumpAppearance = activateAppearance.WaitOne(0);
                        bool signaled = activate.WaitOne(0);
                        if (!signaled && !jumpAppearance) return;
                        if (jumpAppearance) settings.OpenAppearanceAfterExternalInstall();
                        IntPtr hwnd = new WindowInteropHelper(window).Handle;
                        if (window.WindowState == WindowState.Minimized || (hwnd != IntPtr.Zero && IsIconic(hwnd)))
                        {
                            window.WindowState = WindowState.Normal;
                            if (hwnd != IntPtr.Zero) ShowWindow(hwnd, 9);
                        }
                        if (hwnd != IntPtr.Zero) SetForegroundWindow(hwnd);
                        window.Activate();
                        if (hwnd != IntPtr.Zero && GetForegroundWindow() != hwnd)
                        {
                            bool wasTopmost = window.Topmost;
                            window.Topmost = true;
                            window.Topmost = wasTopmost;
                            SetForegroundWindow(hwnd);
                            window.Activate();
                        }
                    };
                    timer.Start();
                    try { window.ShowDialog(); }
                    finally { timer.Stop(); }
                }
                return 0;
            }
            catch (Exception e)
            {
                if ((args.Length == 2 && args[0] == "--apply-qt") || prepare || deploy || gesture || setAppearance || restoreAppearance || validateTheme || packTheme || listThemes || (installTheme && args.Length >= 3 && args[2] == "--quiet"))
                    using (var error = new StreamWriter(Console.OpenStandardError(), new UTF8Encoding(false)))
                        error.WriteLine(e.GetBaseException().Message);
                else if (installTheme)
                    ThemeInstallDialog.ShowError(Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "profile"), e.GetBaseException().Message);
                else MessageBox.Show(e.GetBaseException().Message, "Finput", MessageBoxButton.OK, MessageBoxImage.Error);
                return 1;
            }
        }
    }
}
