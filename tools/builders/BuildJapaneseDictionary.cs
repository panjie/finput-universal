using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Runtime.Serialization;
using System.Runtime.Serialization.Json;
using System.Text;
using System.Text.RegularExpressions;

// Derive Rime's short-word lexicon from the SAME pinned Mozc model as the
// sentence decoder. Mozc costs are smaller-is-better; Rime weights are the
// opposite. Keep the cheapest POS variant, rather than summing duplicate rows.
internal static class BuildJapaneseDictionary
{
    static readonly Dictionary<string, string> Roman = new Dictionary<string, string>();
    // The romaji table lives with the Lua input code and is read here as data.
    static void LoadRomaji(string path)
    {
        foreach (Match row in Regex.Matches(File.ReadAllText(path),
            @"^\s*\{""([^""]*)"", ""([^""]*)""\},?\s*$", RegexOptions.Multiline))
        {
            var codes = row.Groups[1].Value.Split(' '); var values = row.Groups[2].Value.Split(' ');
            for (int i = 0; i < codes.Length; i++) Roman.Add(values[i], codes[i]);
        }
        if (!Roman.ContainsKey("あ")) throw new InvalidDataException("Could not read the romaji table: " + path);
    }
    // Hentaigana and the other kana supplement/extended blocks (U+1B000..U+1B16F,
    // U+1AFF0..U+1AFFF) have no glyphs in any font Windows or Finput ships, so they
    // can only ever show as boxes. The model merge already drops Mozc's; keep them
    // out of every other source as well.
    static bool HasUnrenderableKana(string text)
    {
        for (int i = 0; i < text.Length; i++)
        {
            if (!Char.IsSurrogatePair(text, i)) continue;
            int cp = Char.ConvertToUtf32(text, i);
            if ((cp >= 0x1B000 && cp <= 0x1B16F) || (cp >= 0x1AFF0 && cp <= 0x1AFFF)) return true;
            i++;
        }
        return false;
    }
    internal static string Code(string kana)
    {
        var result = new StringBuilder();
        for (int i = 0; i < kana.Length; i++)
        {
            // Mozc symbol readings include forms such as まる1 and まる20.
            if (kana[i] >= '0' && kana[i] <= '9')
            {
                result.Append(kana[i]); continue;
            }
            if (kana[i] == 'ん')
            {
                result.Append(i + 1 < kana.Length && "あいうえおやゆよなにぬねのん".Contains(kana[i + 1]) ? "n'" : "n");
                continue;
            }
            string code;
            if (kana[i] == 'っ' && i + 1 < kana.Length && Roman.TryGetValue(kana.Substring(i + 1, 1), out code) &&
                "bcdfghjkmprstvwz".Contains(code[0]))
            {
                result.Append(code[0]); continue;
            }
            if (i + 1 < kana.Length && Roman.TryGetValue(kana.Substring(i, 2), out code)) i++;
            else if (!Roman.TryGetValue(kana.Substring(i, 1), out code)) return null;
            result.Append(code);
        }
        return result.ToString();
    }
#pragma warning disable 0649 // DataContractJsonSerializer assigns these fields.
    [DataContract]
    internal sealed class Kanjidic
    {
        [DataMember] public KanjiCharacter[] characters;
    }
    [DataContract]
    internal sealed class KanjiCharacter
    {
        [DataMember] public string literal;
        [DataMember] public ReadingMeaning readingMeaning;
    }
    [DataContract]
    internal sealed class ReadingMeaning
    {
        [DataMember] public ReadingGroup[] groups;
    }
    [DataContract]
    internal sealed class ReadingGroup
    {
        [DataMember] public Reading[] readings;
    }
    [DataContract]
    internal sealed class Reading
    {
        [DataMember] public string type;
        [DataMember] public string value;
    }
#pragma warning restore 0649
    // KANJIDIC2 on readings are katakana, kun readings hiragana with '.' marking
    // okurigana and '-' marking affixes. Normalize both to plain hiragana.
    static string Hiragana(string value)
    {
        var result = new StringBuilder();
        foreach (char c in value)
        {
            if (c >= 'ァ' && c <= 'ヶ') result.Append((char)(c - 0x60));
            else if (c != '.' && c != '-' && c != ' ') result.Append(c);
        }
        return result.ToString();
    }
    static string Text(byte[] pool, int offset)
    {
        int start = offset - 1, end = start;
        while (pool[end] != 0) end++;
        return Encoding.UTF8.GetString(pool, start, end - start);
    }
    static IEnumerable<string> SymbolCodes(string reading)
    {
        string code = Code(reading);
        if (code == null) yield break;
        yield return code;
        // Accept the same common romanization variants as Japanese IMEs.
        string alias = code.Replace("fuxa", "fa").Replace("fuxi", "fi")
            .Replace("fuxe", "fe").Replace("fuxo", "fo")
            .Replace("ja", "jya").Replace("ju", "jyu").Replace("jo", "jyo");
        if (alias != code) yield return alias;
    }
    static int AppendSymbols(TextWriter output, string path, HashSet<string> seen,
        out SortedSet<string> texts)
    {
        // Use Mozc's source order as a stable order within each reading. Symbol
        // weights share the ordinary-word range; KANJIDIC2 stays below these.
        var ranks = new Dictionary<string, int>(StringComparer.Ordinal);
        texts = new SortedSet<string>(StringComparer.Ordinal);
        int emitted = 0;
        // 〇 is also a conventional circle candidate alongside Mozc's ○ and ◯.
        var aliases = new[] { "記号\t〇\tまる\t漢数字ゼロ" };
        foreach (string line in File.ReadLines(path).Concat(aliases))
        {
            var fields = line.Split('\t');
            if (fields.Length < 3 || fields[0] == "POS") continue;
            string text = fields[1];
            if (text.Length == 0 || HasUnrenderableKana(text) ||
                text.Any(c => Char.IsControl(c) || (Char.IsWhiteSpace(c) && c != '　'))) continue;
            texts.Add(text);
            foreach (string reading in fields[2].Split(new[] { ' ' }, StringSplitOptions.RemoveEmptyEntries))
                foreach (string code in SymbolCodes(reading))
                {
                    if (!seen.Add(text + "\t" + code)) continue;
                    int rank;
                    ranks.TryGetValue(code, out rank);
                    ranks[code] = rank + 1;
                    // The supplemental ideographic zero belongs with the primary
                    // circle variants, not behind every extended circle alias.
                    double weight = text == "〇" && code == "maru" ? 300.0 : 1000.0 / (rank + 1);
                    output.WriteLine(text + "\t" + code + "\t" + weight.ToString("G17", CultureInfo.InvariantCulture));
                    emitted++;
                }
        }
        return emitted;
    }
    static int AppendPhrases(TextWriter output, string path, HashSet<string> seen)
    {
        int emitted = 0;
        foreach (string line in File.ReadLines(path))
        {
            if (line.Length == 0 || line[0] == '#') continue;
            var fields = line.Split('\t');
            string code = fields.Length == 2 ? Code(fields[1]) : null;
            if (fields[0].Length == 0 || string.IsNullOrEmpty(code))
                throw new InvalidDataException("Invalid Japanese phrase: " + line);
            if (!seen.Add(fields[0] + "\t" + code)) continue;
            // These are direct Rime entries, not tokens for the sentence decoder.
            output.WriteLine(fields[0] + "\t" + code + "\t1000000");
            emitted++;
        }
        return emitted;
    }
    static void Main(string[] args)
    {
        LoadRomaji(args[5]);
        using (var input = new BinaryReader(File.OpenRead(args[0])))
        using (var output = new StreamWriter(args[1], false, new UTF8Encoding(false)))
        {
            if (Encoding.ASCII.GetString(input.ReadBytes(4)) != "FJA1") throw new InvalidDataException("Invalid Japanese model");
            int dim = input.ReadInt32(), groups = input.ReadInt32(), count = input.ReadInt32(), bytes = input.ReadInt32();
            var matrix = input.ReadBytes(checked(2 * dim * dim));
            var keys = new int[groups]; var starts = new int[groups + 1];
            for (int i = 0; i <= groups; i++) { int key = input.ReadInt32(); starts[i] = input.ReadInt32(); if (i < groups) keys[i] = key; }
            var tokens = input.ReadBytes(checked(10 * count)); var pool = input.ReadBytes(bytes);
            if (pool.Length != bytes || input.BaseStream.Position != input.BaseStream.Length) throw new InvalidDataException("Truncated Japanese model");
            output.NewLine = "\n";
            output.WriteLine("# Generated by Finput from the pinned dictionary sources and local phrases; do not edit.");
            output.WriteLine("# Mozc dictionary and symbol data: see Mozc-LICENSE and Mozc-dictionary-NOTICE.");
            output.WriteLine("---\nname: finput_japanese\nversion: '1'\nsort: by_weight\nuse_preset_vocabulary: false\ncolumns: [text, code, weight]\n...");
            int emitted = 0;
            var seen = new HashSet<string>(StringComparer.Ordinal);
            for (int g = 0; g < groups; g++)
            {
                string code = Code(Text(pool, keys[g]));
                if (code == null) continue;
                var best = new SortedDictionary<string, int>(StringComparer.Ordinal);
                for (int i = starts[g]; i < starts[g + 1]; i++)
                {
                    int at = i * 10; string text = Text(pool, BitConverter.ToInt32(tokens, at));
                    if (text.Length == 0 || HasUnrenderableKana(text) || text.Any(c => Char.IsControl(c) || Char.IsWhiteSpace(c))) continue;
                    int left = BitConverter.ToUInt16(tokens, at + 4), right = BitConverter.ToUInt16(tokens, at + 6);
                    int cost = BitConverter.ToInt16(tokens, at + 8) + BitConverter.ToInt16(matrix, 2 * left) + BitConverter.ToInt16(matrix, 2 * right * dim);
                    int old;
                    if (!best.TryGetValue(text, out old) || cost < old) best[text] = cost;
                }
                foreach (var entry in best)
                {
                    // A global monotonic transform preserves cross-reading frequency.
                    // Do not normalize each reading independently (rare words would tie common ones).
                    double weight = Math.Exp(-entry.Value / 800.0) * 100000000.0;
                    output.WriteLine(entry.Key + "\t" + code + "\t" + weight.ToString("G17", CultureInfo.InvariantCulture));
                    seen.Add(entry.Key + "\t" + code);
                    emitted++;
                }
            }
            Console.WriteLine("Generated {0} Japanese entries with Mozc word and boundary costs.", emitted);
            Console.WriteLine("Appended {0} curated Japanese expressions.", AppendPhrases(output, args[6], seen));
            if (args.Length > 3)
            {
                SortedSet<string> symbols;
                Console.WriteLine("Appended {0} Mozc symbol readings.", AppendSymbols(output, args[3], seen, out symbols));
                if (args.Length > 4)
                    File.WriteAllText(args[4], string.Join("\n", symbols) + "\n", new UTF8Encoding(false));
            }
            if (args.Length > 2)
            {
                // Mozc's open dictionary omits many single kanji such as 婁 (ろう).
                // Append every KANJIDIC2 on/kun reading below all Mozc weights so
                // rare characters remain typable without disturbing common words.
                var serializer = new DataContractJsonSerializer(typeof(Kanjidic));
                Kanjidic kanjidic;
                using (var stream = File.OpenRead(args[2])) kanjidic = (Kanjidic)serializer.ReadObject(stream);
                var extra = new SortedDictionary<string, SortedSet<string>>(StringComparer.Ordinal);
                foreach (var character in kanjidic.characters)
                {
                    if (character.literal == null || HasUnrenderableKana(character.literal) || character.readingMeaning == null || character.readingMeaning.groups == null) continue;
                    foreach (var group in character.readingMeaning.groups)
                    {
                        if (group.readings == null) continue;
                        foreach (var reading in group.readings)
                        {
                            if (reading.type != "ja_on" && reading.type != "ja_kun") continue;
                            string code = Code(Hiragana(reading.value));
                            if (code == null || !seen.Add(character.literal + "\t" + code)) continue;
                            SortedSet<string> texts;
                            if (!extra.TryGetValue(code, out texts)) extra[code] = texts = new SortedSet<string>(StringComparer.Ordinal);
                            texts.Add(character.literal);
                        }
                    }
                }
                output.WriteLine("# KANJIDIC2 single-kanji readings follow (CC BY-SA 4.0). See EDRDG-dictionary-NOTICE.");
                int supplemental = 0;
                foreach (var entry in extra)
                    foreach (var text in entry.Value)
                    {
                        output.WriteLine(text + "\t" + entry.Key + "\t0.000001");
                        supplemental++;
                    }
                Console.WriteLine("Appended {0} KANJIDIC2 single-kanji readings.", supplemental);
            }
        }
    }
}
