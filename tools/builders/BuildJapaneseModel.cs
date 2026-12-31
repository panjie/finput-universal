using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Text;
using System.Text.RegularExpressions;

// Compile Mozc dictionary_oss into the little-endian tables consumed by finput_sentence.lua,
// or merge curated IT/AI entries into an existing FJA1 model binary.
internal static class BuildJapaneseModel
{
    struct Token { public ushort Left, Right; public short Cost; public string Text; }

    static bool IsValidReading(string reading)
    {
        if (string.IsNullOrEmpty(reading)) return false;
        for (int i = 0; i < reading.Length; i++)
        {
            char c = reading[i];
            if (!((c >= 'ぁ' && c <= 'ゖ') || c == 'ー')) return false;
        }
        return true;
    }

    static bool IsValidText(string text)
    {
        if (string.IsNullOrEmpty(text)) return false;
        for (int i = 0; i < text.Length; i++)
        {
            if (Char.IsControl(text[i]) || Char.IsWhiteSpace(text[i])) return false;
        }
        return true;
    }

    // Hentaigana and the other kana supplement/extended blocks (U+1B000..U+1B16F,
    // U+1AFF0..U+1AFFF) have no glyphs in any font Windows or Finput ships, so they
    // can only ever show as boxes. Mozc lists them (and historical spellings in
    // them) for completeness; they are dropped when the final model is merged.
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

    static string PoolText(byte[] pool, int offset)
    {
        if (offset < 1 || offset > pool.Length) throw new InvalidDataException("Invalid string pool offset: " + offset);
        int start = offset - 1, end = Array.IndexOf(pool, (byte)0, start);
        if (end < 0) throw new InvalidDataException("Unterminated string in the model pool at offset " + offset);
        return Encoding.UTF8.GetString(pool, start, end - start);
    }

    static void WriteModel(string outputPath, int dimension, byte[] matrixBytes,
        SortedDictionary<string, List<Token>> dictionary)
    {
        using (var output = new BinaryWriter(File.Create(outputPath)))
        using (var groups = new BinaryWriter(new MemoryStream()))
        using (var words = new BinaryWriter(new MemoryStream()))
        using (var strings = new MemoryStream())
        {
            var offsets = new Dictionary<string, int>(StringComparer.Ordinal);
            Func<string, int> intern = text => {
                int offset;
                if (offsets.TryGetValue(text, out offset)) return offset;
                offset = checked((int)strings.Position + 1); // Lua string offsets start at one.
                offsets.Add(text, offset);
                var bytes = Encoding.UTF8.GetBytes(text);
                strings.Write(bytes, 0, bytes.Length);
                strings.WriteByte(0);
                return offset;
            };
            int count = 0;
            foreach (var group in dictionary)
            {
                groups.Write(intern(group.Key));
                groups.Write(count);
                foreach (var token in group.Value)
                {
                    if (token.Left >= dimension || token.Right >= dimension) throw new InvalidDataException();
                    words.Write(intern(token.Text));
                    words.Write(token.Left);
                    words.Write(token.Right);
                    words.Write(token.Cost);
                    count++;
                }
            }
            groups.Write(0); // Sentinel for the final group's end.
            groups.Write(count);
            output.Write(Encoding.ASCII.GetBytes("FJA1"));
            output.Write(dimension);
            output.Write(dictionary.Count);
            output.Write(count);
            output.Write(checked((int)strings.Length));
            output.Write(matrixBytes, 0, matrixBytes.Length);
            foreach (Stream table in new[] { groups.BaseStream, words.BaseStream, strings })
            {
                table.Position = 0;
                table.CopyTo(output.BaseStream);
            }
        }
    }

