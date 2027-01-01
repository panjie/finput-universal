using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text;
using System.Text.RegularExpressions;
using System.Web.Script.Serialization;

namespace Finput
{
    internal sealed class PageKeyFormatException : FormatException
    {
        internal PageKeyFormatException(string message) : base(message) { }
    }

    internal sealed class CustomWordFormatException : FormatException
    {
        internal int LineNumber { get; private set; }
        internal CustomWordFormatException(int lineNumber = 0) : base("Invalid word entry")
        {
            LineNumber = lineNumber;
        }
    }

    internal sealed class CustomWordLimitException : Exception
    {
        internal CustomWordLimitException() : base("Custom word limit exceeded") { }
    }

    public sealed class Preferences
    {
        internal const string DefaultCandidateFont = "Noto Sans SC Light";
        internal const int DefaultCandidateFontSize = 12;
        internal const int MinCandidateFontSize = 9, MaxCandidateFontSize = 20;
        internal const string DefaultImmersiveFont = "Noto Serif SC";
        internal const int DefaultImmersiveFontSize = 22;
        internal const int MinImmersiveFontSize = 14, MaxImmersiveFontSize = 40;
        internal const string DefaultPrevPage = "[", DefaultNextPage = "]";
        internal const string DefaultSwitchKey = "Caps Lock";
        public string UiLanguage = "System", Theme = "System", ColorScheme = "Green",
            CandidateFont = DefaultCandidateFont;
        // "" = auto (activate scheduled effect plugins on matching dates), "None" = explicitly off,
        // or an installed effect plugin ID (e.g. "effect-sakura").
        public string EffectId = "";
        public Dictionary<string, Dictionary<string, string>> ThemeOptions =
            new Dictionary<string, Dictionary<string, string>>(StringComparer.OrdinalIgnoreCase);
        // Zero keeps the fixed selection. Positive seeds are shared with native/common.hpp.
        public int ColorSeed, EffectSeed;
        internal static int LocalHour
        {
            get { return (int)((DateTime.Now.Ticks - new DateTime(1601, 1, 1).Ticks) / TimeSpan.TicksPerHour); }
        }

        static int Draw(int seed, int hour, int count)
        {
            if (count <= 1) return 0;
            unchecked {
                uint x = (uint)seed + (uint)hour * 0x9e3779b9u;
                x = (x ^ (x >> 16)) * 0x7feb352du;
                x = (x ^ (x >> 15)) * 0x846ca68bu;
                return (int)((x ^ (x >> 16)) % (uint)count);
            }
        }

        // Even hours are independent. Odd hours exclude both adjacent draws,
        // so a restart needs no history to reproduce the same result.
        internal static int HourlyIndex(int seed, int hour, int count)
        {
            if (count <= 1) return 0;
            if (count == 2) return Draw(seed, hour, 2);
            if ((hour & 1) == 0) return Draw(seed, hour, count);
            int a = Draw(seed, hour - 1, count), b = Draw(seed, hour + 1, count);
            int index = Draw(seed, hour, count - (a == b ? 1 : 2));
            if (index >= Math.Min(a, b)) index++;
            if (a != b && index >= Math.Max(a, b)) index++;
            return index;
        }

        internal Dictionary<string, string> OptionsFor(string id)
        {
            Dictionary<string, string> saved;
            return ThemeOptions != null && ThemeOptions.TryGetValue(id, out saved) ? saved : null;
        }

        internal string EffectiveColorInCatalog(int hour, ThemeCatalog catalog)
        {
            return ColorSeed > 0 ? ColorSchemes[HourlyIndex(ColorSeed, hour, ColorSchemes.Length)] : NormalizeColorSchemeInCatalog(ColorScheme, catalog);
        }
        public string PrevPage = DefaultPrevPage, NextPage = DefaultNextPage, CustomWords = "";
        // The key that switches between the Chinese and Japanese schemas.
        public string Hotkey = DefaultSwitchKey;
        // Optional config-file-only custom switch shortcut (e.g. "Ctrl+;", "Ctrl+Space",
        // "Ctrl+Shift+J", "F8"). When valid, overrides Hotkey without altering the UI presets.
        public string CustomHotkey = "";
        public string LuaHotkeys = ""; // Explicit, space-separated shortcuts reserved for on_key.
        public string InputLanguages = "both";
        public string DefaultInputLanguage = "system";
        public Dictionary<string, string> CustomWordVersions = new Dictionary<string, string>();
        public Dictionary<string, string> AppInputModes = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase) {
            { "WindowsTerminal.exe", "en" }, { "OpenConsole.exe", "en" },
            { "conhost.exe", "en" }, { "mintty.exe", "en" }
        };
        public int PageSize = 5, CandidateLines = 1;
        public int CandidateFontSize = DefaultCandidateFontSize;
        public bool Horizontal = true, Emoji, Retroflex, InitialNL, Nasal;
        public bool JapaneseFuzzyVoicing, JapaneseFuzzyLongVowel, JapaneseFuzzyGeminate, JapaneseFuzzyYoon;
        public bool ChineseDirectSymbols = true, JapaneseDirectSymbols;
        public bool JapaneseDirectSelect, AutoPairSymbols, ContinuousPunctuation = true;
        public bool VvRawMode = true;
        public bool CandidateRerank = true, PersonalLearning = true;
        public bool Association = true, NumericAssociation;
        public bool VoiceEnabled;
        public string VoiceHoldKey = "Right Alt", VoiceToggleKey = "Ctrl+Alt+Space",
            VoiceLanguage = "auto", VoiceOutputMode = "segment", VoiceOverlayPosition = "bottom";
        public int VoiceIdleUnloadMinutes = 10;
        public bool VoiceShowPreview = true;
        public bool VoiceSoundCue = true;
        public bool VoicePostProcess = true;
        public bool VoiceCommands = true;
        public bool ImmersiveEnabled = true;
        public string ImmersiveFont = DefaultImmersiveFont;
        public int ImmersiveFontSize = DefaultImmersiveFontSize;

        internal Preferences Copy() { return (Preferences)MemberwiseClone(); }

