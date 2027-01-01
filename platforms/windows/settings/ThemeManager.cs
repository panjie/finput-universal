using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Text;
using System.Text.RegularExpressions;
using System.Web.Script.Serialization;

namespace Finput
{
    public sealed class ThemeChrome
    {
        public double CornerRadius = 14.0;
        public double BorderThickness = 2.0;
        public double PanelBorderThickness = 1.0;
        public double FrostedPanelAlpha = 0.0;
        public string Prompt = "";
        public bool AccentSelection;
        public string LightShadow = "", DarkShadow = "";
    }

    public sealed class ThemeOptionChoice
    {
        public string Value = "";
        public Dictionary<string, string> Label = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
    }

    public sealed class ThemeOptionDef
    {
        public string Key = "";
        public string Type = "bool";
        public string Binding = "", DoubleClick = "";
        public bool WindowScope;
        public string Default = "";
        public double Min = 0.0, Max = 1.0, Step = 0.1;
        public Dictionary<string, string> Label = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        public List<ThemeOptionChoice> Choices = new List<ThemeOptionChoice>();

        internal string Value(Dictionary<string, string> saved)
        {
            string value;
            if (saved == null || !saved.TryGetValue(Key, out value) || value == null) return Default;
            return Choices.Count == 0 || Choices.Any(c => c.Value == value) ? value : Default;
        }

        internal string Next(string value)
        {
            if (Type == "bool") return value == "1" || String.Equals(value, "true", StringComparison.OrdinalIgnoreCase) ? "0" : "1";
            return Choices[(Choices.FindIndex(c => c.Value == value) + 1) % Choices.Count].Value;
        }

        internal string GetLabel(string lang)
        {
            return ThemePlugin.PickLocalized(Label, lang, Key);
        }
    }

    public sealed class ThemeVariantDef
    {
        public string Key = "";
        public Dictionary<string, string> Label = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        public Dictionary<string, string> DarkPalette = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        public Dictionary<string, string> LightPalette = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        public string FrostedDark = "", FrostedLight = "";
    }

    public sealed class ThemeShaderDef
    {
        public string Key = "";
        public string File = "";
        public Dictionary<string, string> Label = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
    }

    public sealed class ThemeIconShape
    {
        public string Path = "";
        public double[] Ellipse; // [x, y, width, height] in 18x18 canvas
        public string Fill = "";
        public string Stroke = "";
        public double StrokeWidth = 1.0;
    }

    public sealed class ThemePlugin
    {
        public int ApiVersion = 1;
        public string Id = "";
        public string Kind = "theme"; // "theme" | "effect" | "bundle"
        public string Version = "1.0.0";
        public string Author = "";
        public int Order = 1000;
        public string Directory = "";
        public bool IsBuiltIn;
        public bool IsFallback;
        public bool OverridesBuiltIn;
        public string Error = "";

        public Dictionary<string, string> Names = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        public Dictionary<string, string> Descriptions = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        public string[] SwatchLight;
        public string[] SwatchDark;
        public List<ThemeIconShape> Icon = new List<ThemeIconShape>();
        public string ScheduleFrom = "", ScheduleTo = "";
        public bool HasSchedule { get { return !String.IsNullOrEmpty(ScheduleFrom) && !String.IsNullOrEmpty(ScheduleTo); } }
        public ThemeChrome Chrome = new ThemeChrome();
        public Dictionary<string, string> DarkPalette = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        public Dictionary<string, string> LightPalette = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        public List<ThemeVariantDef> Variants = new List<ThemeVariantDef>();
        public List<ThemeShaderDef> Shaders = new List<ThemeShaderDef>();
        public string SurfaceShaderFile = "";
        public int SurfaceFps = 30;
        public string OverlayScriptFile = "", OverlayEnabledBy = "";
        public List<string> Platforms = new List<string>();
        public List<string> OverlayLayers = new List<string>();
        public int OverlayFps = 30;
        public double OverhangHeight = 0.0;
        public List<ThemeOptionDef> Options = new List<ThemeOptionDef>();
        public string PreviewFile = "";
        public List<string> AssetFiles = new List<string>();

        internal ThemeOptionDef Gesture(string button)
        {
            return Options.FirstOrDefault(o => o.DoubleClick == button);
        }

        internal int Selection(string binding, Dictionary<string, string> saved)
        {
            var opt = Options.FirstOrDefault(o => o.Binding == binding);
            return opt == null ? 0 : opt.Choices.FindIndex(c => c.Value == opt.Value(saved));
        }

        internal bool HasError { get { return !String.IsNullOrEmpty(Error); } }
        internal bool IsTheme { get { return String.Equals(Kind, "theme", StringComparison.OrdinalIgnoreCase) || String.Equals(Kind, "bundle", StringComparison.OrdinalIgnoreCase); } }
        internal bool IsEffect { get { return String.Equals(Kind, "effect", StringComparison.OrdinalIgnoreCase); } }

        internal bool IsSupportedOnCurrentPlatform()
        {
            if (Platforms == null || Platforms.Count == 0) return true;
            foreach (string p in Platforms)
                if (String.Equals(p, "windows", StringComparison.OrdinalIgnoreCase))
                    return true;
            return false;
        }

        internal bool IsScheduledOn(DateTime date)
        {
            if (!HasSchedule) return false;
            int fm, fd, tm, td;
            if (!ThemeManager.TryParseMonthDay(ScheduleFrom, out fm, out fd) ||
                !ThemeManager.TryParseMonthDay(ScheduleTo, out tm, out td))
                return false;
            int cur = date.Month * 100 + date.Day;
            int start = fm * 100 + fd;
            int end = tm * 100 + td;
            return start <= end ? (cur >= start && cur <= end) : (cur >= start || cur <= end);
        }

        internal string GetName(string lang)
        {
            return PickLocalized(Names, lang, Id);
        }

        internal string GetDescription(string lang)
        {
            return PickLocalized(Descriptions, lang, "");
        }

        internal static string PickLocalized(Dictionary<string, string> map, string lang, string fallback)
        {
            if (map == null || map.Count == 0) return fallback;
            string v;
            if (!String.IsNullOrEmpty(lang) && map.TryGetValue(lang, out v) && !String.IsNullOrWhiteSpace(v)) return v;
            if (map.TryGetValue("en", out v) && !String.IsNullOrWhiteSpace(v)) return v;
            if (map.TryGetValue("zh", out v) && !String.IsNullOrWhiteSpace(v)) return v;
            if (map.TryGetValue("ja", out v) && !String.IsNullOrWhiteSpace(v)) return v;
            foreach (var kv in map)
                if (!String.IsNullOrWhiteSpace(kv.Value)) return kv.Value;
            return fallback;
        }

        internal Dictionary<string, string> ResolvePalette(bool dark, int variantIndex = 0)
        {
            if (Variants != null && Variants.Count > 0)
            {
                int idx = ((variantIndex % Variants.Count) + Variants.Count) % Variants.Count;
                var v = Variants[idx];
                var vp = dark ? v.DarkPalette : v.LightPalette;
                if (vp != null && vp.Count > 0)
                    return new Dictionary<string, string>(vp, StringComparer.OrdinalIgnoreCase);
            }
            var src = dark ? DarkPalette : LightPalette;
            return new Dictionary<string, string>(src, StringComparer.OrdinalIgnoreCase);
        }

        internal string ResolveShaderFile(int shaderIndex = 0)
        {
            if (Shaders != null && Shaders.Count > 0)
            {
                int idx = ((shaderIndex % Shaders.Count) + Shaders.Count) % Shaders.Count;
                return Shaders[idx].File ?? "";
            }
            return SurfaceShaderFile ?? "";
        }

        internal string ReadRelativeText(string relPath)
        {
            if (String.IsNullOrEmpty(Directory) || String.IsNullOrEmpty(relPath)) return "";
            string full = ThemeManager.SafeCombine(Directory, relPath);
            if (full == null || !File.Exists(full)) return "";
            return File.ReadAllText(full, Encoding.UTF8);
        }

        internal Dictionary<string, byte[]> ReadAssets()
        {
            var result = new Dictionary<string, byte[]>(StringComparer.OrdinalIgnoreCase);
            if (String.IsNullOrEmpty(Directory) || AssetFiles == null) return result;
            foreach (string rel in AssetFiles)
            {
                string full = ThemeManager.SafeCombine(Directory, rel);
                if (full == null || !File.Exists(full)) continue;
                var info = new FileInfo(full);
                if (info.Length <= 0 || info.Length > ThemeManager.MaxAssetBytes) continue;
                result[rel.Replace('\\', '/')] = File.ReadAllBytes(full);
            }
            return result;
        }
    }

    public sealed class ThemeCatalog
    {
        public readonly List<ThemePlugin> Themes = new List<ThemePlugin>();
        public readonly List<ThemePlugin> Effects = new List<ThemePlugin>();
        public readonly List<ThemePlugin> Broken = new List<ThemePlugin>();
        readonly Dictionary<string, ThemePlugin> themeById = new Dictionary<string, ThemePlugin>(StringComparer.OrdinalIgnoreCase);
        readonly Dictionary<string, ThemePlugin> effectById = new Dictionary<string, ThemePlugin>(StringComparer.OrdinalIgnoreCase);