    static readonly Dictionary<string, string> MozcPosAliases = new Dictionary<string, string>(StringComparer.Ordinal)
    {
        { "名詞", "名詞,一般,*,*,*,*,*" },
        { "固有名詞", "名詞,固有名詞,一般,*,*,*,*" },
        { "人名", "名詞,固有名詞,人名,一般,*,*,*" },
        { "姓", "名詞,固有名詞,人名,姓,*,*,*" },
        { "名", "名詞,固有名詞,人名,名,*,*,*" },
        { "組織", "名詞,固有名詞,組織,*,*,*,*" },
        { "地名", "名詞,固有名詞,地域,一般,*,*,*" },
        { "名詞サ変", "名詞,サ変接続,*,*,*,*,*" },
        { "名詞形動", "名詞,形容動詞語幹,*,*,*,*,*" },
        { "副詞", "副詞,一般,*,*,*,*,*" },
        { "連体詞", "連体詞,*,*,*,*,*,*" },
        { "接続詞", "接続詞,*,*,*,*,*,*" },
        { "感動詞", "感動詞,*,*,*,*,*,*" },
        { "接頭語", "接頭詞,名詞接続,*,*,*,*,*" },
        { "助数詞", "名詞,接尾,助数詞,*,*,*,*" },
        { "接尾一般", "名詞,接尾,一般,*,*,*,*" },
        { "接尾人名", "名詞,接尾,人名,*,*,*,*" },
        { "接尾地名", "名詞,接尾,地域,*,*,*,*" },
    };

