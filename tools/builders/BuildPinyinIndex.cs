using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text;
using System.Text.RegularExpressions;

// Build a compact, ranked segmentation and typo-correction index from Finput's
// Simplified Chinese Wanxiang and curated IT/AI dictionaries.
internal static class BuildPinyinIndex
{
    static readonly Regex Han = new Regex(@"^[\u3400-\u9fff]{2,6}$");
    static readonly Regex CompletionHan = new Regex(@"^[\u3400-\u9fff]{3,}$");
    static readonly Regex Pinyin = new Regex(@"^[a-z]+( [a-z]+)*$");
    static readonly CultureInfo Invariant = CultureInfo.InvariantCulture;
    static readonly Encoding Utf8 = new UTF8Encoding(false);

    sealed class Entry
    {
        public string Text, Code, Flat;
        public double Weight;
        public bool HasCategory;
    }

    static IEnumerable<string> CompletionKeys(Entry entry)
    {
        yield return "next" + entry.Flat.Substring(0, Math.Min(4, entry.Flat.Length));
        // Short inputs such as a yi have fewer than four letters.
        int letters = 0, syllables = 0;
        foreach (char ch in entry.Code)
        {
            if (ch != ' ')
            {
                if (++letters >= 4) yield break;
            }
            else if (++syllables >= 2)
                yield return "next" + entry.Flat.Substring(0, letters);
        }
    }

    static void Main(string[] args)
    {
        var byKey = new Dictionary<string, Entry>(600000, StringComparer.Ordinal);
        var completions = new List<Entry>();
        var categorized = new HashSet<string>(
            File.ReadLines(args[2], Utf8).Where(line => line.StartsWith("zh\t", StringComparison.Ordinal))
                .Select(line => line.Substring(3)), StringComparer.Ordinal);
        var sources = new[] {
            new { Name = "finput_zh_wanxiang.dict.yaml", ShortMin = 300.0, LongMin = 500.0 },
            new { Name = "finput_zh_it.dict.yaml", ShortMin = 0.0, LongMin = 0.0 }
        };

        foreach (var source in sources)
        {
            string path = Path.Combine(args[0], source.Name);
            bool body = false;
            foreach (var line in File.ReadLines(path, Utf8))
            {
                if (!body) { body = line.Trim() == "..."; continue; }
                if (line.Length == 0 || line[0] == '#') continue;
                var fields = line.Split('\t');
                if (fields.Length < 2) continue;
                var text = fields[0].Trim();
                var code = fields[1].Trim();
                if (!Pinyin.IsMatch(code)) continue;

                double weight = 1;
                if (fields.Length > 2)
                {
                    double value;
                    if (double.TryParse(fields[2].Trim(), NumberStyles.Float, Invariant, out value))
                        weight = value;
                }
                double floor = text.Length <= 4 ? source.ShortMin : source.LongMin;
                var flat = code.Replace(" ", "");
                bool hasCategory = categorized.Contains(text);
                if ((weight >= floor || hasCategory) &&
                    CompletionHan.IsMatch(text) && code.Count(ch => ch == ' ') + 1 == text.Length)
                    completions.Add(new Entry { Text = text, Code = code, Flat = flat, Weight = weight, HasCategory = hasCategory });
                if (flat.Length < 4 || weight < floor || !Han.IsMatch(text)) continue;

                string key = flat + "\t" + code + "\t" + text;
                Entry existing;
                if (byKey.TryGetValue(key, out existing))
                    existing.Weight = Math.Max(existing.Weight, weight);
                else
                    byKey.Add(key, new Entry { Text = text, Code = code, Flat = flat, Weight = weight });
            }
        }

        // Keep at most the top 3 homophones per exact (flat, syllables) split
        // so alternative syllable boundaries (e.g. "xi an shi" vs "xian shi")
        // do not crowd each other out of exact lookup buckets.
        var entries = new List<Entry>(byKey.Count);
        foreach (var group in byKey.Values.GroupBy(row => row.Flat + "\t" + row.Code, StringComparer.Ordinal))
        {
            foreach (var row in group.OrderByDescending(r => r.Weight)
                                     .ThenBy(r => r.Code, StringComparer.Ordinal)
                                     .ThenBy(r => r.Text, StringComparer.Ordinal)
                                     .Take(3))
            {
                entries.Add(row);
            }
        }

        // The header stores each four-letter bucket's byte length. Lua can read
        // a single bucket, already ranked, without loading the dictionary.
        var buckets = entries.GroupBy(row => row.Flat.Substring(0, 4), StringComparer.Ordinal)
            .Select(group => new { group.Key, Body = BucketBody(group.OrderByDescending(row => row.Weight)) })
            // Keep completion rows out of the exact lookup buckets used by segmentation and correction.
            .Concat(completions.SelectMany(row => CompletionKeys(row), (row, key) => new { Row = row, Key = key })
                .GroupBy(item => item.Key, item => item.Row, StringComparer.Ordinal)
                .Select(group => new { group.Key, Body = String.Concat(group.Select(row =>
                    row.Flat + "\t" + row.Code + "\t" + row.Weight.ToString(Invariant) + "\t" +
                    (row.HasCategory ? "1" : "0") + "\t" + row.Text + "\n")) }))
            .OrderBy(bucket => bucket.Key, StringComparer.Ordinal).ToArray();

        using (var output = new StreamWriter(args[1], false, Utf8))
        {
            output.NewLine = "\n";
            foreach (var bucket in buckets)
                output.WriteLine(bucket.Key + "\t" + Utf8.GetByteCount(bucket.Body).ToString(Invariant));
            output.WriteLine();
            foreach (var bucket in buckets) output.Write(bucket.Body);
        }
    }

    static string BucketBody(IOrderedEnumerable<Entry> entries)
    {
        return String.Concat(entries.ThenBy(row => row.Flat.Length)
            .ThenBy(row => row.Code, StringComparer.Ordinal).ThenBy(row => row.Text, StringComparer.Ordinal)
            .Select(row => row.Flat + "\t" + row.Code + "\t" + row.Text + "\n"));
    }
}