        internal void Add(ThemePlugin plugin)
        {
            if (plugin == null) return;
            if (plugin.HasError)
            {
                Broken.Add(plugin);
                return;
            }
            if (plugin.IsEffect)
            {
                ThemePlugin existing;
                if (effectById.TryGetValue(plugin.Id, out existing))
                {
                    if (existing.IsBuiltIn && !plugin.IsBuiltIn) plugin.OverridesBuiltIn = true;
                    int idx = Effects.IndexOf(existing);
                    if (idx >= 0) Effects[idx] = plugin;
                }
                else
                {
                    Effects.Add(plugin);
                }
                effectById[plugin.Id] = plugin;
            }
            else
            {
                ThemePlugin existing;
                if (themeById.TryGetValue(plugin.Id, out existing))
                {
                    if (existing.IsBuiltIn && !plugin.IsBuiltIn) plugin.OverridesBuiltIn = true;
                    int idx = Themes.IndexOf(existing);
                    if (idx >= 0) Themes[idx] = plugin;
                }
                else
                {
                    Themes.Add(plugin);
                }
                themeById[plugin.Id] = plugin;
            }
        }

        public ThemePlugin FindTheme(string id)
        {
            if (String.IsNullOrEmpty(id)) return null;
            ThemePlugin p;
            return themeById.TryGetValue(id, out p) ? p : null;
        }

        public ThemePlugin FindEffect(string id)
        {
            if (String.IsNullOrEmpty(id)) return null;
            ThemePlugin p;
            return effectById.TryGetValue(id, out p) ? p : null;
        }

        internal List<ThemePlugin> RandomEffects()
        {
            var builtIn = Effects.Where(e => e.IsBuiltIn).ToList();
            return builtIn.Count > 0 ? builtIn : Effects.ToList();
        }

        internal ThemePlugin FindScheduledEffect(DateTime date)
        {
            return Effects.FirstOrDefault(e => e.HasSchedule && e.IsScheduledOn(date));
        }

        internal ThemePlugin FindDefaultScheduledEffect()
        {
            return Effects.FirstOrDefault(e => e.HasSchedule);
        }

        internal void Sort()
        {
            Themes.Sort((a, b) => {
                int c = a.Order.CompareTo(b.Order);
                return c != 0 ? c : StringComparer.OrdinalIgnoreCase.Compare(a.Id, b.Id);
            });
            Effects.Sort((a, b) => {
                int c = a.Order.CompareTo(b.Order);
                return c != 0 ? c : StringComparer.OrdinalIgnoreCase.Compare(a.Id, b.Id);
            });
        }
    }

    public sealed class ThemeValidationResult
    {
        public bool Valid;
        public string Error = "";
        public ThemePlugin Plugin;
        public byte[] PreviewPack;
        public int PreviewVariant;
    }

    public static class ThemeManager
    {
        public const int CurrentApiVersion = 1;
        public const int MaxPackageEntries = 64;
        public const long MaxPackageBytes = 1024 * 1024; // 1 MB uncompressed
        public const long MaxAssetBytes = 128 * 1024;    // 128 KB per asset
        public const string PackageExtension = ".finput-theme";
        public const string ActivePackFile = "active_theme.fpack";

        // Hooked in Phase 2/3 to FinputTheme.dll for shader & Lua validation.
        internal static Func<byte[], string> NativePackValidator;

        static readonly Regex ValidIdRegex = new Regex(@"^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$");
        static readonly Regex HexColorRegex = new Regex(@"^#([0-9A-Fa-f]{6}|[0-9A-Fa-f]{8})$");
        static readonly HashSet<string> ReservedIds = new HashSet<string>(StringComparer.OrdinalIgnoreCase) {
            "Random", "None", "System", "Light", "Dark", "Default",
            "CON", "PRN", "AUX", "NUL", "COM1", "COM2", "COM3", "COM4", "LPT1", "LPT2", "LPT3"
        };
        static readonly HashSet<string> AllowedExtensions = new HashSet<string>(StringComparer.OrdinalIgnoreCase) {
            ".json", ".fshader", ".lua", ".png", ".txt", ".md", ".license"
        };

        // Map JSON camelCase keys to BrushKeys PascalCase.
        static readonly Dictionary<string, string> PaletteKeyMap = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase) {
            { "canvas", "Canvas" }, { "ink", "Ink" }, { "card", "Card" }, { "soft", "Soft" },
            { "accent", "Accent" }, { "onAccent", "OnAccent" }, { "line", "Line" }, { "tint", "Tint" },
            { "stage", "Stage" }, { "gridDot", "GridDot" }, { "rail", "Rail" }, { "railOn", "RailOn" },
            { "railSoft", "RailSoft" }, { "railActive", "RailActive" }, { "railMark", "RailMark" },
            { "candidateEdge", "CandidateEdge" }, { "mark", "Mark" },
            { "canvasGradient", "CanvasGradient" }, { "cardGradient", "CardGradient" }, { "waves", "Waves" }
        };

        static JavaScriptSerializer Json()
        {
            return new JavaScriptSerializer { MaxJsonLength = 2 * 1024 * 1024 };
        }

        public static string UserThemesDir(string profileDir)
        {
            return Path.Combine(profileDir, "themes");
        }