    static void BuildFromMozc(string source, string outputPath, string manualDir)
    {
        var filters = new List<Regex[]>();
        string filterPath = Path.Combine(source, "dictionary_filter.tsv");
        if (File.Exists(filterPath))
        {
            foreach (string rawLine in File.ReadLines(filterPath, Encoding.UTF8))
            {
                string line = rawLine.TrimEnd('\r', '\n');
                if (string.IsNullOrWhiteSpace(line) || line[0] == '#') continue;
                var fields = line.Split('\t');
                if (fields.Length < 2) continue;
                filters.Add(new[] {
                    new Regex("^" + fields[0] + "$", RegexOptions.Compiled),
                    new Regex("^" + fields[1] + "$", RegexOptions.Compiled)
                });
            }
        }

        var dictionary = new SortedDictionary<string, List<Token>>(StringComparer.Ordinal);
        var entrySet = new HashSet<string>(StringComparer.Ordinal);
        var kvMap = new Dictionary<string, List<Token>>(StringComparer.Ordinal);
        var posCosts = new Dictionary<ushort, List<short>>();
        int filtered = 0;

        Action<string, Token, bool> record = (key, token, indexForAux) =>
        {
            string entryKey = token.Left + "\t" + token.Right + "\t" + key + "\t" + token.Text;
            entrySet.Add(entryKey);
            if (indexForAux)
            {
                string kvKey = key + "\t" + token.Text;
                List<Token> kvTokens;
                if (!kvMap.TryGetValue(kvKey, out kvTokens)) kvMap.Add(kvKey, kvTokens = new List<Token>());
                kvTokens.Add(token);
                if (token.Left == token.Right)
                {
                    List<short> costs;
                    if (!posCosts.TryGetValue(token.Left, out costs)) posCosts.Add(token.Left, costs = new List<short>());
                    costs.Add(token.Cost);
                }
            }
            if (!IsValidReading(key)) return;
            List<Token> tokens;
            if (!dictionary.TryGetValue(key, out tokens)) dictionary.Add(key, tokens = new List<Token>());
            tokens.Add(token);
        };

        for (int i = 0; i < 10; i++)
        {
            foreach (string line in File.ReadLines(Path.Combine(source, "dictionary0" + i + ".txt"), Encoding.UTF8))
            {
                var fields = line.Split('\t');
                var key = fields[0];
                var text = fields[4];
                bool skip = false;
                for (int f = 0; f < filters.Count; f++)
                {
                    if (filters[f][0].IsMatch(key) && filters[f][1].IsMatch(text)) { skip = true; break; }
                }
                if (skip) { filtered++; continue; }
                record(key, new Token {
                    Left = ushort.Parse(fields[1], CultureInfo.InvariantCulture),
                    Right = ushort.Parse(fields[2], CultureInfo.InvariantCulture),
                    Cost = short.Parse(fields[3], CultureInfo.InvariantCulture),
                    Text = text
                }, true);
            }
        }

        int auxAdded = 0;
        string auxPath = Path.Combine(source, "aux_dictionary.tsv");
        if (File.Exists(auxPath))
        {
            foreach (string rawLine in File.ReadLines(auxPath, Encoding.UTF8))
            {
                string line = rawLine.TrimEnd('\r', '\n');
                if (string.IsNullOrWhiteSpace(line) || line[0] == '#') continue;
                var fields = line.Split('\t');
                if (fields.Length < 5) continue;
                string key = fields[0], value = fields[1], baseKey = fields[2], baseValue = fields[3];
                int offset = int.Parse(fields[4], CultureInfo.InvariantCulture);
                List<Token> baseTokens;
                if (!kvMap.TryGetValue(baseKey + "\t" + baseValue, out baseTokens)) continue;
                for (int i = 0; i < baseTokens.Count; i++)
                {
                    Token bt = baseTokens[i];
                    string entryKey = bt.Left + "\t" + bt.Right + "\t" + key + "\t" + value;
                    if (entrySet.Contains(entryKey)) continue;
                    int cost = Math.Max(0, Math.Min(30000, bt.Cost + offset));
                    record(key, new Token { Left = bt.Left, Right = bt.Right, Cost = (short)cost, Text = value }, false);
                    if (IsValidReading(key)) auxAdded++;
                }
            }
        }

        int manualAdded = 0;
        string idDefPath = Path.Combine(source, "id.def");
        if (!string.IsNullOrEmpty(manualDir) && Directory.Exists(manualDir) && File.Exists(idDefPath))
        {
            var posIds = new Dictionary<string, ushort>(StringComparer.Ordinal);
            foreach (string rawLine in File.ReadLines(idDefPath, Encoding.UTF8))
            {
                string line = rawLine.TrimEnd('\r', '\n');
                int sp = line.IndexOf(' ');
                if (sp <= 0) continue;
                posIds[line.Substring(sp + 1)] = ushort.Parse(line.Substring(0, sp), CultureInfo.InvariantCulture);
            }
            foreach (var alias in MozcPosAliases)
            {
                ushort id;
                if (posIds.TryGetValue(alias.Value, out id)) posIds[alias.Key] = id;
            }
            var medianCost = new Dictionary<ushort, short>();
            foreach (var pair in posCosts)
            {
                pair.Value.Sort();
                int idx = (int)(Math.Max(pair.Value.Count - 1, 0) * 0.5);
                medianCost[pair.Key] = pair.Value[idx];
            }
            foreach (string fileName in new[] { "words.tsv", "places.tsv" })
            {
                string manualPath = Path.Combine(manualDir, fileName);
                if (!File.Exists(manualPath)) continue;
                foreach (string rawLine in File.ReadLines(manualPath, Encoding.UTF8))
                {
                    string line = rawLine.TrimEnd('\r', '\n');
                    if (string.IsNullOrWhiteSpace(line) || line[0] == '#') continue;
                    var fields = line.Split('\t');
                    if (fields.Length != 3) continue;
                    string key = fields[0], value = fields[1], pos = fields[2];
                    if (!IsValidReading(key)) continue;
                    ushort posId;
                    short cost;
                    if (!posIds.TryGetValue(pos, out posId) || !medianCost.TryGetValue(posId, out cost))
                        throw new InvalidDataException("Unknown Mozc manual POS: " + pos + " in " + line);
                    string entryKey = posId + "\t" + posId + "\t" + key + "\t" + value;
                    if (entrySet.Contains(entryKey)) continue;
                    record(key, new Token { Left = posId, Right = posId, Cost = cost, Text = value }, false);
                    manualAdded++;
                }
            }
        }

        using (var matrix = File.OpenText(Path.Combine(source, "connection_single_column.txt")))
        using (var matrixStream = new MemoryStream())
        using (var matrixWriter = new BinaryWriter(matrixStream))
        {
            int dimension = int.Parse(matrix.ReadLine(), CultureInfo.InvariantCulture);
            for (int n = 0; n < dimension * dimension; n++) matrixWriter.Write(short.Parse(matrix.ReadLine(), CultureInfo.InvariantCulture));
            if (matrix.ReadLine() != null) throw new InvalidDataException("Unexpected matrix size");
            WriteModel(outputPath, dimension, matrixStream.ToArray(), dictionary);
        }
        Console.WriteLine("Built Mozc base model: {0} filtered, {1} aux added, {2} manual added.", filtered, auxAdded, manualAdded);
    }

