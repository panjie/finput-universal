using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text;

// Normalize pinned rime-wanxiang tone-marked dictionaries into plain Quanpin
// tables for Finput's Simplified Chinese base dictionary.
internal static class BuildChineseDictionary
{
    static readonly Encoding Utf8 = new UTF8Encoding(false);
    static readonly string[] Sources = {
        "zi.dict.yaml",
        "jichu.dict.yaml",
        "duoyin.dict.yaml",
        "cuoyin.dict.yaml",
        "mingren.dict.yaml",
        "yiren.dict.yaml",
        "diming.dict.yaml"
    };

    struct EntryKey : IEquatable<EntryKey>
    {
        public readonly string Text;
        public readonly string Code;

        public EntryKey(string text, string code)
        {
            Text = text;
            Code = code;
        }

        public bool Equals(EntryKey other)
        {
            return StringComparer.Ordinal.Equals(Text, other.Text) &&
                   StringComparer.Ordinal.Equals(Code, other.Code);
        }

        public override bool Equals(object obj)
        {
            return obj is EntryKey && Equals((EntryKey)obj);
        }

        public override int GetHashCode()
        {
            unchecked
            {
                return (StringComparer.Ordinal.GetHashCode(Text) * 397) ^
                       StringComparer.Ordinal.GetHashCode(Code);
            }
        }
    }

    static string NormalizePinyin(string raw)
    {
        if (string.IsNullOrWhiteSpace(raw)) return null;
        var mapped = new StringBuilder(raw.Length);
        for (int i = 0; i < raw.Length; i++)
        {
            char c = raw[i];
            if (c == '\u00fc' || c == '\u01d6' || c == '\u01d8' || c == '\u01da' || c == '\u01dc')
                mapped.Append('v');
            else
                mapped.Append(c);
        }

        string decomposed = mapped.ToString().Normalize(NormalizationForm.FormD);
        var clean = new StringBuilder(decomposed.Length);
        bool needSpace = false;
        for (int i = 0; i < decomposed.Length; i++)
        {
            char c = decomposed[i];
            if (CharUnicodeInfo.GetUnicodeCategory(c) == UnicodeCategory.NonSpacingMark)
                continue;
            if (c >= 'A' && c <= 'Z') c = (char)(c + ('a' - 'A'));
            if (c >= 'a' && c <= 'z')
            {
                if (needSpace && clean.Length > 0) clean.Append(' ');
                needSpace = false;
                clean.Append(c);
            }
            else if (char.IsWhiteSpace(c))
            {
                if (clean.Length > 0) needSpace = true;
            }
            else
            {
                return null;
            }
        }
        if (clean.Length == 0) return null;
        string[] syllables = clean.ToString().Split(' ');
        for (int i = 0; i < syllables.Length; i++)
        {
            string s = syllables[i];
            if (s == "ng") syllables[i] = "eng";
            else if (s == "n") syllables[i] = "en";
            else if (s == "m") syllables[i] = "me";
            else if (s == "hm") syllables[i] = "hen";
        }
        return string.Join(" ", syllables);
    }

    static void WriteDict(string path, string name, string version, Dictionary<EntryKey, long> entries)
    {
        var ordered = entries.OrderBy(kv => kv.Key.Code, StringComparer.Ordinal)
                             .ThenByDescending(kv => kv.Value)
                             .ThenBy(kv => kv.Key.Text, StringComparer.Ordinal);
        using (var writer = new StreamWriter(path, false, Utf8))
        {
            writer.NewLine = "\n";
            writer.WriteLine("# Generated from rime-wanxiang (CC-BY-4.0), normalized to plain Quanpin.");
            writer.WriteLine("---");
            writer.WriteLine("name: " + name);
            writer.WriteLine("version: \"" + version + "\"");
            writer.WriteLine("sort: by_weight");
            writer.WriteLine("use_preset_vocabulary: false");
            writer.WriteLine("...");
            foreach (var kv in ordered)
            {
                writer.Write(kv.Key.Text);
                writer.Write('\t');
                writer.Write(kv.Key.Code);
                writer.Write('\t');
                writer.WriteLine(kv.Value.ToString(CultureInfo.InvariantCulture));
            }
        }
    }

    static void Main(string[] args)
    {
        if (args.Length != 4)
            throw new ArgumentException("Usage: BuildChineseDictionary <dictsDir> <version> <ziOut> <wanxiangOut>");

        string dictsDir = args[0];
        string version = args[1];
        string ziOut = args[2];
        string wanxiangOut = args[3];

        var zi = new Dictionary<EntryKey, long>(65536);
        var phrases = new Dictionary<EntryKey, long>(1800000);

        foreach (string name in Sources)
        {
            string sourcePath = Path.Combine(dictsDir, name);
            if (!File.Exists(sourcePath))
                throw new FileNotFoundException("Missing Wanxiang dictionary file: " + name, sourcePath);

            bool body = false;
            foreach (string line in File.ReadLines(sourcePath, Utf8))
            {
                if (!body)
                {
                    if (line.Trim() == "...") body = true;
                    continue;
                }
                if (line.Length == 0 || line[0] == '#') continue;
                int tab1 = line.IndexOf('\t');
                if (tab1 <= 0) continue;
                string text = line.Substring(0, tab1).Trim();
                if (text.Length == 0) continue;

                int tab2 = line.IndexOf('\t', tab1 + 1);
                string rawCode = tab2 < 0 ? line.Substring(tab1 + 1) : line.Substring(tab1 + 1, tab2 - tab1 - 1);
                string code = NormalizePinyin(rawCode);
                if (code == null) continue;

                long weight = 0;
                if (tab2 >= 0)
                {
                    int tab3 = line.IndexOf('\t', tab2 + 1);
                    string rawWeight = (tab3 < 0 ? line.Substring(tab2 + 1) : line.Substring(tab2 + 1, tab3 - tab2 - 1)).Trim();
                    long parsed;
                    if (long.TryParse(rawWeight, NumberStyles.Integer, CultureInfo.InvariantCulture, out parsed) && parsed > 0)
                        weight = parsed;
                }

                var key = new EntryKey(text, code);
                bool isSingleChar = text.Length == 1 || (text.Length == 2 && char.IsSurrogatePair(text, 0));
                bool isSingle = isSingleChar && code.IndexOf(' ') < 0;
                if (!isSingle && isSingleChar) continue;
                var target = isSingle ? zi : phrases;

                long existing;
                if (target.TryGetValue(key, out existing))
                    target[key] = existing + weight;
                else
                    target.Add(key, weight);
            }
        }

        WriteDict(ziOut, "finput_zh_zi", version, zi);
        WriteDict(wanxiangOut, "finput_zh_wanxiang", version, phrases);
    }
}