        internal const int MaxAppInputModes = 64;
        static readonly char[] InvalidAppNameChars = Path.GetInvalidFileNameChars();
        internal static readonly int[] Counts = { 3, 5, 7, 9 };
        internal static readonly int[] LineCounts = { 1, 2, 3 };
        internal static readonly string[] SwitchKeys = { "Caps Lock", "Alt+Shift", "Ctrl+J" };
        internal static readonly string[] VoiceHoldKeys =
            { "Right Alt", "Right Ctrl", "F9", "F10", "None" };
        internal static readonly string[] VoiceToggleKeys =
            { "Ctrl+Alt+Space", "Ctrl+Shift+Space", "Alt+Shift+Space", "F9", "F10", "None" };
        internal static readonly string[] VoiceLanguages =
            { "auto", "follow", "zh", "ja", "en" };
        internal static readonly string[] VoiceOutputModes = { "live", "segment", "final" };
        internal static readonly string[] VoicePositions =
            { "bottom", "top" };
        internal static readonly int[] VoiceIdleMinutes =
            { 5, 10, 30, 0 };
        // PageKeys and RimeKeys line up. A hyphen is left out on purpose: it types
        // a Japanese long vowel, so it must extend a reading instead of paging.
        internal static readonly string[] PageKeys =
            { ",", ".", "[", "]", "=", "Page Up", "Page Down", "Ctrl+Left", "Ctrl+Right" };
        static readonly string[] RimeKeys = { "comma", "period", "bracketleft", "bracketright",
            "equal", "Page_Up", "Page_Down", "Control+Left", "Control+Right" };
        internal static readonly string[] ColorSchemes =
            { "Green", "Indigo", "Wisteria", "Sakura", "Amber", "Ink" };
        // The settings window and the candidate window read these brushes by name.
        internal static readonly string[] BrushKeys = (
            "Canvas Ink Card Soft Accent OnAccent Line Tint Stage GridDot " +
            "Rail RailOn RailSoft RailActive RailMark CandidateEdge Mark").Split();
        // Each palette names its colors with the keys in BrushKeys, dark colors first.
        static readonly Dictionary<string, string[]> Palettes =
            new Dictionary<string, string[]> {
            { "Indigo", new[] {
                "Canvas=#151B24 Ink=#EAEFF7 Card=#1D2634 Soft=#A5B4C9 Accent=#9DC2F5 " +
                "OnAccent=#13233A Line=#314054 Tint=#2A3C54 Stage=#1F2C3D GridDot=#344963 " +
                "Rail=#0F1622 RailOn=#EEF3FA RailSoft=#9EB0C8 RailActive=#24354C " +
                "RailMark=#BBD6FA CandidateEdge=#7A93B5 Mark=#8FB2E0",
                "Canvas=#F6F8FB Ink=#182436 Card=#FFFFFF Soft=#59687D Accent=#274E8E " +
                "OnAccent=#FFFFFF Line=#DCE3EE Tint=#E4EDF9 Stage=#EBF1F9 GridDot=#CBD8EA " +
                "Rail=#182842 RailOn=#EFF4FB RailSoft=#AEBFD7 RailActive=#2B4166 " +
                "RailMark=#BBD6FA CandidateEdge=#7B91AE Mark=#4C70A8",
            } },
            { "Wisteria", new[] {
                "Canvas=#181722 Ink=#EFEDF8 Card=#222030 Soft=#B0ABC7 Accent=#C5B5F5 " +
                "OnAccent=#221A3D Line=#3A364F Tint=#35304F Stage=#252336 GridDot=#3F3B59 " +
                "Rail=#12111B RailOn=#F3F1FA RailSoft=#ABA5C4 RailActive=#2E2A44 " +
                "RailMark=#D9CEFA CandidateEdge=#8F87B2 Mark=#A99CE0",
                "Canvas=#F8F7FB Ink=#231E36 Card=#FFFFFF Soft=#665F7D Accent=#5B4899 " +
                "OnAccent=#FFFFFF Line=#E2DFEE Tint=#ECE8F8 Stage=#F0EDF9 GridDot=#D5CEEA " +
                "Rail=#27203F RailOn=#F4F2FA RailSoft=#BDB5D6 RailActive=#3D345E " +
                "RailMark=#D9CEFA CandidateEdge=#8D84AE Mark=#7765B3",
            } },
            { "Sakura", new[] {
                "Canvas=#231820 Ink=#F9EDF5 Card=#30212B Soft=#CDB1C2 Accent=#FF9DCE " +
                "OnAccent=#431330 Line=#533749 Tint=#542A44 Stage=#352333 GridDot=#604057 " +
                "Rail=#1B1219 RailOn=#FBF0F7 RailSoft=#C2A6B7 RailActive=#48263E " +
                "RailMark=#FFC6E3 CandidateEdge=#A97898 Mark=#F392C5",
                "Canvas=#FFF7FB Ink=#341B2C Card=#FFFFFF Soft=#775668 Accent=#B8327B " +
                "OnAccent=#FFFFFF Line=#F1DCE8 Tint=#FBE1EF Stage=#FBEAF3 GridDot=#EBC6DA " +
                "Rail=#402039 RailOn=#FFF2F9 RailSoft=#E1B7D1 RailActive=#603553 " +
                "RailMark=#FFC6E3 CandidateEdge=#AC7897 Mark=#AF467F",
            } },
            { "Amber", new[] {
                "Canvas=#1B1815 Ink=#F3EFE8 Card=#25211C Soft=#B8ACA0 Accent=#EFC07D " +
                "OnAccent=#30210E Line=#3E372F Tint=#3F3122 Stage=#29241E GridDot=#473E34 " +
                "Rail=#13110F RailOn=#F6F1EA RailSoft=#B5A89A RailActive=#342B21 " +
                "RailMark=#F7D8A3 CandidateEdge=#A18C73 Mark=#D6A86B",
                "Canvas=#FAF8F4 Ink=#2B2219 Card=#FFFFFF Soft=#736558 Accent=#A14F16 " +
                "OnAccent=#FFFFFF Line=#EAE2D7 Tint=#F5EAE0 Stage=#F5EFE6 GridDot=#DFD2C2 " +
                "Rail=#2F2217 RailOn=#FAF3EB RailSoft=#CCB9A6 RailActive=#4A3625 " +
                "RailMark=#F7D8A3 CandidateEdge=#AB9177 Mark=#B26D38",
            } },
            { "Ink", new[] {
                "Canvas=#1A1A18 Ink=#EDEAE4 Card=#232321 Soft=#A8A49C Accent=#D6C9B4 " +
                "OnAccent=#2A251F Line=#3A3833 Tint=#312D27 Stage=#292724 GridDot=#46423B " +
                "Rail=#121211 RailOn=#F4F1EB RailSoft=#A9A49B RailActive=#302D28 " +
                "RailMark=#D6EDAE CandidateEdge=#8B867C Mark=#C4B8A5",
                "Canvas=#FAF9F6 Ink=#25231F Card=#FFFFFF Soft=#6F6A62 Accent=#595046 " +
                "OnAccent=#FFFFFF Line=#E5E1DA Tint=#EFECE6 Stage=#F4F1EB GridDot=#D9D4CA " +
                "Rail=#2C2926 RailOn=#F7F4EE RailSoft=#BCB6AC RailActive=#403C37 " +
                "RailMark=#D6EDAE CandidateEdge=#9C968B Mark=#6E655A",
            } },
            { "Green", new[] {
                "Canvas=#17231F Ink=#EAF1E9 Card=#20322B Soft=#AEC2B4 Accent=#B8DCA4 " +
                "OnAccent=#173123 Line=#374A3F Tint=#304D3C Stage=#223B30 GridDot=#385443 " +
                "Rail=#10291E RailOn=#EDF5EB RailSoft=#A2BEAA RailActive=#2E4937 " +
                "RailMark=#D6EDAE CandidateEdge=#84A192 Mark=#99BB9F",
                "Canvas=#F8F8F4 Ink=#182D25 Card=#FFFFFF Soft=#5B7066 Accent=#195F48 " +
                "OnAccent=#FFFFFF Line=#DFE6DE Tint=#E4EFE7 Stage=#EAF1E7 GridDot=#CEDBCD " +
                "Rail=#18382D RailOn=#F0F6EE RailSoft=#B1CABB RailActive=#305341 " +
                "RailMark=#D6EDAE CandidateEdge=#7D9787 Mark=#5B846C",
            } },
        };

        internal static string NormalizeColorScheme(string scheme)
        {
            return NormalizeColorSchemeInCatalog(scheme, null);
        }

        internal static string NormalizeColorSchemeInCatalog(string scheme, ThemeCatalog catalog)
        {
            if (scheme == "Blue") return "Indigo";
            if (scheme == "Purple") return "Wisteria";
            if (scheme == "Orange") return "Amber";
            if (ColorSchemes.Contains(scheme)) return scheme;
            if (catalog != null && !String.IsNullOrEmpty(scheme) && catalog.FindTheme(scheme) != null)
                return catalog.FindTheme(scheme).Id;
            return "Green";
        }

        internal static Dictionary<string, string> BuiltInPalette(string scheme, bool dark)
        {
            scheme = NormalizeColorScheme(scheme);
            string[] pair = Palettes[scheme];
            var colors = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
            foreach (string color in pair[dark ? 0 : 1].Split(' '))
            {
                int equal = color.IndexOf('=');
                colors[color.Substring(0, equal)] = color.Substring(equal + 1);
            }
            return colors;
        }

        internal static Dictionary<string, string> PaletteInCatalog(string scheme, bool dark, int variantIndex, ThemeCatalog catalog)
        {
            if (catalog != null)
            {
                var plugin = catalog.FindTheme(scheme);
                if (plugin != null)
                    return plugin.ResolvePalette(dark, variantIndex);
            }
            return BuiltInPalette(scheme, dark);
        }

        // The candidate window reads INI keys named "background", "ink" and so on.
        static readonly string[] CandidateColorPairs = {
            "background=Card", "ink=Ink", "soft=Soft",
            "tint=Tint", "line=CandidateEdge", "mark=Mark", "accent=Accent" };
        static string CandidateColors(string prefix, Dictionary<string, string> palette)
        {
            var lines = new string[CandidateColorPairs.Length];
            for (int i = 0; i < lines.Length; ++i)
            {
                string[] pair = CandidateColorPairs[i].Split('=');
                lines[i] = prefix + "_" + pair[0] + "=" + palette[pair[1]];
            }
            return String.Join("\n", lines);
        }