    struct Row { public string Text, Reading, Pos; public short Cost; }

    // Boundary POS ids for merged terms. noun/sahen/proper keep one id on both
    // sides; "auto" takes the first word's left id and the last word's right id
    // from the best lattice path over the reading in the base dictionary, and
    // "left/right" gives both ids explicitly for readings the lattice misreads.
    static bool FixedBoundary(string pos, out ushort left, out ushort right)
    {
        left = right = 0;
        if (pos == "noun") { left = right = 1851; return true; }
        if (pos == "sahen") { left = right = 1841; return true; }
        if (pos == "proper") { left = right = 1920; return true; }
        if (pos == "person") { left = right = 1921; return true; }
        if (pos == "place") { left = right = 1924; return true; }
        if (pos == "org") { left = right = 1929; return true; }
        return false;
    }

    sealed class LatticeState { public int Cost, PrevPos, PrevRight, Left; }

    // The same word and connection costs the Lua decoder uses, restricted to
    // the question of which words split a reading and with which boundary ids.
    sealed class Lattice
    {
        readonly SortedDictionary<string, List<Token>> dictionary;
        readonly byte[] matrix;
        readonly int dimension;

        public Lattice(SortedDictionary<string, List<Token>> dictionary, byte[] matrix, int dimension)
        {
            this.dictionary = dictionary;
            this.matrix = matrix;
            this.dimension = dimension;
        }

        int Transition(int right, int left)
        {
            int cost = BitConverter.ToInt16(matrix, 2 * (right * dimension + left));
            return cost >= 30000 ? int.MaxValue : cost;
        }

        public bool Boundary(string reading, out ushort firstLeft, out ushort lastRight)
        {
            firstLeft = lastRight = 0;
            int length = reading.Length;
            var best = new Dictionary<int, LatticeState>[length + 1];
            best[0] = new Dictionary<int, LatticeState>();
            best[0][0] = new LatticeState();
            for (int start = 0; start < length; start++)
            {
                if (best[start] == null) continue;
                for (int finish = start + 1; finish <= length; finish++)
                {
                    List<Token> tokens;
                    if (!dictionary.TryGetValue(reading.Substring(start, finish - start), out tokens)) continue;
                    for (int i = 0; i < tokens.Count; i++)
                    {
                        Token token = tokens[i];
                        LatticeState chosen = null;
                        int chosenRight = 0, chosenCost = int.MaxValue;
                        foreach (var state in best[start])
                        {
                            int transition = Transition(state.Key, token.Left);
                            if (transition == int.MaxValue) continue;
                            int total = state.Value.Cost + transition;
                            if (total < chosenCost) { chosenCost = total; chosen = state.Value; chosenRight = state.Key; }
                        }
                        if (chosen == null) continue;
                        if (best[finish] == null) best[finish] = new Dictionary<int, LatticeState>();
                        LatticeState current;
                        if (best[finish].TryGetValue(token.Right, out current) && current.Cost <= chosenCost + token.Cost) continue;
                        best[finish][token.Right] = new LatticeState {
                            Cost = chosenCost + token.Cost, PrevPos = start, PrevRight = chosenRight, Left = token.Left };
                    }
                }
            }
            var end = best[length];
            if (end == null) return false;
            int bestCost = int.MaxValue, bestRight = -1;
            foreach (var state in end)
            {
                int transition = Transition(state.Key, 0);
                if (transition == int.MaxValue) continue;
                int total = state.Value.Cost + transition;
                if (total < bestCost) { bestCost = total; bestRight = state.Key; }
            }
            if (bestRight < 0) return false;
            lastRight = (ushort)bestRight;
            int position = length, right = bestRight;
            while (position > 0)
            {
                LatticeState state = best[position][right];
                if (state.PrevPos == 0) { firstLeft = (ushort)state.Left; break; }
                position = state.PrevPos;
                right = state.PrevRight;
            }
            return true;
        }
    }