        public static string BuiltInThemesDir(string profileDir)
        {
            string installDir = Path.GetDirectoryName(Path.GetFullPath(profileDir).TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar));
            if (!String.IsNullOrEmpty(installDir))
            {
                string dataThemes = Path.Combine(installDir, "data", "themes");
                if (Directory.Exists(dataThemes)) return dataThemes;
            }
            string asmDir = null;
            try { asmDir = Path.GetDirectoryName(typeof(ThemeManager).Assembly.Location); }
            catch { }
            if (!String.IsNullOrEmpty(asmDir))
            {
                string asmData = Path.Combine(asmDir, "data", "themes");
                if (Directory.Exists(asmData)) return asmData;
                string asmThemes = Path.Combine(asmDir, "themes");
                if (Directory.Exists(asmThemes)) return asmThemes;
            }
            string baseDir = AppDomain.CurrentDomain.BaseDirectory;
            string besideData = Path.Combine(baseDir, "data", "themes");
            if (Directory.Exists(besideData)) return besideData;
            string besideThemes = Path.Combine(baseDir, "themes");
            if (Directory.Exists(besideThemes)) return besideThemes;
            if (!String.IsNullOrEmpty(installDir))
            {
                string repoThemes = Path.Combine(installDir, "themes");
                if (Directory.Exists(repoThemes) && !File.Exists(Path.Combine(installDir, "finput_settings.json")))
                    return repoThemes;
            }
            return besideThemes;
        }

        public static bool IsValidId(string id)
        {
            return !String.IsNullOrEmpty(id) && ValidIdRegex.IsMatch(id) &&
                !ReservedIds.Contains(id) && !id.Contains("..");
        }

        public static bool IsValidHexColor(string value)
        {
            return !String.IsNullOrEmpty(value) && HexColorRegex.IsMatch(value.Trim());
        }

        internal static bool TryParseMonthDay(string text, out int month, out int day)
        {
            month = day = 0;
            if (String.IsNullOrEmpty(text) || text.Length != 5 || text[2] != '-') return false;
            if (!Int32.TryParse(text.Substring(0, 2), NumberStyles.None, CultureInfo.InvariantCulture, out month) ||
                !Int32.TryParse(text.Substring(3, 2), NumberStyles.None, CultureInfo.InvariantCulture, out day))
                return false;
            return month >= 1 && month <= 12 && day >= 1 && day <= 31;
        }

        internal static string SafeCombine(string rootDir, string relativePath)
        {
            if (String.IsNullOrEmpty(rootDir) || String.IsNullOrWhiteSpace(relativePath)) return null;
            string cleaned = relativePath.Replace('/', Path.DirectorySeparatorChar).Trim();
            if (Path.IsPathRooted(cleaned) || cleaned.Contains("..") || cleaned.IndexOf(':') >= 0) return null;
            string fullRoot = Path.GetFullPath(rootDir).TrimEnd(Path.DirectorySeparatorChar) + Path.DirectorySeparatorChar;
            string fullPath;
            try { fullPath = Path.GetFullPath(Path.Combine(fullRoot, cleaned)); }
            catch { return null; }
            if (!fullPath.StartsWith(fullRoot, StringComparison.OrdinalIgnoreCase)) return null;
            return fullPath;
        }

        public static ThemeCatalog LoadCatalog(string profileDir)
        {
            var catalog = new ThemeCatalog();
            // 1. Seed minimal/legacy built-in fallbacks so Finput works even when data/themes is absent.
            foreach (var fallback in BuildFallbackPlugins())
                catalog.Add(fallback);

            // 2. Load bundled official theme plugins from data/themes/.
            string builtInDir = BuiltInThemesDir(profileDir);
            if (!String.IsNullOrEmpty(builtInDir) && Directory.Exists(builtInDir))
                ScanDirectory(builtInDir, isBuiltIn: true, catalog: catalog);

            // 3. Load user-installed plugins from profile/themes/.
            string userDir = UserThemesDir(profileDir);
            if (!String.IsNullOrEmpty(userDir) && Directory.Exists(userDir))
                ScanDirectory(userDir, isBuiltIn: false, catalog: catalog);

            catalog.Sort();
            return catalog;
        }

        static void ScanDirectory(string rootDir, bool isBuiltIn, ThemeCatalog catalog)
        {
            string[] dirs;
            try { dirs = Directory.GetDirectories(rootDir); }
            catch { return; }
            Array.Sort(dirs, StringComparer.OrdinalIgnoreCase);
            foreach (string dir in dirs)
            {
                string manifest = Path.Combine(dir, "theme.json");
                if (!File.Exists(manifest)) continue;
                var result = LoadPluginFromDirectory(dir, isBuiltIn);
                if (result.Valid && result.Plugin != null)
                {
                    if (!result.Plugin.IsSupportedOnCurrentPlatform()) continue;
                    catalog.Add(result.Plugin);
                }
                else
                {
                    catalog.Add(new ThemePlugin {
                        Id = Path.GetFileName(dir),
                        Directory = dir,
                        IsBuiltIn = isBuiltIn,
                        Error = String.IsNullOrEmpty(result.Error) ? "Invalid theme manifest" : result.Error
                    });
                }
            }
        }

        static IEnumerable<ThemePlugin> BuildFallbackPlugins()
        {
            int order = 10;
            foreach (string scheme in Preferences.ColorSchemes)
            {
                var plugin = new ThemePlugin {
                    ApiVersion = CurrentApiVersion,
                    Id = scheme,
                    Kind = "theme",
                    Version = "1.0.0",
                    Author = "Finput",
                    Order = order,
                    IsBuiltIn = true,
                    IsFallback = true,
                    DarkPalette = Preferences.BuiltInPalette(scheme, true),
                    LightPalette = Preferences.BuiltInPalette(scheme, false),
                };
                plugin.Chrome.BorderThickness = 2.0;
                plugin.Chrome.PanelBorderThickness = 1.0;
                order += 10;
                yield return plugin;
            }
        }

        public static ThemeValidationResult LoadPluginFromDirectory(string dir, bool isBuiltIn = false)
        {
            return LoadPluginFromDirectoryCore(dir, isBuiltIn, null);
        }

        static ThemeValidationResult LoadPluginFromDirectoryCore(string dir, bool isBuiltIn, Preferences previewPrefs)
        {
            var res = new ThemeValidationResult();
            if (String.IsNullOrEmpty(dir) || !Directory.Exists(dir))
            {
                res.Error = "Theme directory not found.";
                return res;
            }
            string manifestPath = Path.Combine(dir, "theme.json");
            if (!File.Exists(manifestPath))
            {
                res.Error = "Missing theme.json.";
                return res;
            }
            string jsonText;
            try { jsonText = File.ReadAllText(manifestPath, new UTF8Encoding(true, true)); }
            catch (Exception ex) { res.Error = "Cannot read theme.json: " + ex.Message; return res; }

            Dictionary<string, object> root;
            try { root = Json().Deserialize<Dictionary<string, object>>(jsonText); }
            catch (Exception ex) { res.Error = "Invalid theme.json: " + ex.Message; return res; }
            if (root == null) { res.Error = "Empty theme.json."; return res; }

            var plugin = new ThemePlugin {
                Directory = Path.GetFullPath(dir),
                IsBuiltIn = isBuiltIn
            };

            plugin.ApiVersion = ReadInt(root, "apiVersion", 1);
            if (plugin.ApiVersion < 1 || plugin.ApiVersion > CurrentApiVersion)
            {
                res.Error = "Unsupported apiVersion: " + plugin.ApiVersion;
                return res;
            }

            plugin.Id = ReadString(root, "id", "").Trim();
            if (!IsValidId(plugin.Id))
            {
                res.Error = "Invalid plugin id '" + plugin.Id + "'. Use 1-64 characters of [A-Za-z0-9._-].";
                return res;
            }

            plugin.Kind = ReadString(root, "kind", "theme").Trim().ToLowerInvariant();
            if (plugin.Kind != "theme" && plugin.Kind != "effect" && plugin.Kind != "bundle")
            {
                res.Error = "Invalid kind '" + plugin.Kind + "'. Expected 'theme', 'effect', or 'bundle'.";
                return res;
            }

            plugin.Version = ReadString(root, "version", "1.0.0").Trim();
            plugin.Author = ReadString(root, "author", "").Trim();
            plugin.Order = ReadInt(root, "order", isBuiltIn ? 100 : 1000);
            plugin.Names = ReadLocalizedMap(root, "name");
            plugin.Descriptions = ReadLocalizedMap(root, "description");
            if (root.ContainsKey("platforms"))
            {
                var platList = root["platforms"] as System.Collections.IEnumerable;
                if (platList != null && !(root["platforms"] is string))
                {
                    foreach (object item in platList)
                    {
                        string ps = item == null ? "" : item.ToString().Trim().ToLowerInvariant();
                        if (!String.IsNullOrEmpty(ps)) plugin.Platforms.Add(ps);
                    }
                }
            }

            // Swatch colors (optional)
            object swatchObj;
            if (root.TryGetValue("swatch", out swatchObj) && swatchObj is Dictionary<string, object>)
            {
                var sw = (Dictionary<string, object>)swatchObj;
                plugin.SwatchLight = ReadHexArray(sw, "light");
                plugin.SwatchDark = ReadHexArray(sw, "dark");
            }

            // Optional 18x18 vector icon primitives (e.g. for effect selector bar)
            object iconObj;
            if (root.TryGetValue("icon", out iconObj) && iconObj is System.Collections.IEnumerable && !(iconObj is string))
            {
                foreach (object item in (System.Collections.IEnumerable)iconObj)
                {
                    if (plugin.Icon.Count >= 16) break;
                    var sh = item as Dictionary<string, object>;
                    if (sh == null) continue;
                    var shape = new ThemeIconShape {
                        Path = ReadString(sh, "path", "").Trim(),
                        Fill = ReadString(sh, "fill", "").Trim(),
                        Stroke = ReadString(sh, "stroke", "").Trim(),
                        StrokeWidth = Clamp(ReadDouble(sh, "strokeWidth", 1.0), 0.1, 4.0)
                    };
                    if (shape.Path.Length > 2048)
                    {
                        res.Error = "Icon path exceeds 2048 characters.";
                        return res;
                    }
                    if (!String.IsNullOrEmpty(shape.Fill) && !IsValidHexColor(shape.Fill))
                    {
                        res.Error = "Invalid hex color in icon.fill: " + shape.Fill;
                        return res;
                    }
                    if (!String.IsNullOrEmpty(shape.Stroke) && !IsValidHexColor(shape.Stroke))
                    {
                        res.Error = "Invalid hex color in icon.stroke: " + shape.Stroke;
                        return res;
                    }
                    object ellObj;
                    if (sh.TryGetValue("ellipse", out ellObj) && ellObj is System.Collections.IEnumerable && !(ellObj is string))
                    {
                        var nums = new List<double>();
                        foreach (object n in (System.Collections.IEnumerable)ellObj)
                        {
                            try { nums.Add(Convert.ToDouble(n, CultureInfo.InvariantCulture)); }
                            catch { }
                        }
                        if (nums.Count == 4 && nums.All(v => !Double.IsNaN(v) && !Double.IsInfinity(v) && v >= -32 && v <= 64))
                            shape.Ellipse = nums.ToArray();
                    }
                    if (!String.IsNullOrEmpty(shape.Path) || shape.Ellipse != null)
                        plugin.Icon.Add(shape);
                }
            }

            // Optional automatic date schedule for effect plugins (e.g. { "from": "12-24", "to": "12-26" })
            object schedObj;
            if (root.TryGetValue("schedule", out schedObj) && schedObj is Dictionary<string, object>)
            {
                var sc = (Dictionary<string, object>)schedObj;
                string from = ReadString(sc, "from", "").Trim();
                string to = ReadString(sc, "to", "").Trim();
                int fm, fd, tm, td;
                if (!TryParseMonthDay(from, out fm, out fd) || !TryParseMonthDay(to, out tm, out td))
                {
                    res.Error = "Invalid schedule date range (expected MM-DD for 'from' and 'to').";
                    return res;
                }
                plugin.ScheduleFrom = from;
                plugin.ScheduleTo = to;
            }

            // Chrome settings
            object chromeObj;
            if (root.TryGetValue("chrome", out chromeObj) && chromeObj is Dictionary<string, object>)
            {
                var ch = (Dictionary<string, object>)chromeObj;
                plugin.Chrome.CornerRadius = Clamp(ReadDouble(ch, "cornerRadius", 14.0), 0.0, 28.0);
                plugin.Chrome.BorderThickness = Clamp(ReadDouble(ch, "borderThickness", 2.0), 0.0, 6.0);
                plugin.Chrome.PanelBorderThickness = Clamp(ReadDouble(ch, "panelBorderThickness", 1.0), 0.0, 4.0);
                plugin.Chrome.FrostedPanelAlpha = Clamp(ReadDouble(ch, "frostedPanelAlpha", 0.0), 0.0, 1.0);
                plugin.Chrome.Prompt = ReadString(ch, "prompt", "");
                if (plugin.Chrome.Prompt.Length > 8 || plugin.Chrome.Prompt.Any(Char.IsControl)) {
                    res.Error = "chrome.prompt must contain at most eight printable characters.";
                    return res;
                }
                plugin.Chrome.LightShadow = ReadString(ch, "lightShadow", "");
                plugin.Chrome.DarkShadow = ReadString(ch, "darkShadow", "");
                if (new[] { plugin.Chrome.LightShadow, plugin.Chrome.DarkShadow }.Any(v => v != "" && v != "offset" && v != "glow")) {
                    res.Error = "Unknown shadow style.";
                    return res;
                }
                plugin.Chrome.AccentSelection = ReadBool(ch, "accentSelection", false);
            }

            // Palettes (required for theme/bundle unless variants provide them)
            object palettesObj;
            if (root.TryGetValue("palettes", out palettesObj) && palettesObj is Dictionary<string, object>)
            {
                var pals = (Dictionary<string, object>)palettesObj;
                string err;
                if (!ParsePaletteDict(pals, "dark", true, plugin.DarkPalette, out err) ||
                    !ParsePaletteDict(pals, "light", false, plugin.LightPalette, out err))
                {
                    res.Error = err;
                    return res;
                }
            }

            // Optional sub-palettes
            object variantsObj;
            if (root.TryGetValue("variants", out variantsObj) && variantsObj is System.Collections.IEnumerable)
            {
                foreach (object item in (System.Collections.IEnumerable)variantsObj)
                {
                    var vd = item as Dictionary<string, object>;
                    if (vd == null) continue;
                    var v = new ThemeVariantDef {
                        Key = ReadString(vd, "key", ""),
                        Label = ReadLocalizedMap(vd, "label"),
                        FrostedDark = ReadString(vd, "frostedDark", ""),
                        FrostedLight = ReadString(vd, "frostedLight", "")
                    };
                    string err;
                    if (!ParsePaletteDict(vd, "dark", true, v.DarkPalette, out err) ||
                        !ParsePaletteDict(vd, "light", false, v.LightPalette, out err))
                    {
                        res.Error = "Variant '" + v.Key + "': " + err;
                        return res;
                    }
                    plugin.Variants.Add(v);
                }
            }

            if (plugin.IsTheme)
            {
                if (plugin.DarkPalette.Count == 0 && plugin.Variants.Count > 0)
                    plugin.DarkPalette = new Dictionary<string, string>(plugin.Variants[0].DarkPalette, StringComparer.OrdinalIgnoreCase);
                if (plugin.LightPalette.Count == 0 && plugin.Variants.Count > 0)
                    plugin.LightPalette = new Dictionary<string, string>(plugin.Variants[0].LightPalette, StringComparer.OrdinalIgnoreCase);
                if (plugin.DarkPalette.Count == 0 && plugin.LightPalette.Count == 0)
                {
                    res.Error = "Theme must define 'palettes.dark' and/or 'palettes.light' (or 'variants').";
                    return res;
                }
                if (plugin.DarkPalette.Count == 0)
                    plugin.DarkPalette = new Dictionary<string, string>(plugin.LightPalette, StringComparer.OrdinalIgnoreCase);
                if (plugin.LightPalette.Count == 0)
                    plugin.LightPalette = new Dictionary<string, string>(plugin.DarkPalette, StringComparer.OrdinalIgnoreCase);
                FillDerivedPaletteColors(plugin.DarkPalette, dark: true);
                FillDerivedPaletteColors(plugin.LightPalette, dark: false);
                foreach (var v in plugin.Variants)
                {
                    if (v.DarkPalette.Count > 0) FillDerivedPaletteColors(v.DarkPalette, dark: true);
                    if (v.LightPalette.Count > 0) FillDerivedPaletteColors(v.LightPalette, dark: false);
                }
            }

            // Surface shaders
            object surfaceObj;
            if (root.TryGetValue("surface", out surfaceObj) && surfaceObj is Dictionary<string, object>)
            {
                var sf = (Dictionary<string, object>)surfaceObj;
                plugin.SurfaceShaderFile = ReadString(sf, "shader", "").Trim();
                plugin.SurfaceFps = (int)Clamp(ReadInt(sf, "fps", 30), 1, 60);
                if (!String.IsNullOrEmpty(plugin.SurfaceShaderFile))
                {
                    string full = SafeCombine(plugin.Directory, plugin.SurfaceShaderFile);
                    if (full == null || !File.Exists(full))
                    {
                        res.Error = "Surface shader not found: " + plugin.SurfaceShaderFile;
                        return res;
                    }
                    if (new FileInfo(full).Length > MaxAssetBytes)
                    {
                        res.Error = "Surface shader exceeds 128 KB limit.";
                        return res;
                    }
                }
                object shadersObj;
                if (sf.TryGetValue("shaders", out shadersObj) && shadersObj is System.Collections.IEnumerable)
                {
                    foreach (object item in (System.Collections.IEnumerable)shadersObj)
                    {
                        var sd = item as Dictionary<string, object>;
                        if (sd == null) continue;
                        var s = new ThemeShaderDef {
                            Key = ReadString(sd, "key", ""),
                            File = ReadString(sd, "file", "").Trim(),
                            Label = ReadLocalizedMap(sd, "label")
                        };
                        string full = SafeCombine(plugin.Directory, s.File);
                        if (full == null || !File.Exists(full))
                        {
                            res.Error = "Shader file not found: " + s.File;
                            return res;
                        }
                        if (new FileInfo(full).Length > MaxAssetBytes)
                        {
                            res.Error = "Shader file exceeds 128 KB limit: " + s.File;
                            return res;
                        }
                        plugin.Shaders.Add(s);
                    }
                }
            }

            // Overlay Lua script
            object overlayObj;
            if (root.TryGetValue("overlay", out overlayObj) && overlayObj is Dictionary<string, object>)
            {
                var ov = (Dictionary<string, object>)overlayObj;
                plugin.OverlayScriptFile = ReadString(ov, "script", "").Trim();
                plugin.OverlayFps = (int)Clamp(ReadInt(ov, "fps", 30), 1, 60);
                plugin.OverhangHeight = Clamp(ReadDouble(ov, "overhangHeight", 0.0), 0.0, 32.0);
                object layersObj;
                if (ov.TryGetValue("layers", out layersObj) && layersObj is System.Collections.IEnumerable)
                {
                    foreach (object l in (System.Collections.IEnumerable)layersObj)
                    {
                        string ls = (l as string ?? "").Trim().ToLowerInvariant();
                        if (ls == "background" || ls == "foreground" || ls == "overhang" || ls == "ambient" || ls == "window")
                            plugin.OverlayLayers.Add(ls);
                    }
                }
                if (plugin.OverlayLayers.Count == 0 && !String.IsNullOrEmpty(plugin.OverlayScriptFile))
                    plugin.OverlayLayers.Add("foreground");
                if (!String.IsNullOrEmpty(plugin.OverlayScriptFile))
                {
                    string full = SafeCombine(plugin.Directory, plugin.OverlayScriptFile);
                    if (full == null || !File.Exists(full))
                    {
                        res.Error = "Overlay script not found: " + plugin.OverlayScriptFile;
                        return res;
                    }
                    if (new FileInfo(full).Length > MaxAssetBytes)
                    {
                        res.Error = "Overlay script exceeds 128 KB limit.";
                        return res;
                    }
                }
            }

            // User-configurable options
            object optionsObj;
            if (root.TryGetValue("options", out optionsObj) && optionsObj is System.Collections.IEnumerable)
            {
                foreach (object item in (System.Collections.IEnumerable)optionsObj)
                {
                    var od = item as Dictionary<string, object>;
                    if (od == null) continue;
                    string key = ReadString(od, "key", "").Trim();
                    if (!Regex.IsMatch(key, @"^[A-Za-z_][A-Za-z0-9_]{0,31}$")) continue;
                    var opt = new ThemeOptionDef {
                        Key = key,
                        Type = ReadString(od, "type", "bool").Trim().ToLowerInvariant(),
                        Min = ReadDouble(od, "min", 0.0),
                        Max = ReadDouble(od, "max", 1.0),
                        Step = ReadDouble(od, "step", 0.1),
                        Label = ReadLocalizedMap(od, "label")
                    };
                    object defObj;
                    if (od.TryGetValue("default", out defObj) && defObj != null)
                        opt.Default = defObj is bool ? ((bool)defObj ? "1" : "0") : Convert.ToString(defObj, CultureInfo.InvariantCulture);
                    object choicesObj;
                    if (od.TryGetValue("choices", out choicesObj) && choicesObj is System.Collections.IEnumerable)
                    {
                        foreach (object c in (System.Collections.IEnumerable)choicesObj)
                        {
                            var cd = c as Dictionary<string, object>;
                            if (cd == null) continue;
                            opt.Choices.Add(new ThemeOptionChoice {
                                Value = ReadString(cd, "value", ""),
                                Label = ReadLocalizedMap(cd, "label")
                            });
                        }
                    }
                    opt.DoubleClick = ReadString(od, "doubleClick", "");
                    string scope = ReadString(od, "scope", "preview");
                    opt.WindowScope = scope == "window";
                    if (opt.Type == "variant" || opt.Type == "shader")
                    {
                        opt.Binding = opt.Type;
                        opt.Type = "select";
                        opt.Choices.Clear();
                        int count = opt.Binding == "variant" ? plugin.Variants.Count : plugin.Shaders.Count;
                        for (int i = 0; i < count; ++i)
                        {
                            var labels = opt.Binding == "variant" ? plugin.Variants[i].Label : plugin.Shaders[i].Label;
                            opt.Choices.Add(new ThemeOptionChoice { Value = i.ToString(CultureInfo.InvariantCulture), Label = labels });
                        }
                        if (opt.Default == "") opt.Default = "0";
                        if (!plugin.IsTheme || !opt.Choices.Any(c => c.Value == opt.Default) ||
                            plugin.Options.Any(o => o.Binding == opt.Binding))
                        {
                            res.Error = "Invalid or duplicate surface binding: " + key;
                            return res;
                        }
                    }
                    if (plugin.Options.Any(o => String.Equals(o.Key, key, StringComparison.OrdinalIgnoreCase)) ||
                        (scope != "preview" && scope != "window") ||
                        (opt.DoubleClick != "" && (!plugin.IsTheme ||
                            (opt.DoubleClick != "left" && opt.DoubleClick != "right") ||
                            plugin.Gesture(opt.DoubleClick) != null ||
                            (opt.Type != "bool" && (opt.Type != "select" || opt.Choices.Count < 2)))))
                    {
                        res.Error = "Invalid option or double-click binding: " + key;
                        return res;
                    }
                    plugin.Options.Add(opt);
                }
            }

            var overlay = overlayObj as Dictionary<string, object>;
            if (overlay != null)
            {
                plugin.OverlayEnabledBy = ReadString(overlay, "enabledBy", "");
                if (plugin.OverlayEnabledBy != "" && (!plugin.IsTheme ||
                    !plugin.Options.Any(o => o.Key == plugin.OverlayEnabledBy && o.Type == "bool")))
                {
                    res.Error = "overlay.enabledBy must refer to a boolean theme option.";
                    return res;
                }
            }

            // Preview and bundled PNG assets
            plugin.PreviewFile = ReadString(root, "preview", "").Trim();
            string assetsDir = Path.Combine(plugin.Directory, "assets");
            if (Directory.Exists(assetsDir))
            {
                long totalAssetBytes = 0;
                foreach (string file in Directory.GetFiles(assetsDir, "*.png", SearchOption.AllDirectories))
                {
                    var info = new FileInfo(file);
                    if (info.Length > MaxAssetBytes)
                    {
                        res.Error = "Asset exceeds 128 KB limit: " + Path.GetFileName(file);
                        return res;
                    }
                    totalAssetBytes += info.Length;
                    if (totalAssetBytes > MaxPackageBytes / 2)
                    {
                        res.Error = "Total assets exceed 512 KB limit.";
                        return res;
                    }
                    string rel = file.Substring(plugin.Directory.Length).TrimStart(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar);
                    plugin.AssetFiles.Add(rel.Replace('\\', '/'));
                }
            }

            var savedPreview = previewPrefs != null ? previewPrefs.OptionsFor(plugin.Id) : null;
            int defaultVariant = plugin.Selection("variant", null);
            int defaultShader = plugin.Selection("shader", null);
            int previewVariant = plugin.Selection("variant", savedPreview);
            int previewShader = plugin.Selection("shader", savedPreview);
            res.PreviewVariant = previewVariant;

            // Build preview pack (and run native shader/Lua validation when FinputTheme.dll is available)
            if (!String.IsNullOrEmpty(plugin.SurfaceShaderFile) ||
                plugin.Shaders.Count > 0 || !String.IsNullOrEmpty(plugin.OverlayScriptFile))
            {
                byte[] probePack = BuildSinglePluginPack(plugin, null, defaultVariant, defaultShader);
                if (NativePackValidator != null)
                {
                    string nativeErr = NativePackValidator(probePack);
                    if (!String.IsNullOrEmpty(nativeErr))
                    {
                        res.Error = nativeErr;
                        return res;
                    }
                }
                res.PreviewPack = previewPrefs != null
                    ? BuildSinglePluginPack(plugin, previewPrefs, previewVariant, previewShader)
                    : probePack;
            }

            res.Valid = true;
            res.Plugin = plugin;
            return res;
        }

        // Safely inspect & validate a .finput-theme ZIP package or unpacked folder.
        public static ThemeValidationResult ValidatePath(string path)
        {
            return ValidatePathCore(path, null);
        }

        internal static ThemeValidationResult ValidateForInstall(string path, Preferences previewPrefs)
        {
            return ValidatePathCore(path, previewPrefs ?? new Preferences());
        }

        static ThemeValidationResult ValidatePathCore(string path, Preferences previewPrefs)
        {
            var res = new ThemeValidationResult();
            if (String.IsNullOrWhiteSpace(path))
            {
                res.Error = "Empty path.";
                return res;
            }
            if (Directory.Exists(path))
                return LoadPluginFromDirectoryCore(path, isBuiltIn: false, previewPrefs: previewPrefs);
            if (!File.Exists(path))
            {
                res.Error = "File not found: " + path;
                return res;
            }
            string temp = Path.Combine(Path.GetTempPath(), "finput-theme-validate-" + Guid.NewGuid().ToString("N"));
            try
            {
                string extractErr;
                if (!ExtractPackageSafely(path, temp, out extractErr))
                {
                    res.Error = extractErr;
                    return res;
                }
                return LoadPluginFromDirectoryCore(temp, isBuiltIn: false, previewPrefs: previewPrefs);
            }
            finally
            {
                try { if (Directory.Exists(temp)) Directory.Delete(temp, true); } catch { }
            }
        }

        public static ThemeValidationResult InstallPackage(string profileDir, string sourcePath)
        {
            var res = new ThemeValidationResult();
            if (String.IsNullOrWhiteSpace(sourcePath))
            {
                res.Error = "No theme package specified.";
                return res;
            }
            string temp = Path.Combine(Path.GetTempPath(), "finput-theme-install-" + Guid.NewGuid().ToString("N"));
            try
            {
                if (Directory.Exists(sourcePath))
                {
                    CopyDirectorySafely(sourcePath, temp);
                }
                else if (File.Exists(sourcePath))
                {
                    string extractErr;
                    if (!ExtractPackageSafely(sourcePath, temp, out extractErr))
                    {
                        res.Error = extractErr;
                        return res;
                    }
                }
                else
                {
                    res.Error = "Theme source not found: " + sourcePath;
                    return res;
                }

                var validated = LoadPluginFromDirectory(temp, isBuiltIn: false);
                if (!validated.Valid || validated.Plugin == null)
                    return validated;
                if (!validated.Plugin.IsSupportedOnCurrentPlatform())
                {
                    res.Error = "This theme is not supported on Windows.";
                    return res;
                }

                string userRoot = UserThemesDir(profileDir);
                Directory.CreateDirectory(userRoot);
                string target = SafeCombine(userRoot, validated.Plugin.Id);
                if (target == null)
                {
                    res.Error = "Unsafe target plugin id.";
                    return res;
                }
                string backup = target + ".old-" + Guid.NewGuid().ToString("N");
                bool hadExisting = Directory.Exists(target);
                if (hadExisting) Directory.Move(target, backup);
                try
                {
                    CopyDirectorySafely(temp, target);
                    if (hadExisting && Directory.Exists(backup))
                        try { Directory.Delete(backup, true); } catch { }
                }
                catch
                {
                    try { if (Directory.Exists(target)) Directory.Delete(target, true); } catch { }
                    if (hadExisting && Directory.Exists(backup))
                        try { Directory.Move(backup, target); } catch { }
                    throw;
                }

                return LoadPluginFromDirectory(target, isBuiltIn: false);
            }
            catch (Exception ex)
            {
                res.Error = ex.Message;
                return res;
            }
            finally
            {
                try { if (Directory.Exists(temp)) Directory.Delete(temp, true); } catch { }
            }
        }

        public static bool UninstallPlugin(string profileDir, string id)
        {
            if (!IsValidId(id)) return false;
            string userRoot = UserThemesDir(profileDir);
            string target = SafeCombine(userRoot, id);
            if (target == null || !Directory.Exists(target)) return false;
            Directory.Delete(target, true);
            return true;
        }

        public static ThemeValidationResult PackTheme(string pluginDir, string outputPath)
        {
            var validated = LoadPluginFromDirectory(pluginDir, isBuiltIn: false);
            if (!validated.Valid) return validated;
            string outDir = Path.GetDirectoryName(Path.GetFullPath(outputPath));
            if (!String.IsNullOrEmpty(outDir)) Directory.CreateDirectory(outDir);
            string tempZip = outputPath + "." + Guid.NewGuid().ToString("N") + ".tmp";
            try
            {
                string root = Path.GetFullPath(pluginDir).TrimEnd(Path.DirectorySeparatorChar) + Path.DirectorySeparatorChar;
                using (var archive = ZipFile.Open(tempZip, ZipArchiveMode.Create))
                {
                    foreach (string file in Directory.GetFiles(root, "*", SearchOption.AllDirectories))
                    {
                        string ext = Path.GetExtension(file);
                        string name = Path.GetFileName(file);
                        if (!AllowedExtensions.Contains(ext) && !String.Equals(name, "LICENSE", StringComparison.OrdinalIgnoreCase))
                            continue;
                        string rel = file.Substring(root.Length).Replace('\\', '/');
                        archive.CreateEntryFromFile(file, rel, CompressionLevel.Optimal);
                    }
                }
                if (File.Exists(outputPath)) File.Delete(outputPath);
                File.Move(tempZip, outputPath);
                return validated;
            }
            finally
            {
                try { if (File.Exists(tempZip)) File.Delete(tempZip); } catch { }
            }
        }

        static bool ExtractPackageSafely(string zipPath, string destinationDir, out string error)
        {
            error = "";
            Directory.CreateDirectory(destinationDir);
            try
            {
                var fi = new FileInfo(zipPath);
                if (fi.Length <= 0 || fi.Length > MaxPackageBytes)
                {
                    error = "Package file size must be between 1 byte and 1 MB.";
                    return false;
                }
                using (var archive = ZipFile.OpenRead(zipPath))
                {
                    if (archive.Entries.Count == 0 || archive.Entries.Count > MaxPackageEntries)
                    {
                        error = "Package must contain between 1 and " + MaxPackageEntries + " entries.";
                        return false;
                    }
                    // Detect optional single top-level directory wrapping theme.json
                    string stripPrefix = "";
                    bool hasRootManifest = archive.Entries.Any(e =>
                        String.Equals(e.FullName.Replace('\\', '/').Trim('/'), "theme.json", StringComparison.OrdinalIgnoreCase));
                    if (!hasRootManifest)
                    {
                        var manifests = archive.Entries.Where(e => {
                            string norm = e.FullName.Replace('\\', '/').TrimStart('/');
                            int slash = norm.IndexOf('/');
                            return slash > 0 && String.Equals(norm.Substring(slash + 1), "theme.json", StringComparison.OrdinalIgnoreCase);
                        }).ToList();
                        if (manifests.Count == 1)
                        {
                            string norm = manifests[0].FullName.Replace('\\', '/').TrimStart('/');
                            stripPrefix = norm.Substring(0, norm.IndexOf('/') + 1);
                        }
                    }

                    long totalUncompressed = 0;
                    foreach (var entry in archive.Entries)
                    {
                        string raw = entry.FullName.Replace('\\', '/');
                        if (raw.EndsWith("/")) continue; // directory entry
                        if (raw.StartsWith("/") || raw.Contains("..") || raw.IndexOf(':') >= 0)
                        {
                            error = "Unsafe path inside theme package: " + entry.FullName;
                            return false;
                        }
                        string rel = raw;
                        if (!String.IsNullOrEmpty(stripPrefix))
                        {
                            if (!rel.StartsWith(stripPrefix, StringComparison.OrdinalIgnoreCase)) continue;
                            rel = rel.Substring(stripPrefix.Length);
                        }
                        if (String.IsNullOrEmpty(rel)) continue;
                        string ext = Path.GetExtension(rel);
                        string fileName = Path.GetFileName(rel);
                        if (!AllowedExtensions.Contains(ext) && !String.Equals(fileName, "LICENSE", StringComparison.OrdinalIgnoreCase))
                        {
                            error = "Disallowed file type in theme package: " + rel;
                            return false;
                        }
                        if (entry.Length > MaxAssetBytes)
                        {
                            error = "Entry exceeds 128 KB limit: " + rel;
                            return false;
                        }
                        totalUncompressed += entry.Length;
                        if (totalUncompressed > MaxPackageBytes)
                        {
                            error = "Uncompressed package exceeds 1 MB limit.";
                            return false;
                        }
                        string destPath = SafeCombine(destinationDir, rel);
                        if (destPath == null)
                        {
                            error = "Unsafe path inside theme package: " + rel;
                            return false;
                        }
                        string parent = Path.GetDirectoryName(destPath);
                        if (!String.IsNullOrEmpty(parent)) Directory.CreateDirectory(parent);
                        using (var src = entry.Open())
                        using (var dst = File.Create(destPath))
                        {
                            byte[] buf = new byte[8192];
                            long copied = 0;
                            int n;
                            while ((n = src.Read(buf, 0, buf.Length)) > 0)
                            {
                                copied += n;
                                if (copied > MaxAssetBytes)
                                {
                                    error = "Entry stream exceeds 128 KB limit: " + rel;
                                    return false;
                                }
                                dst.Write(buf, 0, n);
                            }
                        }
                    }
                }
                return true;
            }
            catch (InvalidDataException)
            {
                error = "Corrupt or invalid .finput-theme ZIP archive.";
                return false;
            }
            catch (Exception ex)
            {
                error = "Failed to read package: " + ex.Message;
                return false;
            }
        }

        static void CopyDirectorySafely(string sourceDir, string destDir)
        {
            Directory.CreateDirectory(destDir);
            string root = Path.GetFullPath(sourceDir).TrimEnd(Path.DirectorySeparatorChar) + Path.DirectorySeparatorChar;
            long total = 0;
            int count = 0;
            foreach (string file in Directory.GetFiles(root, "*", SearchOption.AllDirectories))
            {
                if (++count > MaxPackageEntries) throw new InvalidDataException("Too many files in theme directory.");
                string rel = file.Substring(root.Length);
                string ext = Path.GetExtension(rel);
                string name = Path.GetFileName(rel);
                if (!AllowedExtensions.Contains(ext) && !String.Equals(name, "LICENSE", StringComparison.OrdinalIgnoreCase))
                    continue;
                var info = new FileInfo(file);
                if (info.Length > MaxAssetBytes) throw new InvalidDataException("File exceeds 128 KB limit: " + rel);
                total += info.Length;
                if (total > MaxPackageBytes) throw new InvalidDataException("Theme exceeds 1 MB total limit.");
                string dst = SafeCombine(destDir, rel);
                if (dst == null) throw new InvalidDataException("Unsafe file path: " + rel);
                string parent = Path.GetDirectoryName(dst);
                if (!String.IsNullOrEmpty(parent)) Directory.CreateDirectory(parent);
                File.Copy(file, dst, true);
            }
        }

        // Write profile/active_theme.fpack (FPTK v1 binary container) matching native/theme_pack.hpp.
        public static void WriteActivePack(string profileDir, Preferences prefs, ThemeCatalog catalog = null)
        {
            if (catalog == null) catalog = LoadCatalog(profileDir);
            byte[] data = BuildActivePack(prefs, catalog);
            Profile.WriteBytes(profileDir, ActivePackFile, data);
        }

        public static byte[] BuildActivePack(Preferences prefs, ThemeCatalog catalog)
        {
            int hour = Preferences.LocalHour;
            string scheme = prefs.EffectiveColorInCatalog(hour, catalog);
            ThemePlugin theme = catalog.FindTheme(scheme) ?? catalog.FindTheme("Green");
            var saved = prefs.OptionsFor(scheme);
            int paletteIdx = theme.Selection("variant", saved);
            int effectIdx = theme.Selection("shader", saved);
            bool scheduledAuto;
            ThemePlugin effect = ResolveActiveEffectPlugin(prefs, catalog, hour, out scheduledAuto);

            var entries = new List<PackEntry>();
            AppendPluginEntries(entries, theme, prefs, paletteIdx, effectIdx, isEffect: false);
            if (effect != null)
            {
                AppendPluginEntries(entries, effect, prefs, 0, 0, isEffect: true);
                if (scheduledAuto && effect.HasSchedule)
                {
                    AddMeta(entries, "effect.schedule_from", effect.ScheduleFrom);
                    AddMeta(entries, "effect.schedule_to", effect.ScheduleTo);
                }
            }

            if (prefs.ColorSeed > 0)
            {
                AddMeta(entries, "color_seed", prefs.ColorSeed.ToString(CultureInfo.InvariantCulture));
                for (int i = 0; i < Preferences.ColorSchemes.Length; ++i)
                {
                    var slotTheme = catalog.FindTheme(Preferences.ColorSchemes[i]);
                    if (slotTheme != null)
                    {
                        byte[] sub = BuildSinglePluginPack(slotTheme, prefs, 0, 0);
                        if (sub.Length > 0)
                            entries.Add(new PackEntry(7, i.ToString(CultureInfo.InvariantCulture), sub));
                    }
                }
            }
            if (prefs.EffectSeed > 0)
            {
                var pool = catalog.RandomEffects();
                if (pool.Count > 0)
                {
                    AddMeta(entries, "effect_seed", prefs.EffectSeed.ToString(CultureInfo.InvariantCulture));
                    for (int i = 0; i < pool.Count; ++i)
                    {
                        byte[] sub = BuildSinglePluginPack(pool[i], prefs, 0, 0);
                        if (sub.Length > 0)
                            entries.Add(new PackEntry(8, i.ToString(CultureInfo.InvariantCulture), sub));
                    }
                }
            }

            return CheckActivePack(EncodePack(entries));
        }

        internal static byte[] CheckActivePack(byte[] bytes)
        {
            if (bytes.Length > MaxPackageBytes || BitConverter.ToUInt32(bytes, 12) > 256)
                throw new InvalidDataException("Combined theme and effect exceed the runtime limit (1 MiB, 256 entries).");
            return bytes;
        }

        internal static byte[] BuildSinglePluginPack(ThemePlugin plugin, Preferences prefs, int variantIdx, int shaderIdx)
        {
            var entries = new List<PackEntry>();
            AppendPluginEntries(entries, plugin, prefs, variantIdx, shaderIdx, isEffect: plugin.IsEffect);
            return EncodePack(entries);
        }

        internal static string ResolveEffectiveEffectId(Preferences prefs, ThemeCatalog catalog, int hour, DateTime date)
        {
            if (catalog == null || prefs == null) return "None";
            if (prefs.EffectSeed > 0)
            {
                var pool = catalog.RandomEffects();
                if (pool.Count > 0)
                    return pool[Preferences.HourlyIndex(prefs.EffectSeed, hour, pool.Count)].Id;
                return "None";
            }
            if (String.Equals(prefs.EffectId, "None", StringComparison.OrdinalIgnoreCase))
                return "None";
            if (!String.IsNullOrEmpty(prefs.EffectId))
            {
                var found = catalog.FindEffect(prefs.EffectId);
                return found != null ? found.Id : "None";
            }
            var scheduled = catalog.FindScheduledEffect(date);
            return scheduled != null ? scheduled.Id : "None";
        }

        static ThemePlugin ResolveActiveEffectPlugin(Preferences prefs, ThemeCatalog catalog, int hour, out bool scheduledAuto)
        {
            scheduledAuto = false;
            if (catalog == null || prefs == null) return null;
            if (prefs.EffectSeed > 0)
            {
                var pool = catalog.RandomEffects();
                if (pool.Count == 0) return null;
                return pool[Preferences.HourlyIndex(prefs.EffectSeed, hour, pool.Count)];
            }
            if (String.Equals(prefs.EffectId, "None", StringComparison.OrdinalIgnoreCase))
                return null;
            if (!String.IsNullOrEmpty(prefs.EffectId))
                return catalog.FindEffect(prefs.EffectId);
            // Auto mode: embed the matching or default scheduled effect plugin so native
            // windows automatically toggle at date boundaries without rewriting the pack.
            var sched = catalog.FindScheduledEffect(DateTime.Now) ?? catalog.FindDefaultScheduledEffect();
            if (sched != null)
                scheduledAuto = true;
            return sched;
        }

        static void AppendPluginEntries(List<PackEntry> entries, ThemePlugin plugin, Preferences prefs,
            int variantIdx, int shaderIdx, bool isEffect)
        {
            if (plugin == null) return;
            if (!isEffect)
            {
                AddMeta(entries, "theme.id", plugin.Id);
                AddMeta(entries, "theme.version", plugin.Version);
                AddMeta(entries, "theme.corner_radius", plugin.Chrome.CornerRadius.ToString("0.##", CultureInfo.InvariantCulture));
                AddMeta(entries, "theme.border_thickness", plugin.Chrome.BorderThickness.ToString("0.##", CultureInfo.InvariantCulture));
                AddMeta(entries, "theme.panel_border_thickness", plugin.Chrome.PanelBorderThickness.ToString("0.##", CultureInfo.InvariantCulture));
                AddMeta(entries, "theme.frosted_alpha", plugin.Chrome.FrostedPanelAlpha.ToString("0.##", CultureInfo.InvariantCulture));
                AddMeta(entries, "theme.light_shadow", plugin.Chrome.LightShadow);
                AddMeta(entries, "theme.dark_shadow", plugin.Chrome.DarkShadow);
                AddMeta(entries, "theme.prompt", plugin.Chrome.Prompt);
                AddMeta(entries, "theme.accent_selection", plugin.Chrome.AccentSelection ? "1" : "0");
                foreach (var opt in plugin.Options)
                    if (opt.DoubleClick != "") AddMeta(entries, "theme.double_click_" + opt.DoubleClick, opt.Key);
                AddMeta(entries, "theme.surface_fps", plugin.SurfaceFps.ToString(CultureInfo.InvariantCulture));
                AddMeta(entries, "theme.overlay_fps", plugin.OverlayFps.ToString(CultureInfo.InvariantCulture));
                AddMeta(entries, "theme.overhang_height", plugin.OverhangHeight.ToString("0.##", CultureInfo.InvariantCulture));
                AddMeta(entries, "theme.overlay_layers", String.Join(",", plugin.OverlayLayers));
                AddMeta(entries, "theme.variant_index", variantIdx.ToString(CultureInfo.InvariantCulture));
                AddMeta(entries, "theme.shader_index", shaderIdx.ToString(CultureInfo.InvariantCulture));

                var darkPal = plugin.ResolvePalette(true, variantIdx);
                var lightPal = plugin.ResolvePalette(false, variantIdx);
                AddPaletteMeta(entries, "dark", darkPal);
                AddPaletteMeta(entries, "light", lightPal);

                // Plugin option values
                AppendOptionMeta(entries, "opt.", plugin, prefs);

                // Shader source
                string shaderFile = plugin.ResolveShaderFile(shaderIdx);
                string shaderSrc = plugin.ReadRelativeText(shaderFile);
                if (!String.IsNullOrEmpty(shaderSrc))
                    entries.Add(new PackEntry(2, "surface", Encoding.UTF8.GetBytes(shaderSrc)));

                // Always include the script in validation packs, even if disabled by default.
                var gate = plugin.Options.FirstOrDefault(o => o.Key == plugin.OverlayEnabledBy);
                string enabled = gate == null || prefs == null ? "1" : gate.Value(prefs.OptionsFor(plugin.Id));
                string luaSrc = enabled == "1" || String.Equals(enabled, "true", StringComparison.OrdinalIgnoreCase)
                    ? plugin.ReadRelativeText(plugin.OverlayScriptFile) : "";
                if (!String.IsNullOrEmpty(luaSrc))
                    entries.Add(new PackEntry(3, "theme_overlay", Encoding.UTF8.GetBytes(luaSrc)));

                foreach (var kv in plugin.ReadAssets())
                    entries.Add(new PackEntry(5, kv.Key, kv.Value));
            }
            else
            {
                AddMeta(entries, "effect.id", plugin.Id);
                AddMeta(entries, "effect.version", plugin.Version);
                AddMeta(entries, "effect.fps", plugin.OverlayFps.ToString(CultureInfo.InvariantCulture));
                AddMeta(entries, "effect.overhang_height", plugin.OverhangHeight.ToString("0.##", CultureInfo.InvariantCulture));
                AddMeta(entries, "effect.overlay_layers", String.Join(",", plugin.OverlayLayers));

                AppendOptionMeta(entries, "eopt.", plugin, prefs);

                string luaSrc = plugin.ReadRelativeText(plugin.OverlayScriptFile);
                if (!String.IsNullOrEmpty(luaSrc))
                    entries.Add(new PackEntry(4, "effect_overlay", Encoding.UTF8.GetBytes(luaSrc)));

                foreach (var kv in plugin.ReadAssets())
                    entries.Add(new PackEntry(6, kv.Key, kv.Value));
            }
        }

        static void AppendOptionMeta(List<PackEntry> entries, string prefix, ThemePlugin plugin, Preferences prefs)
        {
            Dictionary<string, string> saved = null;
            if (prefs != null && prefs.ThemeOptions != null)
                prefs.ThemeOptions.TryGetValue(plugin.Id, out saved);
            foreach (var opt in plugin.Options)
            {
                string val = opt.Value(saved);
                AddMeta(entries, prefix + opt.Key, val ?? "");
            }
        }

        static void AddPaletteMeta(List<PackEntry> entries, string prefix, Dictionary<string, string> pal)
        {
            if (pal == null) return;
            foreach (var kv in pal)
            {
                string key = kv.Key.ToLowerInvariant();
                if (key == "card") key = "background";
                else if (key == "candidateedge") key = "line";
                else if (key == "cardgradient") key = "background_gradient";
                else if (key == "waves") key = "background_waves";
                else if (key == "canvasgradient") key = "canvas_gradient";
                AddMeta(entries, prefix + "." + key, kv.Value ?? "");
            }
        }

        struct PackEntry
        {
            public uint Kind;
            public string Name;
            public byte[] Data;
            public PackEntry(uint kind, string name, byte[] data)
            {
                Kind = kind; Name = name ?? ""; Data = data ?? new byte[0];
            }
        }

        static void AddMeta(List<PackEntry> entries, string key, string value)
        {
            entries.Add(new PackEntry(1, key, Encoding.UTF8.GetBytes(value ?? "")));
        }

        static byte[] EncodePack(List<PackEntry> entries)
        {
            using (var ms = new MemoryStream())
            using (var bw = new BinaryWriter(ms, Encoding.UTF8))
            {
                bw.Write(0x4B545046u); // "FPTK"
                bw.Write(1u);          // version
                bw.Write(0u);          // flags
                bw.Write((uint)entries.Count);
                foreach (var e in entries)
                {
                    byte[] nameBytes = Encoding.UTF8.GetBytes(e.Name);
                    bw.Write(e.Kind);
                    bw.Write((uint)nameBytes.Length);
                    bw.Write((uint)e.Data.Length);
                    bw.Write(nameBytes);
                    bw.Write(e.Data);
                }
                bw.Flush();
                return ms.ToArray();
            }
        }

        // Fill any omitted non-core brush keys so community authors only need to specify
        // a handful of colors (e.g. card, ink, soft, accent, tint) if they want a simple theme.
        internal static void FillDerivedPaletteColors(Dictionary<string, string> palette, bool dark)
        {
            var fallback = Preferences.BuiltInPalette("Green", dark);
            string card = GetOr(palette, "Card", fallback["Card"]);
            string ink = GetOr(palette, "Ink", fallback["Ink"]);
            string soft = GetOr(palette, "Soft", fallback["Soft"]);
            string accent = GetOr(palette, "Accent", fallback["Accent"]);
            string tint = GetOr(palette, "Tint", BlendHex(card, accent, dark ? 0.22 : 0.14));
            string canvas = GetOr(palette, "Canvas", BlendHex(card, dark ? "#000000" : "#E8E8E4", dark ? 0.18 : 0.04));
            string line = GetOr(palette, "Line", BlendHex(card, ink, dark ? 0.18 : 0.14));
            string onAccent = GetOr(palette, "OnAccent", RelativeLuminance(accent) > 0.45 ? "#141414" : "#FFFFFF");
            string stage = GetOr(palette, "Stage", BlendHex(canvas, accent, dark ? 0.12 : 0.08));
            string gridDot = GetOr(palette, "GridDot", BlendHex(stage, ink, dark ? 0.20 : 0.16));
            string rail = GetOr(palette, "Rail", dark ? BlendHex(canvas, "#000000", 0.30) : BlendHex(accent, "#000000", 0.35));
            string railOn = GetOr(palette, "RailOn", "#F4F6F8");
            string railSoft = GetOr(palette, "RailSoft", BlendHex(rail, railOn, 0.65));
            string railActive = GetOr(palette, "RailActive", BlendHex(rail, accent, 0.28));
            string railMark = GetOr(palette, "RailMark", BlendHex(accent, "#FFFFFF", 0.45));
            string candidateEdge = GetOr(palette, "CandidateEdge", BlendHex(card, accent, dark ? 0.48 : 0.45));
            string mark = GetOr(palette, "Mark", BlendHex(accent, ink, 0.15));

            SetIfMissing(palette, "Card", card);
            SetIfMissing(palette, "Ink", ink);
            SetIfMissing(palette, "Soft", soft);
            SetIfMissing(palette, "Accent", accent);
            SetIfMissing(palette, "Tint", tint);
            SetIfMissing(palette, "Canvas", canvas);
            SetIfMissing(palette, "Line", line);
            SetIfMissing(palette, "OnAccent", onAccent);
            SetIfMissing(palette, "Stage", stage);
            SetIfMissing(palette, "GridDot", gridDot);
            SetIfMissing(palette, "Rail", rail);
            SetIfMissing(palette, "RailOn", railOn);
            SetIfMissing(palette, "RailSoft", railSoft);
            SetIfMissing(palette, "RailActive", railActive);
            SetIfMissing(palette, "RailMark", railMark);
            SetIfMissing(palette, "CandidateEdge", candidateEdge);
            SetIfMissing(palette, "Mark", mark);
        }

        static string GetOr(Dictionary<string, string> dict, string key, string fallback)
        {
            string val;
            return dict.TryGetValue(key, out val) && !String.IsNullOrWhiteSpace(val) ? val : fallback;
        }

        static void SetIfMissing(Dictionary<string, string> dict, string key, string value)
        {
            string existing;
            if (!dict.TryGetValue(key, out existing) || String.IsNullOrWhiteSpace(existing))
                dict[key] = value;
        }

        static bool TryParseRgb(string hex, out int r, out int g, out int b)
        {
            r = g = b = 0;
            if (String.IsNullOrEmpty(hex) || hex[0] != '#') return false;
            string s = hex.Length == 9 ? hex.Substring(3) : hex.Length == 7 ? hex.Substring(1) : null;
            if (s == null) return false;
            return Int32.TryParse(s.Substring(0, 2), NumberStyles.HexNumber, CultureInfo.InvariantCulture, out r) &&
                   Int32.TryParse(s.Substring(2, 2), NumberStyles.HexNumber, CultureInfo.InvariantCulture, out g) &&
                   Int32.TryParse(s.Substring(4, 2), NumberStyles.HexNumber, CultureInfo.InvariantCulture, out b);
        }

        static string BlendHex(string a, string b, double t)
        {
            int r1, g1, b1, r2, g2, b2;
            if (!TryParseRgb(a, out r1, out g1, out b1) || !TryParseRgb(b, out r2, out g2, out b2))
                return a;
            int r = (int)Math.Round(r1 + (r2 - r1) * t);
            int g = (int)Math.Round(g1 + (g2 - g1) * t);
            int bl = (int)Math.Round(b1 + (b2 - b1) * t);
            return String.Format(CultureInfo.InvariantCulture, "#{0:X2}{1:X2}{2:X2}",
                Math.Max(0, Math.Min(255, r)), Math.Max(0, Math.Min(255, g)), Math.Max(0, Math.Min(255, bl)));
        }

        static double RelativeLuminance(string hex)
        {
            int r, g, b;
            if (!TryParseRgb(hex, out r, out g, out b)) return 0.5;
            return (0.2126 * r + 0.7152 * g + 0.0722 * b) / 255.0;
        }

        static bool ParsePaletteDict(Dictionary<string, object> parent, string sectionKey, bool dark,
            Dictionary<string, string> target, out string error)
        {
            error = "";
            object obj;
            if (!parent.TryGetValue(sectionKey, out obj) || obj == null) return true;
            var dict = obj as Dictionary<string, object>;
            if (dict == null) { error = "Palette '" + sectionKey + "' must be an object."; return false; }
            foreach (var kv in dict)
            {
                string canonical;
                if (!PaletteKeyMap.TryGetValue(kv.Key, out canonical)) continue;
                if (canonical == "CanvasGradient" || canonical == "CardGradient" || canonical == "Waves")
                {
                    var list = new List<string>();
                    if (kv.Value is string)
                    {
                        foreach (string s in ((string)kv.Value).Split(','))
                            if (!String.IsNullOrWhiteSpace(s)) list.Add(s.Trim());
                    }
                    else if (kv.Value is System.Collections.IEnumerable)
                    {
                        foreach (object item in (System.Collections.IEnumerable)kv.Value)
                            if (item is string && !String.IsNullOrWhiteSpace((string)item))
                                list.Add(((string)item).Trim());
                    }
                    foreach (string c in list)
                    {
                        if (!IsValidHexColor(c))
                        {
                            error = "Invalid hex color '" + c + "' in " + sectionKey + "." + kv.Key;
                            return false;
                        }
                    }
                    if (list.Count > 0) target[canonical] = String.Join(",", list);
                }
                else
                {
                    string val = (kv.Value as string ?? "").Trim();
                    if (!IsValidHexColor(val))
                    {
                        error = "Invalid hex color '" + val + "' in " + sectionKey + "." + kv.Key;
                        return false;
                    }
                    target[canonical] = val.ToUpperInvariant();
                }
            }
            return true;
        }

        static string[] ReadHexArray(Dictionary<string, object> dict, string key)
        {
            object obj;
            if (!dict.TryGetValue(key, out obj) || obj == null) return null;
            var list = new List<string>();
            if (obj is string)
            {
                foreach (string s in ((string)obj).Split(','))
                    if (IsValidHexColor(s)) list.Add(s.Trim());
            }
            else if (obj is System.Collections.IEnumerable)
            {
                foreach (object item in (System.Collections.IEnumerable)obj)
                {
                    string s = item as string;
                    if (IsValidHexColor(s)) list.Add(s.Trim());
                }
            }
            return list.Count > 0 ? list.ToArray() : null;
        }

        static Dictionary<string, string> ReadLocalizedMap(Dictionary<string, object> dict, string key)
        {
            var map = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
            object obj;
            if (!dict.TryGetValue(key, out obj) || obj == null) return map;
            if (obj is string)
            {
                map["en"] = ((string)obj).Trim();
                return map;
            }
            var sub = obj as Dictionary<string, object>;
            if (sub != null)
            {
                foreach (var kv in sub)
                    if (kv.Value is string)
                        map[kv.Key] = ((string)kv.Value).Trim();
            }
            return map;
        }

        static string ReadString(Dictionary<string, object> dict, string key, string fallback)
        {
            object obj;
            return dict.TryGetValue(key, out obj) && obj is string ? (string)obj : fallback;
        }

        static int ReadInt(Dictionary<string, object> dict, string key, int fallback)
        {
            object obj;
            if (!dict.TryGetValue(key, out obj) || obj == null) return fallback;
            try { return Convert.ToInt32(obj, CultureInfo.InvariantCulture); }
            catch { return fallback; }
        }

        static double ReadDouble(Dictionary<string, object> dict, string key, double fallback)
        {
            object obj;
            if (!dict.TryGetValue(key, out obj) || obj == null) return fallback;
            try { return Convert.ToDouble(obj, CultureInfo.InvariantCulture); }
            catch { return fallback; }
        }

        static bool ReadBool(Dictionary<string, object> dict, string key, bool fallback)
        {
            object obj;
            if (!dict.TryGetValue(key, out obj) || obj == null) return fallback;
            if (obj is bool) return (bool)obj;
            try { return Convert.ToInt32(obj, CultureInfo.InvariantCulture) != 0; }
            catch { return fallback; }
        }

        static double Clamp(double v, double min, double max)
        {
            return v < min ? min : (v > max ? max : v);
        }
    }
}