        // Match each language's valid reading alphabet: Chinese uses letters
        // (including uppercase for mixed Chinese+English readings such as
        // woshiFNSTdepanjie) and internal apostrophes; Japanese also accepts
        // digits, hyphens and '_' (while still requiring at least one letter so
        // finput_words can look it up).
        static readonly Regex Word = new Regex(
            @"^((?:zh(?=\s+[A-Za-z](?:[A-Za-z']*[A-Za-z])?\s)|ja(?=\s+(?=[A-Za-z0-9'_-]{1,80}\s)(?=[A-Za-z0-9'_-]*[A-Za-z])[A-Za-z0-9'_-]+\s)))\s+([A-Za-z0-9'_-]{1,80})\s+(.+)$");
        internal static readonly Regex WordLine = new Regex(@"\r?\n");

        internal static Match MatchWord(string line)
        {
            var match = Word.Match(line.Trim());
            if (!match.Success) return match;
            string text = match.Groups[3].Value;
            int length = 0;
            for (int i = 0; i < text.Length; ++i)
            {
                var category = CharUnicodeInfo.GetUnicodeCategory(text, i);
                if (++length > 80 || category == UnicodeCategory.Control ||
                    category == UnicodeCategory.Format || category == UnicodeCategory.Surrogate ||
                    category == UnicodeCategory.PrivateUse || category == UnicodeCategory.OtherNotAssigned)
                    return Match.Empty;
                if (Char.IsHighSurrogate(text[i])) ++i;
            }
            return match;
        }

        internal static string WordKey(Match word)
        {
            return word.Groups[1].Value + "\t" + word.Groups[2].Value + "\t" +
                word.Groups[3].Value.Trim();
        }

        internal string WordVersion(string key)
        {
            string version;
            Guid id;
            return CustomWordVersions.TryGetValue(key, out version) &&
                Guid.TryParseExact(version, "N", out id) ? id.ToString("N") : "0";
        }

        static string PageKey(string key, bool strict = true)
        {
            string normalized = (key ?? "").Trim();
            if (normalized.StartsWith("control+", StringComparison.OrdinalIgnoreCase))
                normalized = "Ctrl+" + normalized.Substring(8);
            int index = Array.FindIndex(PageKeys, k => String.Equals(k, normalized,
                StringComparison.OrdinalIgnoreCase));
            if (index >= 0) return RimeKeys[index];
            string display, rime;
            if (TryParseCustomSwitchKey(normalized, out display, out rime)) return rime;
            if (!strict) return "";
            throw new PageKeyFormatException("Invalid page key");
        }

        // Older releases offered F6 and F8 as well, and stored Ctrl+J in its
        // librime spelling. Anything unrecognized falls back to Caps Lock.
        internal static string NormalizeSwitchKey(string key)
        {
            string normalized = (key ?? "").Trim();
            foreach (string candidate in SwitchKeys)
                if (String.Equals(candidate, normalized, StringComparison.OrdinalIgnoreCase))
                    return candidate;
            if (String.Equals(normalized, "Control+j", StringComparison.OrdinalIgnoreCase))
                return "Ctrl+J";
            if (String.Equals(normalized, "Shift+Alt", StringComparison.OrdinalIgnoreCase))
                return "Alt+Shift";
            return DefaultSwitchKey;
        }

        static readonly Dictionary<string, string[]> CustomNamedKeys =
            new Dictionary<string, string[]>(StringComparer.OrdinalIgnoreCase) {
            { "space",        new[] { "Space", "space" } },
            { "tab",          new[] { "Tab", "Tab" } },
            { ";",            new[] { ";", "semicolon" } },
            { "semicolon",    new[] { ";", "semicolon" } },
            { "`",            new[] { "`", "grave" } },
            { "grave",        new[] { "`", "grave" } },
            { ",",            new[] { ",", "comma" } },
            { "comma",        new[] { ",", "comma" } },
            { ".",            new[] { ".", "period" } },
            { "period",       new[] { ".", "period" } },
            { "/",            new[] { "/", "slash" } },
            { "slash",        new[] { "/", "slash" } },
            { "-",            new[] { "-", "minus" } },
            { "minus",        new[] { "-", "minus" } },
            { "=",            new[] { "=", "equal" } },
            { "equal",        new[] { "=", "equal" } },
            { "[",            new[] { "[", "bracketleft" } },
            { "bracketleft",  new[] { "[", "bracketleft" } },
            { "]",            new[] { "]", "bracketright" } },
            { "bracketright", new[] { "]", "bracketright" } },
            { "\\",           new[] { "\\", "backslash" } },
            { "backslash",    new[] { "\\", "backslash" } },
            { "'",            new[] { "'", "apostrophe" } },
            { "apostrophe",   new[] { "'", "apostrophe" } },
        };

        internal static bool TryParseCustomSwitchKey(string input, out string display, out string rimeKey)
        {
            display = "";
            rimeKey = "";
            string trimmed = (input ?? "").Trim();
            if (String.IsNullOrEmpty(trimmed) || trimmed.Length > 32) return false;
            bool ctrl = false, shift = false;
            string rest = trimmed;
            while (true)
            {
                if (rest.StartsWith("Ctrl+", StringComparison.OrdinalIgnoreCase))
                {
                    ctrl = true;
                    rest = rest.Substring(5);
                }
                else if (rest.StartsWith("Control+", StringComparison.OrdinalIgnoreCase))
                {
                    ctrl = true;
                    rest = rest.Substring(8);
                }
                else if (rest.StartsWith("Shift+", StringComparison.OrdinalIgnoreCase))
                {
                    shift = true;
                    rest = rest.Substring(6);
                }
                else break;
            }
            if (String.IsNullOrEmpty(rest)) return false;

            // Function keys F1..F12 (bare or with Ctrl / Ctrl+Shift)
            if ((rest.Length == 2 && (rest[0] == 'F' || rest[0] == 'f') && rest[1] >= '1' && rest[1] <= '9') ||
                (rest.Length == 3 && (rest[0] == 'F' || rest[0] == 'f') && rest[1] == '1' && rest[2] >= '0' && rest[2] <= '2'))
            {
                if (shift && !ctrl) return false;
                string fn = "F" + rest.Substring(1);
                display = (ctrl ? "Ctrl+" : "") + (shift ? "Shift+" : "") + fn;
                rimeKey = (shift ? "Shift+" : "") + (ctrl ? "Control+" : "") + fn;
                return true;
            }

            if (!ctrl) return false;

            // Letters: Ctrl+A..Z or Ctrl+Shift+A..Z
            if (rest.Length == 1 && ((rest[0] >= 'a' && rest[0] <= 'z') || (rest[0] >= 'A' && rest[0] <= 'Z')))
            {
                char upper = Char.ToUpperInvariant(rest[0]);
                char lower = Char.ToLowerInvariant(rest[0]);
                display = "Ctrl+" + (shift ? "Shift+" : "") + upper;
                rimeKey = shift ? ("Shift+Control+" + upper) : ("Control+" + lower);
                return true;
            }

            // Digits: Ctrl+0..9 (unshifted only; Shift+digit shifts to punctuation on US layouts)
            if (!shift && rest.Length == 1 && rest[0] >= '0' && rest[0] <= '9')
            {
                display = "Ctrl+" + rest;
                rimeKey = "Control+" + rest;
                return true;
            }

            // Named punctuation / Space / Tab (unshifted Ctrl+key)
            string[] named;
            if (!shift && CustomNamedKeys.TryGetValue(rest, out named))
            {
                display = "Ctrl+" + named[0];
                rimeKey = "Control+" + named[1];
                return true;
            }
            return false;
        }

        internal static string NormalizeCustomSwitchKey(string key)
        {
            string display, rime;
            return TryParseCustomSwitchKey(key, out display, out rime) ? display : "";
        }

        internal void NormalizeSwitchKey()
        {
            Hotkey = NormalizeSwitchKey(Hotkey);
            CustomHotkey = NormalizeCustomSwitchKey(CustomHotkey);
        }

        internal string EffectiveSwitchKeyDisplay
        {
            get
            {
                string display, rime;
                return TryParseCustomSwitchKey(CustomHotkey, out display, out rime) ? display : Hotkey;
            }
        }

        // The TIP sends F13 to Rime for Caps Lock and Alt+Shift gestures.
        string SwitchKeyRime
        {
            get
            {
                string display, rime;
                if (TryParseCustomSwitchKey(CustomHotkey, out display, out rime))
                    return rime;
                return Hotkey == "Ctrl+J" ? "Control+j" : "F13";
            }
        }