    // Rows are text<TAB>reading<TAB>pos<TAB>cost. "@noun<TAB>text<TAB>reading"
    // collects a noun for the templates, and "@template<TAB>text<TAB>reading<TAB>cost"
    // is expanded over every noun; {t} is the noun's text and {r} its reading.
    static void ReadTerms(string path, List<Row> rows, List<string[]> nouns, List<string[]> templates)
    {
        foreach (string rawLine in File.ReadLines(path, Encoding.UTF8))
        {
            if (string.IsNullOrWhiteSpace(rawLine)) continue;
            string line = rawLine.TrimEnd('\r', '\n');
            if (line.Length == 0 || line[0] == '#') continue;
            var fields = line.Split('\t');
            if (fields[0] == "@noun")
            {
                if (fields.Length != 3) throw new InvalidDataException("Invalid Japanese template noun: " + line);
                nouns.Add(new[] { fields[1], fields[2] });
                continue;
            }
            if (fields[0] == "@template")
            {
                if (fields.Length != 4) throw new InvalidDataException("Invalid Japanese template: " + line);
                templates.Add(new[] { fields[1], fields[2], fields[3] });
                continue;
            }
            if (fields.Length != 4) throw new InvalidDataException("Invalid Japanese term row: " + line);
            rows.Add(new Row { Text = fields[0], Reading = fields[1], Pos = fields[2],
                Cost = short.Parse(fields[3], CultureInfo.InvariantCulture) });
        }
    }

