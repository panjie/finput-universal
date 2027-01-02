using System;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;

namespace Finput
{
    internal static class Program
    {
        [DllImport("user32.dll")]
        static extern bool AllowSetForegroundWindow(uint processId);

        static bool TryParseHwnd(string text, out IntPtr hwnd)
        {
            ulong value;
            bool valid = UInt64.TryParse(text, out value) && value > 0 && value <= UInt32.MaxValue;
            hwnd = valid ? new IntPtr((long)value) : IntPtr.Zero;
            return valid;
        }

        static int StartQt(string installDir, string arguments)
        {
            string exe = Path.Combine(installDir, "qt-ui", "finput-settings.exe");
            using (var process = Process.Start(new ProcessStartInfo(exe, arguments) { UseShellExecute = false })) {
                AllowSetForegroundWindow((uint)process.Id);
            }
            return 0;
        }

        static void Print(Stream stream, string text)
        {
            using (var writer = new StreamWriter(stream, new UTF8Encoding(false)) { AutoFlush = true })
                writer.WriteLine(text);
        }

        [STAThread]
        static int Main(string[] args)
        {
            string installDir = AppDomain.CurrentDomain.BaseDirectory;
            string profile = Path.Combine(installDir, "profile");
            try {
                string command = args.Length == 0 ? "" : args[0];
                switch (command) {
                    case "--voice-model":
                        return VoiceModelCommand.Run(installDir, args.Skip(1).ToArray());
                    case "--manage-words":
                        return LearnedWordCommand.Run(args);
                    case "--update":
                        return UpdateCommand.Run(installDir, args.Skip(1).ToArray());
                    case "--apply-qt":
                        if (args.Length != 2) break;
                        Profile.ApplyQt(profile, args[1], Path.Combine(installDir, "FinputEngine.exe"));
                        return 0;
                    case "--prepare-profile":
                        if (args.Length != 1) break;
                        Profile.Prepare(profile);
                        VoiceAssets.TryMigrateLegacy(installDir);
                        return 0;
                    case "--initialize-index":
                    case "--update-index":
                        if (args.Length != 2) break;
                        bool initialize = command == "--initialize-index";
                        IndexCache.Deploy(profile, args[1], initialize, !initialize);
                        return 0;
                    case "--theme-gesture":
                        if (args.Length != 3) break;
                        return Profile.ThemeGesture(profile, args[1], args[2]) ? 0 : 1;
                    case "--restore-appearance":
                        return Profile.RestoreAppearance(profile) ? 0 : 1;
                    case "--ephemeral":
                    case "--set-theme":
                    case "--set-mode":
                    case "--set-effect":
                        return SetAppearance(profile, args);
                    case "--validate-theme":
                    case "--pack-theme":
                    case "--list-themes":
                    case "--install-theme":
                        return ThemeCommand(installDir, profile, args);
                    case "--commit-immersive":
                        IntPtr target, focus, owner;
                        if (args.Length != 4 || !TryParseHwnd(args[1], out target) ||
                            !TryParseHwnd(args[2], out focus) || !TryParseHwnd(args[3], out owner))
                            break;
                        using (var input = new StreamReader(Console.OpenStandardInput(), Encoding.UTF8)) {
                            string text = input.ReadToEnd();
                            return text.Length != 0 && text.IndexOf('\0') < 0 &&
                                ImmersiveCommit.TryCommitToTarget(text, target, focus, owner) ? 0 : 1;
                        }
                    case "--immersive":
                        string arguments = "--immersive";
                        for (int i = 1; i + 1 < args.Length; i += 2) {
                            uint value;
                            if ((args[i] != "--target" && args[i] != "--focus") ||
                                !UInt32.TryParse(args[i + 1], out value)) return 1;
                            arguments += " " + args[i] + " " + value;
                        }
                        if ((args.Length & 1) == 0) return 1;
                        return StartQt(installDir, arguments);
                    case "--updated":
                    case "":
                        return StartQt(installDir, "");
                }
                throw new ArgumentException("Invalid Finput settings command.");
            } catch (Exception error) {
                Print(Console.OpenStandardError(), error.GetBaseException().Message);
                return 1;
            }
        }

        static int SetAppearance(string profile, string[] args)
        {
            string theme = null, mode = null, effect = null;
            bool ephemeral = false;
            for (int i = 0; i < args.Length; ++i) {
                if (args[i] == "--ephemeral") { ephemeral = true; continue; }
                if (i + 1 == args.Length) return 1;
                switch (args[i]) {
                    case "--set-theme": theme = args[++i]; break;
                    case "--set-mode": mode = args[++i]; break;
                    case "--set-effect": effect = args[++i]; break;
                    default: return 1;
                }
            }
            return (theme != null || mode != null || effect != null) &&
                Profile.ApplyAppearance(profile, theme, mode, effect, ephemeral) ? 0 : 1;
        }

        static int ThemeCommand(string installDir, string profile, string[] args)
        {
            NativeThemeValidation.Initialize(installDir);
            if (args[0] == "--list-themes" && args.Length == 1) {
                var catalog = ThemeManager.LoadCatalog(profile);
                foreach (var item in catalog.Themes.Concat(catalog.Effects))
                    Console.WriteLine(item.Kind + "\t" + item.Id + "\t" + item.Version + "\t" + (item.IsBuiltIn ? "builtin" : "user"));
                return 0;
            }

            ThemeValidationResult result;
            if (args[0] == "--pack-theme" && args.Length == 3)
                result = ThemeManager.PackTheme(args[1], args[2]);
            else if (args[0] == "--validate-theme" && args.Length == 2)
                result = ThemeManager.ValidatePath(args[1]);
            else if (args[0] == "--install-theme" && args.Length >= 2) {
                if (args.Length == 2) {
                    if (args[1].Contains("\"")) return 1;
                    return StartQt(installDir, "-- \"" + args[1] + "\"");
                }
                if (args.Length != 3 || args[2] != "--quiet") return 1;
                result = ThemeManager.ValidatePath(args[1]);
                if (result.Valid) result = ThemeManager.InstallPackage(profile, args[1]);
                if (result.Valid) {
                    var prefs = Profile.Load(profile);
                    if (result.Plugin.IsEffect) { prefs.EffectSeed = 0; prefs.EffectId = result.Plugin.Id; }
                    else { prefs.ColorSeed = 0; prefs.ColorScheme = result.Plugin.Id; }
                    prefs.WriteAppearance(profile);
                    Profile.Write(profile, "finput_settings.json", Profile.Serialize(prefs));
                }
            } else return 1;
            if (!result.Valid) {
                Print(Console.OpenStandardError(), result.Error);
                return 1;
            }
            Print(Console.OpenStandardOutput(), result.Plugin.Id);
            return 0;
        }
    }
}