        string AppearanceLanguageKey
        {
            get
            {
                string rime = SwitchKeyRime;
                return rime == "F13" ? "" : rime;
            }
        }

        internal static int NormalizeCandidateFontSize(int size)
        {
            return size >= MinCandidateFontSize && size <= MaxCandidateFontSize ? size : DefaultCandidateFontSize;
        }

        internal static string NormalizeImmersiveFont(string font)
        {
            string trimmed = (font ?? "").Trim();
            if (String.IsNullOrWhiteSpace(trimmed) || trimmed.Length >= 64 || trimmed.Any(Char.IsControl))
                return DefaultImmersiveFont;
            return trimmed;
        }

        internal static int NormalizeImmersiveFontSize(int size)
        {
            return size >= MinImmersiveFontSize && size <= MaxImmersiveFontSize ? size : DefaultImmersiveFontSize;
        }

        internal void NormalizeImmersiveSettings()
        {
            ImmersiveFont = NormalizeImmersiveFont(ImmersiveFont);
            ImmersiveFontSize = NormalizeImmersiveFontSize(ImmersiveFontSize);
        }

        public string BuildYaml()
        {
            string prev = PageKey(PrevPage), next = PageKey(NextPage);
            string key = SwitchKeyRime;
            if (!Counts.Contains(PageSize) || !LineCounts.Contains(CandidateLines))
                throw new FormatException("Invalid candidate layout");
            if (prev == next || prev == key || next == key)
                throw new PageKeyFormatException("Conflicting page key");

            var words = new List<Match>();
            foreach (string line in WordLine.Split(CustomWords ?? ""))
            {
                if (String.IsNullOrWhiteSpace(line)) continue;
                var match = MatchWord(line);
                if (!match.Success) throw new CustomWordFormatException();
                words.Add(match);
            }

            // Bind only the active switch key: F13 for the TIP's Caps Lock or
            // Alt+Shift gesture, or Control+j when Ctrl+J is selected. Leaving
            // F13 bound under Ctrl+J lets older loaded TIP DLLs keep switching
            // on Caps Lock.
            string switchKey = SwitchKeyRime;
            string ChineseSwitch = "    - {when: always, accept: " + switchKey + ", select: finput_ja}";
            string JapaneseSwitch = "    - {when: always, accept: " + switchKey + ", select: finput_zh}";
            var lines = new List<string> {
                "common:",
                "  finput_page/prev: " + prev, "  finput_page/next: " + next,
                "  menu/page_size: " + PageSize * CandidateLines,
                "  ascii_composer/switch_key/Shift_L: commit_text",
                "  ascii_composer/switch_key/Shift_R: commit_text",
                "  finput/learning: " + (PersonalLearning ? "true" : "false"),
                "  translator/enable_user_dict: " + (PersonalLearning ? "true" : "false"),
                "  finput/rerank: " + (CandidateRerank ? "true" : "false"),
                "  finput/associate: " + (Association ? "true" : "false"),
                "  finput/numeric: " + (NumericAssociation ? "true" : "false"),
                "  finput/vv_raw_mode: " + (VvRawMode ? "true" : "false"),
                "  finput/continuous_punctuation: " + (ContinuousPunctuation ? "true" : "false"),
                "  finput/auto_pair_symbols: " + (AutoPairSymbols ? "true" : "false"),
                "chinese:", WordPatch(words, "zh"),
                "  finput/direct_symbols: " + (ChineseDirectSymbols ? "true" : "false"),
                "  key_binder/bindings/+:",
                ChineseSwitch,
                "  speller/algebra:", "    __patch:"
            };
            if (Retroflex) lines.Add("        - pinyin:/zh_z_bufen");
            if (InitialNL) lines.Add("        - pinyin:/n_l_bufen");
            if (Nasal) lines.Add("        - pinyin:/en_eng_bufen");
            lines.AddRange(new[] {
                "        - pinyin:/abbreviation", "        - pinyin:/spelling_correction",
                "        - pinyin:/key_correction", "japanese:", WordPatch(words, "ja"),
                "  finput/direct_symbols: " + (JapaneseDirectSymbols ? "true" : "false"),
                "  key_binder/bindings:",
                JapaneseSwitch,
                "  finput/ja_fuzzy_voicing: " + (JapaneseFuzzyVoicing ? "true" : "false"),
                "  finput/ja_fuzzy_long_vowel: " + (JapaneseFuzzyLongVowel ? "true" : "false"),
                "  finput/ja_fuzzy_geminate: " + (JapaneseFuzzyGeminate ? "true" : "false"),
                "  finput/ja_fuzzy_yoon: " + (JapaneseFuzzyYoon ? "true" : "false"),
                "  finput/ja_direct_select: " + (JapaneseDirectSelect ? "true" : "false")
            });
            return String.Join("\n", lines);
        }

        string WordPatch(IEnumerable<Match> words, string language)
        {
            var groups = words.Where(m => m.Groups[1].Value == language)
                .GroupBy(m => m.Groups[2].Value);
            var lines = new List<string>();
            foreach (var group in groups)
            {
                lines.Add("  finput_words/" + group.Key + ": [" + String.Join(", ",
                    group.Select(m => "'" + m.Groups[3].Value.Trim().Replace("'", "''") + "'")) +
                    "]");
                var versions = group.Select(m => WordVersion(WordKey(m))).ToArray();
                if (versions.Any(v => v != "0"))
                    lines.Add("  finput_word_versions/" + group.Key + ": [" +
                        String.Join(", ", versions.Select(v => "'" + v + "'")) + "]");
            }
            return String.Join("\n", lines);
        }

        internal static bool IsAppExecutable(string name)
        {
            return name != null && name.Length > 4 && name.Length <= 255 &&
                name.EndsWith(".exe", StringComparison.OrdinalIgnoreCase) &&
                name.IndexOfAny(InvalidAppNameChars) < 0;
        }

        static bool IsInputLanguage(string value)
        {
            return value == "zh" || value == "ja" || value == "en";
        }

        internal void NormalizeInputModes()
        {
            if (InputLanguages != "both" && InputLanguages != "zh" && InputLanguages != "ja")
                InputLanguages = "both";
            if (!IsInputLanguage(DefaultInputLanguage))
                DefaultInputLanguage = "system";
            if (InputLanguages == "zh" && DefaultInputLanguage == "ja")
                DefaultInputLanguage = "zh";
            else if (InputLanguages == "ja" && DefaultInputLanguage == "zh")
                DefaultInputLanguage = "ja";
            var normalized = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
            if (AppInputModes != null)
                foreach (var rule in AppInputModes)
                {
                    if (normalized.Count == MaxAppInputModes) break;
                    string name = rule.Key.Trim();
                    if (IsAppExecutable(name) && IsInputLanguage(rule.Value))
                        normalized[name] = rule.Value;
                }
            AppInputModes = normalized;
        }

        static readonly string[] ExtraVoiceHoldKeys =
            { "Left Alt", "Left Ctrl", "Scroll Lock", "Pause", "Insert" };

        internal static string NormalizeVoiceHoldKey(string key)
        {
            string trimmed = (key ?? "").Trim();
            foreach (string preset in VoiceHoldKeys)
                if (String.Equals(preset, trimmed, StringComparison.OrdinalIgnoreCase))
                    return preset;
            foreach (string extra in ExtraVoiceHoldKeys)
                if (String.Equals(extra, trimmed, StringComparison.OrdinalIgnoreCase))
                    return extra;
            if ((trimmed.Length == 2 && (trimmed[0] == 'F' || trimmed[0] == 'f') && trimmed[1] >= '1' && trimmed[1] <= '9') ||
                (trimmed.Length == 3 && (trimmed[0] == 'F' || trimmed[0] == 'f') && trimmed[1] == '1' && trimmed[2] >= '0' && trimmed[2] <= '2'))
                return "F" + trimmed.Substring(1);
            return "Right Alt";
        }