    static void MergeTerms(string basePath, string outputPath, string[] termsPaths)
    {
        int dimension;
        byte[] matrixBytes;
        int dropped = 0;
        var dictionary = new SortedDictionary<string, List<Token>>(StringComparer.Ordinal);
        using (var input = new BinaryReader(File.OpenRead(basePath)))
        {
            if (Encoding.ASCII.GetString(input.ReadBytes(4)) != "FJA1") throw new InvalidDataException("Invalid base Japanese model");
            dimension = input.ReadInt32();
            int groups = input.ReadInt32();
            int count = input.ReadInt32();
            int bytes = input.ReadInt32();
            matrixBytes = input.ReadBytes(checked(2 * dimension * dimension));
            var keys = new int[groups];
            var starts = new int[groups + 1];
            for (int i = 0; i <= groups; i++)
            {
                int key = input.ReadInt32();
                starts[i] = input.ReadInt32();
                if (i < groups) keys[i] = key;
            }
            var tokens = input.ReadBytes(checked(10 * count));
            var pool = input.ReadBytes(bytes);
            if (pool.Length != bytes || input.BaseStream.Position != input.BaseStream.Length)
                throw new InvalidDataException("Truncated base Japanese model");
            for (int g = 0; g < groups; g++)
            {
                string key = PoolText(pool, keys[g]);
                int len = starts[g + 1] - starts[g];
                var list = new List<Token>(len);
                for (int i = starts[g]; i < starts[g + 1]; i++)
                {
                    int at = i * 10;
                    string text = PoolText(pool, BitConverter.ToInt32(tokens, at));
                    if (HasUnrenderableKana(text)) { dropped++; continue; }
                    list.Add(new Token {
                        Text = text,
                        Left = BitConverter.ToUInt16(tokens, at + 4),
                        Right = BitConverter.ToUInt16(tokens, at + 6),
                        Cost = BitConverter.ToInt16(tokens, at + 8)
                    });
                }
                if (list.Count == 0) continue;
                dictionary.Add(key, list);
            }
        }

        int added = 0, updated = 0;
        var rows = new List<Row>();
        var nouns = new List<string[]>();
        var templates = new List<string[]>();
        foreach (string termsPath in termsPaths)
            ReadTerms(termsPath, rows, nouns, templates);
        foreach (string[] template in templates)
            foreach (string[] noun in nouns)
                rows.Add(new Row { Pos = "auto", Cost = short.Parse(template[2], CultureInfo.InvariantCulture),
                    Text = template[0].Replace("{t}", noun[0]).Replace("{r}", noun[1]),
                    Reading = template[1].Replace("{t}", noun[0]).Replace("{r}", noun[1]) });

        // Derive every boundary from the base dictionary before any row joins it,
        // so curated phrases never lean on each other's ids.
        var lattice = new Lattice(dictionary, matrixBytes, dimension);
        var derived = new Dictionary<string, ushort[]>();
        foreach (Row row in rows)
        {
            string text = row.Text, reading = row.Reading;
            ushort left, right;
            if (row.Pos == "auto")
            {
                ushort[] pair;
                if (!derived.TryGetValue(reading, out pair))
                {
                    if (!lattice.Boundary(reading, out left, out right))
                        throw new InvalidDataException("Cannot derive boundary POS for: " + text + "\t" + reading);
                    derived[reading] = pair = new[] { left, right };
                }
                left = pair[0];
                right = pair[1];
            }
            else if (!FixedBoundary(row.Pos, out left, out right))
            {
                var pair = row.Pos.Split('/');
                if (pair.Length != 2 || !ushort.TryParse(pair[0], out left) || !ushort.TryParse(pair[1], out right))
                    throw new InvalidDataException("Unknown Japanese POS tag: " + row.Pos);
            }
            short cost = row.Cost;
            if (!IsValidText(text) || !IsValidReading(reading) || reading.IndexOf('{') >= 0 || text.IndexOf('{') >= 0 ||
                left >= dimension || right >= dimension || cost < 0 || cost > 30000)
                throw new InvalidDataException("Invalid Japanese term values: " + text + "\t" + reading + "\t" + row.Pos);

            List<Token> list;
            if (!dictionary.TryGetValue(reading, out list))
            {
                list = new List<Token>();
                dictionary.Add(reading, list);
            }
            int existing = -1;
            for (int i = 0; i < list.Count; i++)
            {
                if (list[i].Text == text && list[i].Left == left && list[i].Right == right)
                {
                    existing = i;
                    break;
                }
            }
            if (existing >= 0)
            {
                if (cost < list[existing].Cost)
                {
                    Token t = list[existing];
                    t.Cost = cost;
                    list[existing] = t;
                    updated++;
                }
            }
            else
            {
                list.Add(new Token { Left = left, Right = right, Cost = cost, Text = text });
                added++;
            }
        }
        WriteModel(outputPath, dimension, matrixBytes, dictionary);
        Console.WriteLine("Merged Japanese terms: {0} added, {1} cost-updated, {2} unrenderable kana tokens dropped.", added, updated, dropped);
    }

    static void Main(string[] args)
    {
        if (args.Length >= 4 && args[0] == "--merge")
        {
            var terms = new string[args.Length - 3];
            for (int i = 3; i < args.Length; i++) terms[i - 3] = args[i];
            MergeTerms(args[1], args[2], terms);
        }
        else if (args.Length == 2 || args.Length == 3)
            BuildFromMozc(args[0], args[1], args.Length == 3 ? args[2] : null);
        else
            throw new InvalidDataException("Usage: BuildJapaneseModel <mozc_dir> <output> [<manual_dir>] | --merge <base_bin> <output> <terms_tsv> [<terms_tsv> ...]");
    }
}