        internal static string NormalizeVoiceToggleKey(string key)
        {
            string trimmed = (key ?? "").Trim();
            foreach (string preset in VoiceToggleKeys)
                if (String.Equals(preset, trimmed, StringComparison.OrdinalIgnoreCase))
                    return preset;
            if (String.IsNullOrEmpty(trimmed) || trimmed.Length > 32)
                return "Ctrl+Alt+Space";
            bool ctrl = false, alt = false, shift = false;
            string rest = trimmed;
            while (true)
            {
                if (rest.StartsWith("Ctrl+", StringComparison.OrdinalIgnoreCase)) { ctrl = true; rest = rest.Substring(5); }
                else if (rest.StartsWith("Control+", StringComparison.OrdinalIgnoreCase)) { ctrl = true; rest = rest.Substring(8); }
                else if (rest.StartsWith("Alt+", StringComparison.OrdinalIgnoreCase)) { alt = true; rest = rest.Substring(4); }
                else if (rest.StartsWith("Shift+", StringComparison.OrdinalIgnoreCase)) { shift = true; rest = rest.Substring(6); }
                else break;
            }
            if (String.IsNullOrEmpty(rest) || (!ctrl && !alt && shift))
                return "Ctrl+Alt+Space";
            string main = null;
            if ((rest.Length == 2 && (rest[0] == 'F' || rest[0] == 'f') && rest[1] >= '1' && rest[1] <= '9') ||
                (rest.Length == 3 && (rest[0] == 'F' || rest[0] == 'f') && rest[1] == '1' && rest[2] >= '0' && rest[2] <= '2'))
                main = "F" + rest.Substring(1);
            else if (ctrl || alt)
            {
                if (String.Equals(rest, "Space", StringComparison.OrdinalIgnoreCase)) main = "Space";
                else if (rest.Length == 1 && ((rest[0] >= 'a' && rest[0] <= 'z') || (rest[0] >= 'A' && rest[0] <= 'Z')))
                    main = Char.ToUpperInvariant(rest[0]).ToString();
                else if (rest.Length == 1 && rest[0] >= '0' && rest[0] <= '9')
                    main = rest;
            }
            if (main == null) return "Ctrl+Alt+Space";
            return (ctrl ? "Ctrl+" : "") + (alt ? "Alt+" : "") + (shift ? "Shift+" : "") + main;
        }

        internal void NormalizeVoiceSettings()
        {
            VoiceHoldKey = NormalizeVoiceHoldKey(VoiceHoldKey);
            VoiceToggleKey = NormalizeVoiceToggleKey(VoiceToggleKey);
            if (VoiceHoldKey != "None" && String.Equals(VoiceHoldKey, VoiceToggleKey, StringComparison.OrdinalIgnoreCase))
                VoiceToggleKey = "None";
            if (!VoiceOutputModes.Contains(VoiceOutputMode)) VoiceOutputMode = "segment";
            if (!VoiceLanguages.Contains(VoiceLanguage)) VoiceLanguage = "auto";
            if (!VoicePositions.Contains(VoiceOverlayPosition)) VoiceOverlayPosition = "bottom";
            if (!VoiceIdleMinutes.Contains(VoiceIdleUnloadMinutes)) VoiceIdleUnloadMinutes = 10;
        }

        internal IEnumerable<string> ThemeColors(ThemePlugin plugin)
        {
            var saved = OptionsFor(plugin.Id);
            int variant = plugin.Selection("variant", saved);
            foreach (bool dark in new[] { false, true })
            {
                string prefix = dark ? "dark" : "light";
                var palette = plugin.ResolvePalette(dark, variant);
                yield return CandidateColors(prefix, palette);
                string gradient, waves;
                if (palette.TryGetValue("CardGradient", out gradient) && !String.IsNullOrEmpty(gradient))
                    yield return prefix + "_background_gradient=" + gradient;
                if (palette.TryGetValue("Waves", out waves) && !String.IsNullOrEmpty(waves))
                    yield return prefix + "_background_waves=" + waves;
            }
        }

        internal void WriteAppearance(string dir)
        {
            WriteAppearanceWithCatalog(dir, null);
        }

        internal void WriteAppearanceWithCatalog(string dir, ThemeCatalog catalog)
        {
            if (catalog == null) catalog = ThemeManager.LoadCatalog(dir);
            string font = CandidateFont;
            CandidateFontSize = NormalizeCandidateFontSize(CandidateFontSize);
            NormalizeSwitchKey();
            NormalizeVoiceSettings();
            NormalizeImmersiveSettings();
            if (String.IsNullOrWhiteSpace(font) || font.Length >= 32 ||
                font.Any(Char.IsControl))
                font = DefaultCandidateFont;
            int hour = LocalHour;
            string scheme = EffectiveColorInCatalog(hour, catalog);
            var activePlugin = catalog.FindTheme(scheme);
            int candidateLines = LineCounts.Contains(CandidateLines) ? CandidateLines : 1;
            int pageSize = Counts.Contains(PageSize) ? PageSize : 5;
            var lines = new List<string> {
                "[ui]",
                "dark=" + (Theme == "Dark" ? 1 : Theme == "Light" ? 0 : 2),
                "color=" + scheme,
                "horizontal=" + Convert.ToInt32(Horizontal),
                "lines=" + candidateLines,
                "per_line=" + pageSize,
                "font=" + font,
                "font_size=" + CandidateFontSize,
                "japanese_ui=" + (UiLanguage == "ja" ? 1 : UiLanguage == "zh" ? 0 : 2),
                "input_languages=" + InputLanguages,
                "default_input_language=" + DefaultInputLanguage,
                // The TIP captures Caps Lock only while it is the switch key.
                // Older TIPs already loaded by applications read this flag too.
                "caps_switch=" + Convert.ToInt32(InputLanguages == "both" && String.IsNullOrEmpty(CustomHotkey) && Hotkey == DefaultSwitchKey),
                "alt_shift_switch=" + Convert.ToInt32(InputLanguages == "both" && String.IsNullOrEmpty(CustomHotkey) && Hotkey == "Alt+Shift"),
                "auto_pair_symbols=" + Convert.ToInt32(AutoPairSymbols),
                "emoji=" + Convert.ToInt32(Emoji),
            };
            if (EffectSeed <= 0)
            {
                if (String.Equals(EffectId, "None", StringComparison.OrdinalIgnoreCase))
                    lines.Add("effect=None");
                else if (!String.IsNullOrEmpty(EffectId) && catalog.FindEffect(EffectId) != null)
                    lines.Add("effect=" + catalog.FindEffect(EffectId).Id);
            }
            lines.AddRange(ThemeColors(activePlugin));
            if (ColorSeed > 0) lines.Add("color_seed=" + ColorSeed);
            // Keep slot order in sync with the hourly theme packs.
            if (ColorSeed > 0) {
                for (int i = 0; i < ColorSchemes.Length; ++i) {
                    string entryScheme = ColorSchemes[i];
                    var lightEntry = PaletteInCatalog(entryScheme, false, 0, catalog);
                    var darkEntry = PaletteInCatalog(entryScheme, true, 0, catalog);
                    lines.Add("[hour_color_" + i + "]");
                    lines.Add("color=" + entryScheme);
                    lines.Add(CandidateColors("light", lightEntry));
                    lines.Add(CandidateColors("dark", darkEntry));
                }
            }
            // The TIP must know which shortcuts to claim before sending a key to Rime.
            lines.Add("[key_bindings]");
            lines.Add("language=" + AppearanceLanguageKey);
            lines.Add("prev_page=" + PageKey(PrevPage, strict: false));
            lines.Add("next_page=" + PageKey(NextPage, strict: false));
            foreach (var chord in (LuaHotkeys ?? "").Split((char[])null, StringSplitOptions.RemoveEmptyEntries).Distinct(StringComparer.OrdinalIgnoreCase))
            {
                string display, rime;
                if (TryParseCustomSwitchKey(chord, out display, out rime) && rime != AppearanceLanguageKey)
                    lines.Add("lua=" + rime);
            }
            lines.Add("[app_input_modes]");
            lines.AddRange(AppInputModes.Select(rule => rule.Value + "=" + rule.Key));
            lines.Add("[voice]");
            lines.Add("enabled=" + Convert.ToInt32(VoiceEnabled));
            lines.Add("hold_key=" + VoiceHoldKey);
            lines.Add("toggle_key=" + VoiceToggleKey);
            lines.Add("language=" + VoiceLanguage);
            lines.Add("output_mode=" + VoiceOutputMode);
            lines.Add("position=" + VoiceOverlayPosition);
            lines.Add("idle_unload=" + VoiceIdleUnloadMinutes);
            lines.Add("preview=" + Convert.ToInt32(VoiceShowPreview));
            lines.Add("sound=" + Convert.ToInt32(VoiceSoundCue));
            lines.Add("post_process=" + Convert.ToInt32(VoicePostProcess));
            lines.Add("commands=" + Convert.ToInt32(VoiceCommands));
            lines.Add("[immersive]");
            lines.Add("enabled=" + Convert.ToInt32(ImmersiveEnabled));
            lines.Add("font=" + ImmersiveFont);
            lines.Add("font_size=" + ImmersiveFontSize);
            var pack = ThemeManager.BuildActivePack(this, catalog);
            Profile.WriteBytes(dir, ThemeManager.ActivePackFile, pack);
            Profile.Write(dir, "appearance.ini", String.Join("\n", lines) + "\n", Encoding.Unicode);
        }
    }

    public static class Profile
    {
        const string Json = "finput_settings.json", Yaml = "finput_options.yaml",
            Pending = "deployment.pending";
        internal const long MaxCustomWordFileBytes = 2 * 1024 * 1024;
        internal const int MaxCustomWords = 10000;
        static JavaScriptSerializer Serializer() {
            return new JavaScriptSerializer { MaxJsonLength = Int32.MaxValue };
        }
        internal static string Serialize(Preferences options) {
            return Serializer().Serialize(options);
        }
        internal static bool HasPendingDeployment(string dir) {
            return File.Exists(Path.Combine(dir, Pending));
        }
        internal static void ClearPendingDeployment(string dir) {
            File.Delete(Path.Combine(dir, Pending));
        }

        public static Preferences Load(string dir)
        {
            var options = Read(dir);
            options.NormalizeSwitchKey();
            options.NormalizeVoiceSettings();
            options.NormalizeImmersiveSettings();
            var deleted = DeletedWords(dir);
            options.CustomWords = FilterWords(options.CustomWords,
                key => !deleted.Contains(options.WordVersion(key) + "\t" + key));
            return options;
        }

        internal static List<string> ReadCustomWordImport(string path, string draft)
        {
            var seen = new HashSet<string>(Preferences.WordLine.Split(draft)
                .Select(Preferences.MatchWord).Where(word => word.Success)
                .Select(Preferences.WordKey), StringComparer.Ordinal);
            var additions = new List<string>();
            // Accept an optional UTF-8 BOM, but do not switch to other encodings
            // or silently replace malformed UTF-8.
            using (var stream = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read))
            {
                if (stream.Length > MaxCustomWordFileBytes) throw new CustomWordLimitException();
                using (var reader = new StreamReader(stream, new UTF8Encoding(true, true), false))
                {
                    int lineNumber = 0;
                    for (string line; (line = reader.ReadLine()) != null;)
                    {
                        ++lineNumber;
                        if (String.IsNullOrWhiteSpace(line)) continue;
                        var word = Preferences.MatchWord(line);
                        if (!word.Success) throw new CustomWordFormatException(lineNumber);
                        string key = Preferences.WordKey(word);
                        if (seen.Contains(key)) continue;
                        if (seen.Count >= MaxCustomWords) throw new CustomWordLimitException();
                        seen.Add(key);
                        additions.Add(line.Trim());
                    }
                }
            }
            return additions;
        }

        // JavaScriptSerializer accepts some non-JSON syntax (e.g. bare keys).
        // Prepare is unattended and rewrites the file, so require a complete JSON
        // object (or the legacy literal null) before letting it do so.
        static readonly Regex JsonToken = new Regex(
            @"\G[ \t\r\n]*(?<token>""(?>[^""\\\x00-\x1f]+|\\(?:[""\\/bfnrt]|u[0-9a-fA-F]{4}))*""|" +
            @"-?(?:0|[1-9][0-9]*)(?:\.[0-9]+)?(?:[eE][+-]?[0-9]+)?|true|false|null|[{}\[\],:])");

        static string NextJsonToken(string text, ref int offset)
        {
            var match = JsonToken.Match(text, offset);
            if (!match.Success) throw new FormatException();
            offset += match.Length;
            return match.Groups["token"].Value;
        }

        static void ValidateJsonValue(string token, string text, ref int offset, int depth)
        {
            if (depth == 0) throw new FormatException();
            if (token == "{" || token == "[")
            {
                string end = token == "{" ? "}" : "]";
                var next = NextJsonToken(text, ref offset);
                if (next == end) return;
                while (true)
                {
                    if (token == "{")
                    {
                        if (next[0] != '"' || NextJsonToken(text, ref offset) != ":") throw new FormatException();
                        next = NextJsonToken(text, ref offset);
                    }
                    ValidateJsonValue(next, text, ref offset, depth - 1);
                    next = NextJsonToken(text, ref offset);
                    if (next == end) return;
                    if (next != ",") throw new FormatException();
                    next = NextJsonToken(text, ref offset);
                }
            }
            if (token == "}" || token == "]" || token == "," || token == ":") throw new FormatException();
        }

        internal static DateTime SettingsStamp(string dir)
        {
            return File.GetLastWriteTimeUtc(Path.Combine(dir, Json));
        }

        internal static Preferences Read(string dir, bool preparing = false)
        {
            string path = Path.Combine(dir, Json);
            if (!preparing && !File.Exists(path)) return new Preferences();
            string text;
            try { text = File.ReadAllText(path, new UTF8Encoding(true, preparing)); }
            catch (FileNotFoundException)
            {
                if (!preparing) return new Preferences();
                // A dangling link can report a missing file on read even
                // though its directory entry is present. Do not initialize
                // defaults over an existing entry that could not be read.
                try { File.GetAttributes(path); }
                catch (FileNotFoundException) { return new Preferences(); }
                catch (DirectoryNotFoundException) { return new Preferences(); }
                throw;
            }
            catch (DirectoryNotFoundException) { return new Preferences(); }
            catch (DecoderFallbackException)
            {
                throw new InvalidDataException("Invalid settings JSON: " + path);
            }
            try
            {
                var serializer = Serializer();
                if (preparing)
                {
                    int offset = 0;
                    string start = NextJsonToken(text, ref offset);
                    if (start != "{" && start != "null") throw new FormatException();
                    ValidateJsonValue(start, text, ref offset, serializer.RecursionLimit);
                    while (offset < text.Length && " \t\r\n".IndexOf(text[offset]) >= 0) ++offset;
                    if (offset != text.Length) throw new FormatException();
                }
                var values = serializer.Deserialize<Dictionary<string, object>>(text);
                if (values == null) return new Preferences();
                var options = serializer.ConvertToType<Preferences>(
                    values.Where(p => p.Value != null).ToDictionary(p => p.Key, p => p.Value));
                if (options == null) return new Preferences();
                options.CandidateFontSize = Preferences.NormalizeCandidateFontSize(options.CandidateFontSize);
                object rerank, legacyRerank;
                if ((!values.TryGetValue("CandidateRerank", out rerank) || rerank == null) &&
                    values.TryGetValue("ChineseRerank", out legacyRerank) && legacyRerank is bool)
                    options.CandidateRerank = (bool)legacyRerank;
                object punctuation, legacyPunctuation;
                if ((!values.TryGetValue("ContinuousPunctuation", out punctuation) || punctuation == null) &&
                    values.TryGetValue("JapaneseContinuousPunctuation", out legacyPunctuation) && legacyPunctuation is bool)
                    options.ContinuousPunctuation = (bool)legacyPunctuation;
                // Replace missing and legacy hyphen bindings without taking a saved key.
                string prevPage = options.PrevPage.Trim(), nextPage = options.NextPage.Trim();
                object savedPrev, savedNext;
                if (prevPage == "-" || (prevPage == nextPage &&
                    (!values.TryGetValue("PrevPage", out savedPrev) || savedPrev == null)))
                    options.PrevPage = nextPage == Preferences.DefaultPrevPage
                        ? Preferences.DefaultNextPage : Preferences.DefaultPrevPage;
                if (nextPage == "-" || (options.PrevPage.Trim() == nextPage &&
                    (!values.TryGetValue("NextPage", out savedNext) || savedNext == null)))
                    options.NextPage = options.PrevPage.Trim() == Preferences.DefaultNextPage
                        ? Preferences.DefaultPrevPage : Preferences.DefaultNextPage;
                var catalog = ThemeManager.LoadCatalog(dir);
                options.ColorScheme = Preferences.NormalizeColorSchemeInCatalog(options.ColorScheme, catalog);
                // Migrate legacy seasonal effect booleans from older finput_settings.json files.
                if (String.IsNullOrEmpty(options.EffectId))
                {
                    object legacyVal;
                    if (values.TryGetValue("SakuraEffect", out legacyVal) && legacyVal is bool && (bool)legacyVal)
                        options.EffectId = "effect-sakura";
                    else if (values.TryGetValue("FireflyEffect", out legacyVal) && legacyVal is bool && (bool)legacyVal)
                        options.EffectId = "effect-firefly";
                    else if (values.TryGetValue("GinkgoEffect", out legacyVal) && legacyVal is bool && (bool)legacyVal)
                        options.EffectId = "effect-ginkgo";
                    else if (values.TryGetValue("ChristmasEffect", out legacyVal) && legacyVal is bool)
                        options.EffectId = (bool)legacyVal ? "effect-christmas" : "None";
                }
                if (!String.IsNullOrEmpty(options.EffectId) &&
                    !String.Equals(options.EffectId, "None", StringComparison.OrdinalIgnoreCase))
                {
                    var eff = catalog.FindEffect(options.EffectId) ?? catalog.FindEffect("effect-" + options.EffectId);
                    options.EffectId = eff != null ? eff.Id : "";
                }
                if (options.ThemeOptions == null)
                    options.ThemeOptions = new Dictionary<string, Dictionary<string, string>>(StringComparer.OrdinalIgnoreCase);
                // Import former flat numeric/boolean preferences only for installed plugins.
                foreach (var plugin in catalog.Themes)
                foreach (var opt in plugin.Options)
                {
                    object old;
                    string key = plugin.Id + Char.ToUpperInvariant(opt.Key[0]) + opt.Key.Substring(1);
                    if (typeof(Preferences).GetField(key) != null || !values.TryGetValue(key, out old) ||
                        (!(old is int) && !(old is bool))) continue;
                    var saved = options.OptionsFor(plugin.Id);
                    if (saved == null) options.ThemeOptions[plugin.Id] = saved = new Dictionary<string, string>();
                    if (!saved.ContainsKey(opt.Key)) saved[opt.Key] = Convert.ToInt32(old).ToString(CultureInfo.InvariantCulture);
                }
                options.NormalizeInputModes();
                options.NormalizeSwitchKey();
                options.NormalizeVoiceSettings();
                options.NormalizeImmersiveSettings();
                return options;
            }
            catch (ArgumentException) { if (!preparing) return new Preferences(); }
            catch (InvalidOperationException) { if (!preparing) return new Preferences(); }
            catch (FormatException) { if (!preparing) throw; }
            throw new InvalidDataException("Invalid settings JSON: " + path);
        }

        static HashSet<string> DeletedWords(string dir)
        {
            var deleted = new HashSet<string>(StringComparer.Ordinal);
            var path = Path.Combine(dir, "finput_deleted_words.log");
            if (!File.Exists(path)) return deleted;
            using (var stream = File.Open(path, FileMode.Open, FileAccess.Read,
                FileShare.ReadWrite))
            using (var reader = new StreamReader(stream, Encoding.UTF8))
                for (string line; (line = reader.ReadLine()) != null;) deleted.Add(line);
            return deleted;
        }

        static string FilterWords(string text, Func<string, bool> keep)
        {
            var lines = Preferences.WordLine.Split(text ?? "");
            var remaining = lines.Where(line => {
                var word = Preferences.MatchWord(line);
                return !word.Success || keep(Preferences.WordKey(word));
            }).ToArray();
            return lines.Length == remaining.Length ? text
                : String.Join(Environment.NewLine, remaining);
        }

        internal static void WriteBytes(string dir, string name, byte[] value)
        {
            string path = Path.Combine(dir, name), temp = path + "." + Guid.NewGuid() + ".tmp";
            try
            {
                File.WriteAllBytes(temp, value);
                if (!File.Exists(path)) { File.Move(temp, path); return; }
                for (int attempt = 0; ; ++attempt)
                {
                    try { File.Replace(temp, path, null); return; }
                    catch (IOException ex)
                    {
                        int error = ex.HResult & 0xffff;
                        if (attempt >= 5 || (error != 32 && error != 33 && error != 1175)) throw;
                        System.Threading.Thread.Sleep(20 << attempt);
                    }
                }
            }
            finally { File.Delete(temp); }
        }

        internal static void Write(string dir, string name, string value, Encoding encoding = null)
        {
            string path = Path.Combine(dir, name), temp = path + "." + Guid.NewGuid() + ".tmp";
            try
            {
                File.WriteAllText(temp, value, encoding ?? new UTF8Encoding(false));
                if (!File.Exists(path)) { File.Move(temp, path); return; }
                // Windows can briefly deny replacement while another handle is closing.
                for (int attempt = 0; ; ++attempt)
                {
                    try { File.Replace(temp, path, null); return; }
                    catch (IOException ex)
                    {
                        int error = ex.HResult & 0xffff;
                        if (attempt >= 5 || (error != 32 && error != 33 && error != 1175)) throw;
                        System.Threading.Thread.Sleep(20 << attempt);
                    }
                }
            }
            finally { File.Delete(temp); }
        }

        public static void Save(string dir, Preferences options, Action<bool> deploy)
        {
            Save(dir, options, deploy, null);
        }

        internal static void Save(string dir, Preferences options, Action<bool> deploy,
            string initialWords, bool saveColorSeed = true)
        {
            var previous = Read(dir);
            if (!saveColorSeed && options.ColorSeed > 0 && previous.ColorSeed > 0) options.ColorSeed = previous.ColorSeed;
            var deleted = DeletedWords(dir);
            var initial = new HashSet<string>(Preferences.WordLine.Split(initialWords ?? "")
                .Select(Preferences.MatchWord).Where(word => word.Success)
                .Select(Preferences.WordKey), StringComparer.Ordinal);
            var versions = new Dictionary<string, string>(StringComparer.Ordinal);
            // A re-added word gets a new version so its old deletion stays in effect
            // for schemas that still have the previous settings loaded.
            var customWords = FilterWords(options.CustomWords, key => {
                var version = previous.WordVersion(key);
                if (deleted.Contains(version + "\t" + key))
                {
                    if (initial.Contains(key)) return false;
                    if (!versions.TryGetValue(key, out version))
                        version = Guid.NewGuid().ToString("N");
                }
                if (version != "0") versions[key] = version;
                return true;
            });
            options.CustomWords = customWords;
            options.CustomWordVersions = versions;
            options.NormalizeInputModes();
            options.NormalizeSwitchKey();
            options.NormalizeVoiceSettings();
            options.NormalizeImmersiveSettings();
            string after = options.BuildYaml();
            string before = null;
            try { before = previous.BuildYaml(); }
            catch (FormatException) { before = null; }
            string pending = Path.Combine(dir, Pending), yaml = Path.Combine(dir, Yaml);
            bool wasPending = HasPendingDeployment(dir);
            bool full = wasPending || before == null || !File.Exists(yaml) ||
                previous.Retroflex != options.Retroflex ||
                previous.InitialNL != options.InitialNL || previous.Nasal != options.Nasal;
            bool hadYaml = File.Exists(yaml);
            string originalYaml = hadYaml ? File.ReadAllText(yaml) : null;
            bool rebuild = full || before != after || !hadYaml ||
                originalYaml.Replace("\r\n", "\n") != after;
            if (rebuild) Write(dir, Pending, "pending");
            try
            {
                if (rebuild) { Write(dir, Yaml, after); deploy(full); }
                options.WriteAppearance(dir);
                Write(dir, Json, Serialize(options));
            }
            catch (Exception ex)
            {
                if (rebuild && (ex is OperationCanceledException || ex is DeploymentBusyException))
                {
                    // Neither path entered the remote rebuild. Restore the
                    // source options; the running configuration is unchanged.
                    if (hadYaml) Write(dir, Yaml, originalYaml);
                    else File.Delete(yaml);
                    if (!wasPending) File.Delete(pending);
                    throw;
                }
                bool rolledBack = false;
                try {
                    if (rebuild) {
                        if (before != null) { Write(dir, Yaml, before); deploy(full); rolledBack = true; }
                        else if (hadYaml) { Write(dir, Yaml, originalYaml); deploy(full); rolledBack = true; }
                    }
                }
                finally { previous.WriteAppearance(dir); }
                if (rolledBack) File.Delete(pending);
                throw;
            }
            if (rebuild) File.Delete(pending);
        }

        internal static void ApplyQt(string dir, string patchFile, string broker)
        {
            var previous = Read(dir, preparing: true);
            var serializer = Serializer();
            var merged = serializer.Deserialize<Dictionary<string, object>>(Serialize(previous));
            var changes = serializer.Deserialize<Dictionary<string, object>>(File.ReadAllText(patchFile));
            foreach (var pair in changes)
                if (merged.ContainsKey(pair.Key)) merged[pair.Key] = pair.Value;
            var options = serializer.ConvertToType<Preferences>(merged);
            Save(dir, options, full => IndexCache.Deploy(dir, broker, false, false, full),
                 previous.CustomWords);
        }

        internal static void Prepare(string dir)
        {
            Directory.CreateDirectory(dir);
            var options = Read(dir, preparing: true);
            options.NormalizeSwitchKey();
            options.NormalizeVoiceSettings();
            options.NormalizeImmersiveSettings();
            var yaml = options.BuildYaml();
            var path = Path.Combine(dir, Yaml);
            if (!File.Exists(path) || File.ReadAllText(path) != yaml) Write(dir, Yaml, yaml);
            options.WriteAppearance(dir);
            Write(dir, Json, Serialize(options));
        }

        static bool WithThemeLock(Func<bool> action)
        {
            using (var mutex = new System.Threading.Mutex(false, @"Local\Finput.ThemeGesture"))
            {
                try { if (!mutex.WaitOne(5000)) return false; }
                catch (System.Threading.AbandonedMutexException) { }
                try { return action(); }
                finally { mutex.ReleaseMutex(); }
            }
        }

        internal static bool SaveThemeOption(string dir, string id, string key, string value)
        {
            return WithThemeLock(() => {
                var prefs = Read(dir, preparing: true);
                var saved = prefs.OptionsFor(id);
                if (saved == null) prefs.ThemeOptions[id] = saved = new Dictionary<string, string>();
                saved[key] = value;
                Write(dir, Json, Serialize(prefs));
                return true;
            });
        }

        static int NewRandomSeed()
        {
            int seed = Guid.NewGuid().GetHashCode() & 0x7fffffff;
            return seed == 0 ? 1 : seed;
        }

        internal static bool ApplyAppearance(string dir, string theme, string mode, string effect, bool ephemeral = false)
        {
            if (String.IsNullOrEmpty(theme) && String.IsNullOrEmpty(mode) && String.IsNullOrEmpty(effect))
                return false;
            return WithThemeLock(() => {
                Directory.CreateDirectory(dir);
                var prefs = Read(dir, preparing: true);
                var catalog = ThemeManager.LoadCatalog(dir);
                string nextTheme = prefs.Theme;
                string nextColor = prefs.ColorScheme;
                int nextColorSeed = prefs.ColorSeed;
                string nextEffect = prefs.EffectId;
                int nextEffectSeed = prefs.EffectSeed;

                if (!String.IsNullOrEmpty(theme))
                {
                    if (String.Equals(theme, "Random", StringComparison.OrdinalIgnoreCase))
                    {
                        nextColorSeed = nextColorSeed > 0 ? nextColorSeed : NewRandomSeed();
                    }
                    else
                    {
                        string resolved = null;
                        if (String.Equals(theme, "Blue", StringComparison.OrdinalIgnoreCase)) resolved = "Indigo";
                        else if (String.Equals(theme, "Purple", StringComparison.OrdinalIgnoreCase)) resolved = "Wisteria";
                        else if (String.Equals(theme, "Orange", StringComparison.OrdinalIgnoreCase)) resolved = "Amber";
                        else
                        {
                            foreach (string builtIn in Preferences.ColorSchemes)
                                if (String.Equals(builtIn, theme, StringComparison.OrdinalIgnoreCase)) { resolved = builtIn; break; }
                        }
                        if (resolved == null)
                        {
                            var plugin = catalog.FindTheme(theme);
                            if (plugin == null) return false;
                            resolved = plugin.Id;
                        }
                        nextColor = resolved;
                        nextColorSeed = 0;
                    }
                }

                if (!String.IsNullOrEmpty(mode))
                {
                    if (String.Equals(mode, "System", StringComparison.OrdinalIgnoreCase)) nextTheme = "System";
                    else if (String.Equals(mode, "Light", StringComparison.OrdinalIgnoreCase)) nextTheme = "Light";
                    else if (String.Equals(mode, "Dark", StringComparison.OrdinalIgnoreCase)) nextTheme = "Dark";
                    else return false;
                }

                if (!String.IsNullOrEmpty(effect))
                {
                    if (String.Equals(effect, "None", StringComparison.OrdinalIgnoreCase))
                    {
                        nextEffect = "None";
                        nextEffectSeed = 0;
                    }
                    else if (String.Equals(effect, "Auto", StringComparison.OrdinalIgnoreCase))
                    {
                        nextEffect = "";
                        nextEffectSeed = 0;
                    }
                    else if (String.Equals(effect, "Random", StringComparison.OrdinalIgnoreCase))
                    {
                        nextEffect = "";
                        nextEffectSeed = nextEffectSeed > 0 ? nextEffectSeed : NewRandomSeed();
                    }
                    else
                    {
                        var plugin = catalog.FindEffect(effect);
                        if (plugin == null) return false;
                        nextEffect = plugin.Id;
                        nextEffectSeed = 0;
                    }
                }

                bool changed = nextTheme != prefs.Theme ||
                    !String.Equals(nextColor, prefs.ColorScheme, StringComparison.OrdinalIgnoreCase) ||
                    nextColorSeed != prefs.ColorSeed ||
                    !String.Equals(nextEffect, prefs.EffectId, StringComparison.OrdinalIgnoreCase) ||
                    nextEffectSeed != prefs.EffectSeed;
                if (!ephemeral && !changed &&
                    File.Exists(Path.Combine(dir, "appearance.ini")) &&
                    File.Exists(Path.Combine(dir, ThemeManager.ActivePackFile)))
                    return true;

                prefs.Theme = nextTheme;
                prefs.ColorScheme = nextColor;
                prefs.ColorSeed = nextColorSeed;
                prefs.EffectId = nextEffect;
                prefs.EffectSeed = nextEffectSeed;
                prefs.WriteAppearance(dir);
                if (!ephemeral)
                    Write(dir, Json, Serialize(prefs));
                return true;
            });
        }

        internal static bool RestoreAppearance(string dir)
        {
            return WithThemeLock(() => {
                Directory.CreateDirectory(dir);
                var prefs = Read(dir, preparing: true);
                prefs.WriteAppearance(dir);
                return true;
            });
        }

        internal static bool ThemeGesture(string dir, string id, string button)
        {
            if (!ThemeManager.IsValidId(id) || (button != "left" && button != "right")) return false;
            return WithThemeLock(() => {
                var path = Path.Combine(dir, "appearance.ini");
                if (!File.Exists(path)) return false;
                string live = File.ReadAllText(path, Encoding.Unicode);
                string ui = live.Split(new[] { "\n[" }, 2, StringSplitOptions.None)[0];
                if (!ui.Split('\n').Contains("color=" + id) || ui.Contains("\ncolor_seed=")) return false;
                var catalog = ThemeManager.LoadCatalog(dir);
                var plugin = catalog.FindTheme(id);
                var opt = plugin == null ? null : plugin.Gesture(button);
                if (opt == null) return false;
                var prefs = Read(dir, preparing: true);
                var saved = prefs.OptionsFor(id);
                if (saved == null) prefs.ThemeOptions[id] = saved = new Dictionary<string, string>();
                saved[opt.Key] = opt.Next(opt.Value(saved));
                string json = Serialize(prefs);

                // A preview may differ from the saved theme. Only replace its color keys.
                prefs.ColorSeed = 0;
                prefs.ColorScheme = id;
                var pack = ThemeManager.BuildActivePack(prefs, catalog);
                Write(dir, Json, json);
                if (opt.Binding == "variant")
                {
                    const string colorKey = @"(?m)^(light|dark)_(background(_gradient|_waves)?|ink|soft|tint|line|mark|accent)=.*\n?";
                    string head = Regex.Replace(ui, colorKey, "").TrimEnd('\n') + "\n";
                    Write(dir, "appearance.ini", head + String.Join("\n", prefs.ThemeColors(plugin)) +
                        live.Substring(ui.Length), Encoding.Unicode);
                }
                WriteBytes(dir, ThemeManager.ActivePackFile, pack);
                return true;
            });
        }
    }
}
