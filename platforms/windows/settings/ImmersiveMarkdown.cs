using System;
using System.Collections.Generic;
using System.Globalization;
using System.Text;

namespace Finput
{
    internal abstract class MdBlock { }

    internal sealed class MdHeading : MdBlock
    {
        public int Level;
        public List<MdInline> Inlines = new List<MdInline>();
    }

    internal sealed class MdParagraph : MdBlock
    {
        public List<MdInline> Inlines = new List<MdInline>();
    }

    internal sealed class MdList : MdBlock
    {
        public bool Ordered;
        public int StartNumber = 1;
        public List<MdListItem> Items = new List<MdListItem>();
    }

    internal sealed class MdListItem
    {
        public bool IsTask;
        public bool IsChecked;
        public List<MdInline> Inlines = new List<MdInline>();
        public List<MdBlock> SubBlocks = new List<MdBlock>();
    }

    internal sealed class MdBlockquote : MdBlock
    {
        public List<MdBlock> Blocks = new List<MdBlock>();
    }

    internal sealed class MdCodeBlock : MdBlock
    {
        public string Language = "";
        public string Code = "";
    }

    internal sealed class MdHorizontalRule : MdBlock { }

    internal abstract class MdInline { }

    internal sealed class MdText : MdInline
    {
        public string Text;
    }

    internal sealed class MdCode : MdInline
    {
        public string Code;
    }

    internal sealed class MdStrong : MdInline
    {
        public List<MdInline> Inlines = new List<MdInline>();
    }

    internal sealed class MdEm : MdInline
    {
        public List<MdInline> Inlines = new List<MdInline>();
    }

    internal sealed class MdStrongEm : MdInline
    {
        public List<MdInline> Inlines = new List<MdInline>();
    }

    internal sealed class MdStrike : MdInline
    {
        public List<MdInline> Inlines = new List<MdInline>();
    }

    internal sealed class MdLink : MdInline
    {
        public string Url;
        public List<MdInline> Inlines = new List<MdInline>();
    }

    internal sealed class MdLineBreak : MdInline { }

    internal static class ImmersiveMarkdown
    {
        const int MaxNestingDepth = 8;

        struct ListFrame
        {
            public MdList List;
            public int Indent;
        }

        struct ParsedListLine
        {
            public int Indent;
            public bool Ordered;
            public int Number;
            public bool IsTask;
            public bool IsChecked;
            public string Content;
        }

        internal static List<MdBlock> Parse(string markdown)
        {
            return ParseBlocks(NormalizeNewlines(markdown ?? ""), 0);
        }

        static string NormalizeNewlines(string text)
        {
            if (text.IndexOf('\r') < 0) return text;
            return text.Replace("\r\n", "\n").Replace('\r', '\n');
        }

        static string[] SplitLines(string text)
        {
            return text.Split('\n');
        }

        static int MeasureIndent(string line, out int firstNonSpaceIndex)
        {
            int indent = 0;
            int i = 0;
            while (i < line.Length)
            {
                char ch = line[i];
                if (ch == ' ') { indent += 1; ++i; }
                else if (ch == '\t') { indent += 4; ++i; }
                else break;
            }
            firstNonSpaceIndex = i;
            return indent;
        }

        static bool IsBlankLine(string line)
        {
            for (int i = 0; i < line.Length; ++i)
            {
                if (line[i] != ' ' && line[i] != '\t')
                    return false;
            }
            return true;
        }

        static bool TryParseFenceStart(string line, out char fenceChar, out int fenceLen, out string language)
        {
            fenceChar = '\0';
            fenceLen = 0;
            language = "";
            int idx;
            int indent = MeasureIndent(line, out idx);
            if (indent > 3 || idx >= line.Length) return false;
            char ch = line[idx];
            if (ch != '`' && ch != '~') return false;
            int end = idx;
            while (end < line.Length && line[end] == ch) ++end;
            int len = end - idx;
            if (len < 3) return false;
            string rest = line.Substring(end).Trim();
            if (ch == '`' && rest.IndexOf('`') >= 0) return false;
            fenceChar = ch;
            fenceLen = len;
            language = rest;
            return true;
        }

        static bool IsFenceClose(string line, char fenceChar, int minLen)
        {
            int idx;
            int indent = MeasureIndent(line, out idx);
            if (indent > 3 || idx >= line.Length || line[idx] != fenceChar) return false;
            int end = idx;
            while (end < line.Length && line[end] == fenceChar) ++end;
            if (end - idx < minLen) return false;
            for (int i = end; i < line.Length; ++i)
            {
                if (line[i] != ' ' && line[i] != '\t') return false;
            }
            return true;
        }

        static bool IsHorizontalRule(string line)
        {
            int idx;
            int indent = MeasureIndent(line, out idx);
            if (indent > 3 || idx >= line.Length) return false;
            char marker = line[idx];
            if (marker != '-' && marker != '*' && marker != '_') return false;
            int count = 0;
            for (int i = idx; i < line.Length; ++i)
            {
                char ch = line[i];
                if (ch == marker) ++count;
                else if (ch != ' ' && ch != '\t') return false;
            }
            return count >= 3;
        }

        static bool TryParseHeading(string line, out int level, out string content)
        {
            level = 0;
            content = "";
            int idx;
            int indent = MeasureIndent(line, out idx);
            if (indent > 3 || idx >= line.Length || line[idx] != '#') return false;
            int end = idx;
            while (end < line.Length && line[end] == '#' && end - idx < 6) ++end;
            if (end >= line.Length || (line[end] != ' ' && line[end] != '\t')) return false;
            level = end - idx;
            string raw = line.Substring(end + 1).Trim();
            int trimEnd = raw.Length;
            while (trimEnd > 0 && raw[trimEnd - 1] == '#') --trimEnd;
            if (trimEnd < raw.Length && (trimEnd == 0 || raw[trimEnd - 1] == ' ' || raw[trimEnd - 1] == '\t'))
                raw = raw.Substring(0, trimEnd).TrimEnd();
            content = raw;
            return true;
        }

        static bool TryParseBlockquoteLine(string line, out string inner)
        {
            inner = "";
            int idx;
            int indent = MeasureIndent(line, out idx);
            if (indent > 3 || idx >= line.Length || line[idx] != '>') return false;
            int next = idx + 1;
            if (next < line.Length && line[next] == ' ') ++next;
            inner = next < line.Length ? line.Substring(next) : "";
            return true;
        }

        static bool TryParseListLine(string line, out ParsedListLine parsed)
        {
            parsed = new ParsedListLine();
            if (IsHorizontalRule(line)) return false;
            int idx;
            int indent = MeasureIndent(line, out idx);
            if (idx >= line.Length) return false;

            char ch = line[idx];
            if ((ch == '-' || ch == '*' || ch == '+') &&
                idx + 1 < line.Length && (line[idx + 1] == ' ' || line[idx + 1] == '\t'))
            {
                parsed.Indent = indent;
                parsed.Ordered = false;
                parsed.Number = 0;
                string rest = line.Substring(idx + 2);
                if (rest.Length >= 4 && rest[0] == '[' &&
                    (rest[1] == ' ' || rest[1] == 'x' || rest[1] == 'X') &&
                    rest[2] == ']' && (rest[3] == ' ' || rest[3] == '\t'))
                {
                    parsed.IsTask = true;
                    parsed.IsChecked = rest[1] == 'x' || rest[1] == 'X';
                    parsed.Content = rest.Substring(4);
                }
                else if (rest.Length == 3 && rest[0] == '[' &&
                    (rest[1] == ' ' || rest[1] == 'x' || rest[1] == 'X') && rest[2] == ']')
                {
                    parsed.IsTask = true;
                    parsed.IsChecked = rest[1] == 'x' || rest[1] == 'X';
                    parsed.Content = "";
                }
                else
                {
                    parsed.Content = rest;
                }
                return true;
            }

            if (ch >= '0' && ch <= '9')
            {
                int numEnd = idx;
                while (numEnd < line.Length && line[numEnd] >= '0' && line[numEnd] <= '9' && numEnd - idx < 9)
                    ++numEnd;
                if (numEnd < line.Length && (line[numEnd] == '.' || line[numEnd] == ')') &&
                    numEnd + 1 < line.Length && (line[numEnd + 1] == ' ' || line[numEnd + 1] == '\t'))
                {
                    int number;
                    if (Int32.TryParse(line.Substring(idx, numEnd - idx), NumberStyles.None, CultureInfo.InvariantCulture, out number))
                    {
                        parsed.Indent = indent;
                        parsed.Ordered = true;
                        parsed.Number = number;
                        parsed.Content = line.Substring(numEnd + 2);
                        return true;
                    }
                }
            }
            return false;
        }

        static bool StartsBlockElement(string line)
        {
            char fc;
            int fl;
            string lang;
            if (TryParseFenceStart(line, out fc, out fl, out lang)) return true;
            if (IsHorizontalRule(line)) return true;
            int hLevel;
            string hContent;
            if (TryParseHeading(line, out hLevel, out hContent)) return true;
            string bqInner;
            if (TryParseBlockquoteLine(line, out bqInner)) return true;
            ParsedListLine listLine;
            if (TryParseListLine(line, out listLine)) return true;
            return false;
        }

        static List<MdBlock> ParseBlocks(string normalized, int depth)
        {
            var blocks = new List<MdBlock>();
            if (String.IsNullOrEmpty(normalized)) return blocks;
            string[] lines = SplitLines(normalized);
            int i = 0;

            while (i < lines.Length)
            {
                string line = lines[i];
                if (IsBlankLine(line))
                {
                    ++i;
                    continue;
                }

                char fenceChar;
                int fenceLen;
                string language;
                if (TryParseFenceStart(line, out fenceChar, out fenceLen, out language))
                {
                    var codeBuilder = new StringBuilder();
                    ++i;
                    bool firstLine = true;
                    while (i < lines.Length && !IsFenceClose(lines[i], fenceChar, fenceLen))
                    {
                        if (!firstLine) codeBuilder.Append('\n');
                        codeBuilder.Append(lines[i]);
                        firstLine = false;
                        ++i;
                    }
                    if (i < lines.Length) ++i; // consume closing fence
                    blocks.Add(new MdCodeBlock { Language = language, Code = codeBuilder.ToString() });
                    continue;
                }

                if (IsHorizontalRule(line))
                {
                    blocks.Add(new MdHorizontalRule());
                    ++i;
                    continue;
                }

                int headingLevel;
                string headingContent;
                if (TryParseHeading(line, out headingLevel, out headingContent))
                {
                    blocks.Add(new MdHeading {
                        Level = headingLevel,
                        Inlines = ParseInlines(headingContent, 0)
                    });
                    ++i;
                    continue;
                }

                string bqInner;
                if (TryParseBlockquoteLine(line, out bqInner))
                {
                    var innerLines = new StringBuilder();
                    innerLines.Append(bqInner);
                    ++i;
                    while (i < lines.Length && TryParseBlockquoteLine(lines[i], out bqInner))
                    {
                        innerLines.Append('\n').Append(bqInner);
                        ++i;
                    }
                    var bq = new MdBlockquote();
                    if (depth < MaxNestingDepth)
                        bq.Blocks = ParseBlocks(innerLines.ToString(), depth + 1);
                    else
                    {
                        var fallback = new MdParagraph();
                        fallback.Inlines = ParseInlines(innerLines.ToString().Replace('\n', ' '), 0);
                        bq.Blocks.Add(fallback);
                    }
                    blocks.Add(bq);
                    continue;
                }

                ParsedListLine firstItem;
                if (TryParseListLine(line, out firstItem))
                {
                    MdList rootList = ParseListGroup(lines, ref i);
                    if (rootList != null)
                        blocks.Add(rootList);
                    continue;
                }

                var paraLines = new List<string>();
                paraLines.Add(line.TrimEnd());
                ++i;
                while (i < lines.Length && !IsBlankLine(lines[i]) && !StartsBlockElement(lines[i]))
                {
                    paraLines.Add(lines[i].TrimEnd());
                    ++i;
                }
                var para = new MdParagraph();
                for (int p = 0; p < paraLines.Count; ++p)
                {
                    if (p > 0) para.Inlines.Add(new MdLineBreak());
                    para.Inlines.AddRange(ParseInlines(paraLines[p], 0));
                }
                blocks.Add(para);
            }
            return blocks;
        }

        static MdList ParseListGroup(string[] lines, ref int i)
        {
            var stack = new List<ListFrame>();
            MdList rootList = null;

            while (i < lines.Length)
            {
                int lookahead = i;
                while (lookahead < lines.Length && IsBlankLine(lines[lookahead]))
                    ++lookahead;
                if (lookahead >= lines.Length)
                {
                    i = lookahead;
                    break;
                }
                ParsedListLine itemLine;
                if (!TryParseListLine(lines[lookahead], out itemLine))
                {
                    if (lookahead > i) break;
                    break;
                }
                // Check if type switched at root level (indent <= root indent).
                if (rootList != null && itemLine.Indent <= stack[0].Indent &&
                    stack.Count == 1 && rootList.Ordered != itemLine.Ordered)
                {
                    break;
                }
                i = lookahead + 1;

                // Collect soft-wrapped continuation lines for this list item.
                var contentBuilder = new StringBuilder(itemLine.Content);
                while (i < lines.Length && !IsBlankLine(lines[i]) && !StartsBlockElement(lines[i]))
                {
                    contentBuilder.Append('\n').Append(lines[i].Trim());
                    ++i;
                }

                var item = new MdListItem {
                    IsTask = itemLine.IsTask,
                    IsChecked = itemLine.IsChecked
                };
                string[] itemSegments = SplitLines(contentBuilder.ToString());
                for (int s = 0; s < itemSegments.Length; ++s)
                {
                    if (s > 0) item.Inlines.Add(new MdLineBreak());
                    item.Inlines.AddRange(ParseInlines(itemSegments[s], 0));
                }

                if (rootList == null)
                {
                    rootList = new MdList {
                        Ordered = itemLine.Ordered,
                        StartNumber = itemLine.Ordered ? itemLine.Number : 1
                    };
                    rootList.Items.Add(item);
                    stack.Add(new ListFrame { List = rootList, Indent = itemLine.Indent });
                    continue;
                }

                while (stack.Count > 1 && itemLine.Indent < stack[stack.Count - 1].Indent)
                    stack.RemoveAt(stack.Count - 1);

                ListFrame top = stack[stack.Count - 1];
                if (itemLine.Indent > top.Indent && stack.Count < MaxNestingDepth && top.List.Items.Count > 0)
                {
                    var subList = new MdList {
                        Ordered = itemLine.Ordered,
                        StartNumber = itemLine.Ordered ? itemLine.Number : 1
                    };
                    subList.Items.Add(item);
                    top.List.Items[top.List.Items.Count - 1].SubBlocks.Add(subList);
                    stack.Add(new ListFrame { List = subList, Indent = itemLine.Indent });
                }
                else if (top.List.Ordered == itemLine.Ordered)
                {
                    top.List.Items.Add(item);
                }
                else if (stack.Count > 1)
                {
                    // Different list type at a nested level: attach as sibling sub-list under parent item.
                    stack.RemoveAt(stack.Count - 1);
                    ListFrame parent = stack[stack.Count - 1];
                    var sibling = new MdList {
                        Ordered = itemLine.Ordered,
                        StartNumber = itemLine.Ordered ? itemLine.Number : 1
                    };
                    sibling.Items.Add(item);
                    parent.List.Items[parent.List.Items.Count - 1].SubBlocks.Add(sibling);
                    stack.Add(new ListFrame { List = sibling, Indent = itemLine.Indent });
                }
                else
                {
                    // Root list type changed; back up so caller parses a new MdList block.
                    i = lookahead;
                    break;
                }
            }
            return rootList;
        }

        static bool IsEscapablePunctuation(char ch)
        {
            return ch == '\\' || ch == '`' || ch == '*' || ch == '_' ||
                   ch == '[' || ch == ']' || ch == '(' || ch == ')' ||
                   ch == '#' || ch == '+' || ch == '-' || ch == '.' ||
                   ch == '!' || ch == '~' || ch == '>' || ch == '{' || ch == '}';
        }

        static bool IsAllowedLinkUrl(string url)
        {
            if (String.IsNullOrEmpty(url)) return false;
            string trimmed = url.Trim();
            if (trimmed.StartsWith("http://", StringComparison.OrdinalIgnoreCase) ||
                trimmed.StartsWith("https://", StringComparison.OrdinalIgnoreCase) ||
                trimmed.StartsWith("mailto:", StringComparison.OrdinalIgnoreCase))
                return trimmed.Length > 7;
            return false;
        }

        static int FindClosingDelimiter(string text, int start, string marker, bool requireWordBoundary)
        {
            int len = marker.Length;
            for (int pos = start; pos <= text.Length - len; ++pos)
            {
                if (text[pos] == '\\' && pos + 1 < text.Length && IsEscapablePunctuation(text[pos + 1]))
                {
                    ++pos;
                    continue;
                }
                if (text[pos] == '`')
                {
                    int run = 0;
                    while (pos + run < text.Length && text[pos + run] == '`') ++run;
                    int close = text.IndexOf(new string('`', run), pos + run, StringComparison.Ordinal);
                    if (close >= 0) { pos = close + run - 1; continue; }
                }
                if (String.CompareOrdinal(text, pos, marker, 0, len) != 0)
                    continue;
                if (pos == start) continue;
                char prev = text[pos - 1];
                if (prev == ' ' || prev == '\t') continue;
                if (requireWordBoundary && pos + len < text.Length && Char.IsLetterOrDigit(text[pos + len]))
                    continue;
                if (len == 1 && pos + 1 < text.Length && text[pos + 1] == marker[0])
                    continue;
                return pos;
            }
            return -1;
        }

        internal static List<MdInline> ParseInlines(string text, int depth)
        {
            var result = new List<MdInline>();
            if (String.IsNullOrEmpty(text)) return result;
            if (depth >= MaxNestingDepth)
            {
                result.Add(new MdText { Text = text });
                return result;
            }

            var plain = new StringBuilder();
            int i = 0;
            while (i < text.Length)
            {
                char ch = text[i];

                // Backslash escape for ASCII punctuation.
                if (ch == '\\' && i + 1 < text.Length && IsEscapablePunctuation(text[i + 1]))
                {
                    plain.Append(text[i + 1]);
                    i += 2;
                    continue;
                }

                // Inline code span.
                if (ch == '`')
                {
                    int run = 1;
                    while (i + run < text.Length && text[i + run] == '`') ++run;
                    string ticks = new string('`', run);
                    int close = text.IndexOf(ticks, i + run, StringComparison.Ordinal);
                    if (close > i + run)
                    {
                        FlushPlain(result, plain);
                        string inner = text.Substring(i + run, close - (i + run));
                        if (inner.Length >= 2 && inner[0] == ' ' && inner[inner.Length - 1] == ' ' && inner.Trim().Length > 0)
                            inner = inner.Substring(1, inner.Length - 2);
                        result.Add(new MdCode { Code = inner });
                        i = close + run;
                        continue;
                    }
                    plain.Append(ticks);
                    i += run;
                    continue;
                }

                // Inline link [label](url).
                if (ch == '[')
                {
                    int closeBracket = -1;
                    for (int k = i + 1; k < text.Length; ++k)
                    {
                        if (text[k] == '\\' && k + 1 < text.Length) { ++k; continue; }
                        if (text[k] == ']') { closeBracket = k; break; }
                        if (text[k] == '[') break;
                    }
                    if (closeBracket > i + 1 && closeBracket + 1 < text.Length && text[closeBracket + 1] == '(')
                    {
                        int closeParen = text.IndexOf(')', closeBracket + 2);
                        if (closeParen > closeBracket + 2)
                        {
                            string url = text.Substring(closeBracket + 2, closeParen - (closeBracket + 2)).Trim();
                            if (IsAllowedLinkUrl(url))
                            {
                                FlushPlain(result, plain);
                                string label = text.Substring(i + 1, closeBracket - (i + 1));
                                result.Add(new MdLink {
                                    Url = url,
                                    Inlines = ParseInlines(label, depth + 1)
                                });
                                i = closeParen + 1;
                                continue;
                            }
                        }
                    }
                }

                // Bold+Italic (***)
                if (i + 2 < text.Length && ch == '*' && text[i + 1] == '*' && text[i + 2] == '*')
                {
                    if (i + 3 < text.Length && text[i + 3] != ' ' && text[i + 3] != '\t')
                    {
                        int close = FindClosingDelimiter(text, i + 3, "***", false);
                        if (close > i + 3)
                        {
                            FlushPlain(result, plain);
                            result.Add(new MdStrongEm {
                                Inlines = ParseInlines(text.Substring(i + 3, close - (i + 3)), depth + 1)
                            });
                            i = close + 3;
                            continue;
                        }
                    }
                }

                // Bold (** or __)
                if (i + 1 < text.Length && ((ch == '*' && text[i + 1] == '*') || (ch == '_' && text[i + 1] == '_')))
                {
                    bool isUnderscore = ch == '_';
                    bool validStart = !isUnderscore || i == 0 || !Char.IsLetterOrDigit(text[i - 1]);
                    if (validStart && i + 2 < text.Length && text[i + 2] != ' ' && text[i + 2] != '\t')
                    {
                        string marker = isUnderscore ? "__" : "**";
                        int close = FindClosingDelimiter(text, i + 2, marker, isUnderscore);
                        if (close > i + 2)
                        {
                            FlushPlain(result, plain);
                            result.Add(new MdStrong {
                                Inlines = ParseInlines(text.Substring(i + 2, close - (i + 2)), depth + 1)
                            });
                            i = close + 2;
                            continue;
                        }
                    }
                }

                // Strikethrough (~~)
                if (i + 1 < text.Length && ch == '~' && text[i + 1] == '~')
                {
                    if (i + 2 < text.Length && text[i + 2] != ' ' && text[i + 2] != '\t')
                    {
                        int close = FindClosingDelimiter(text, i + 2, "~~", false);
                        if (close > i + 2)
                        {
                            FlushPlain(result, plain);
                            result.Add(new MdStrike {
                                Inlines = ParseInlines(text.Substring(i + 2, close - (i + 2)), depth + 1)
                            });
                            i = close + 2;
                            continue;
                        }
                    }
                }

                // Italic (* or _)
                if (ch == '*' || ch == '_')
                {
                    bool isUnderscore = ch == '_';
                    bool validStart = !isUnderscore || i == 0 || !Char.IsLetterOrDigit(text[i - 1]);
                    if (validStart && i + 1 < text.Length && text[i + 1] != ' ' && text[i + 1] != '\t' && text[i + 1] != ch)
                    {
                        string marker = isUnderscore ? "_" : "*";
                        int close = FindClosingDelimiter(text, i + 1, marker, isUnderscore);
                        if (close > i + 1)
                        {
                            FlushPlain(result, plain);
                            result.Add(new MdEm {
                                Inlines = ParseInlines(text.Substring(i + 1, close - (i + 1)), depth + 1)
                            });
                            i = close + 1;
                            continue;
                        }
                    }
                }

                plain.Append(ch);
                ++i;
            }
            FlushPlain(result, plain);
            return result;
        }

        static void FlushPlain(List<MdInline> result, StringBuilder plain)
        {
            if (plain.Length == 0) return;
            result.Add(new MdText { Text = plain.ToString() });
            plain.Clear();
        }

        internal static bool HasMarkdownFormatting(string markdown)
        {
            if (String.IsNullOrEmpty(markdown)) return false;
            List<MdBlock> blocks = Parse(markdown);
            for (int i = 0; i < blocks.Count; ++i)
            {
                var para = blocks[i] as MdParagraph;
                if (para == null) return true;
                if (ContainsFormattedInline(para.Inlines)) return true;
            }
            return false;
        }

        static bool ContainsFormattedInline(List<MdInline> inlines)
        {
            for (int i = 0; i < inlines.Count; ++i)
            {
                MdInline item = inlines[i];
                if (item is MdText || item is MdLineBreak) continue;
                return true;
            }
            return false;
        }

        internal static string ToHtmlFragment(string markdown)
        {
            List<MdBlock> blocks = Parse(markdown);
            var sb = new StringBuilder();
            RenderBlocksHtml(blocks, sb);
            return sb.ToString();
        }

        static void RenderBlocksHtml(List<MdBlock> blocks, StringBuilder sb)
        {
            for (int i = 0; i < blocks.Count; ++i)
            {
                MdBlock block = blocks[i];
                var h = block as MdHeading;
                if (h != null)
                {
                    sb.Append("<h").Append(h.Level).Append('>');
                    RenderInlinesHtml(h.Inlines, sb);
                    sb.Append("</h").Append(h.Level).Append('>');
                    continue;
                }
                var p = block as MdParagraph;
                if (p != null)
                {
                    sb.Append("<p>");
                    RenderInlinesHtml(p.Inlines, sb);
                    sb.Append("</p>");
                    continue;
                }
                var list = block as MdList;
                if (list != null)
                {
                    string tag = list.Ordered ? "ol" : "ul";
                    sb.Append('<').Append(tag);
                    if (list.Ordered && list.StartNumber != 1)
                        sb.Append(" start=\"").Append(list.StartNumber.ToString(CultureInfo.InvariantCulture)).Append('"');
                    sb.Append('>');
                    for (int j = 0; j < list.Items.Count; ++j)
                    {
                        MdListItem item = list.Items[j];
                        sb.Append("<li>");
                        if (item.IsTask)
                            sb.Append(item.IsChecked ? "&#9745; " : "&#9744; ");
                        RenderInlinesHtml(item.Inlines, sb);
                        if (item.SubBlocks.Count > 0)
                            RenderBlocksHtml(item.SubBlocks, sb);
                        sb.Append("</li>");
                    }
                    sb.Append("</").Append(tag).Append('>');
                    continue;
                }
                var bq = block as MdBlockquote;
                if (bq != null)
                {
                    sb.Append("<blockquote>");
                    RenderBlocksHtml(bq.Blocks, sb);
                    sb.Append("</blockquote>");
                    continue;
                }
                var code = block as MdCodeBlock;
                if (code != null)
                {
                    sb.Append("<pre><code>");
                    AppendHtmlEscaped(code.Code, sb);
                    sb.Append("</code></pre>");
                    continue;
                }
                if (block is MdHorizontalRule)
                {
                    sb.Append("<hr />");
                }
            }
        }

        static void RenderInlinesHtml(List<MdInline> inlines, StringBuilder sb)
        {
            for (int i = 0; i < inlines.Count; ++i)
            {
                MdInline inline = inlines[i];
                var t = inline as MdText;
                if (t != null) { AppendHtmlEscaped(t.Text, sb); continue; }
                var c = inline as MdCode;
                if (c != null)
                {
                    sb.Append("<code>");
                    AppendHtmlEscaped(c.Code, sb);
                    sb.Append("</code>");
                    continue;
                }
                var se = inline as MdStrongEm;
                if (se != null)
                {
                    sb.Append("<strong><em>");
                    RenderInlinesHtml(se.Inlines, sb);
                    sb.Append("</em></strong>");
                    continue;
                }
                var st = inline as MdStrong;
                if (st != null)
                {
                    sb.Append("<strong>");
                    RenderInlinesHtml(st.Inlines, sb);
                    sb.Append("</strong>");
                    continue;
                }
                var em = inline as MdEm;
                if (em != null)
                {
                    sb.Append("<em>");
                    RenderInlinesHtml(em.Inlines, sb);
                    sb.Append("</em>");
                    continue;
                }
                var del = inline as MdStrike;
                if (del != null)
                {
                    sb.Append("<del>");
                    RenderInlinesHtml(del.Inlines, sb);
                    sb.Append("</del>");
                    continue;
                }
                var link = inline as MdLink;
                if (link != null)
                {
                    sb.Append("<a href=\"");
                    AppendHtmlEscaped(link.Url, sb);
                    sb.Append("\">");
                    RenderInlinesHtml(link.Inlines, sb);
                    sb.Append("</a>");
                    continue;
                }
                if (inline is MdLineBreak)
                    sb.Append("<br />");
            }
        }

        static void AppendHtmlEscaped(string value, StringBuilder sb)
        {
            if (String.IsNullOrEmpty(value)) return;
            for (int i = 0; i < value.Length; ++i)
            {
                char ch = value[i];
                switch (ch)
                {
                    case '&': sb.Append("&amp;"); break;
                    case '<': sb.Append("&lt;"); break;
                    case '>': sb.Append("&gt;"); break;
                    case '"': sb.Append("&quot;"); break;
                    default: sb.Append(ch); break;
                }
            }
        }

        internal static byte[] BuildCfHtmlBytes(string markdown)
        {
            string fragment = ToHtmlFragment(markdown);
            var utf8 = new UTF8Encoding(false);
            byte[] prefixBytes = utf8.GetBytes("<html><body>\r\n<!--StartFragment-->");
            byte[] fragmentBytes = utf8.GetBytes(fragment);
            byte[] suffixBytes = utf8.GetBytes("<!--EndFragment-->\r\n</body></html>");

            const int headerByteLength = 105;
            int startHtml = headerByteLength;
            int startFragment = startHtml + prefixBytes.Length;
            int endFragment = startFragment + fragmentBytes.Length;
            int endHtml = endFragment + suffixBytes.Length;

            string header = String.Format(
                CultureInfo.InvariantCulture,
                "Version:0.9\r\nStartHTML:{0:D10}\r\nEndHTML:{1:D10}\r\nStartFragment:{2:D10}\r\nEndFragment:{3:D10}\r\n",
                startHtml, endHtml, startFragment, endFragment);
            byte[] headerBytes = Encoding.ASCII.GetBytes(header);

            var result = new byte[headerBytes.Length + prefixBytes.Length + fragmentBytes.Length + suffixBytes.Length + 1];
            int offset = 0;
            Buffer.BlockCopy(headerBytes, 0, result, offset, headerBytes.Length);
            offset += headerBytes.Length;
            Buffer.BlockCopy(prefixBytes, 0, result, offset, prefixBytes.Length);
            offset += prefixBytes.Length;
            Buffer.BlockCopy(fragmentBytes, 0, result, offset, fragmentBytes.Length);
            offset += fragmentBytes.Length;
            Buffer.BlockCopy(suffixBytes, 0, result, offset, suffixBytes.Length);
            // Trailing null byte is already 0.
            return result;
        }

        internal static string ToRtf(string markdown)
        {
            List<MdBlock> blocks = Parse(markdown);
            var sb = new StringBuilder();
            sb.Append(@"{\rtf1\ansi\ansicpg65001\deff0{\fonttbl{\f0\fnil\fcharset0 Segoe UI;}{\f1\fmodern\fcharset0 Consolas;}}\uc1 ");
            RenderBlocksRtf(blocks, sb, 0);
            sb.Append('}');
            return sb.ToString();
        }

        internal static byte[] BuildRtfBytes(string markdown)
        {
            string rtf = ToRtf(markdown);
            byte[] ascii = Encoding.ASCII.GetBytes(rtf);
            var result = new byte[ascii.Length + 1];
            Buffer.BlockCopy(ascii, 0, result, 0, ascii.Length);
            return result;
        }

        static void RenderBlocksRtf(List<MdBlock> blocks, StringBuilder sb, int quoteIndentTwips)
        {
            int[] headingHalfPts = { 40, 34, 28, 26, 24, 22 };
            for (int i = 0; i < blocks.Count; ++i)
            {
                MdBlock block = blocks[i];
                var h = block as MdHeading;
                if (h != null)
                {
                    int fs = headingHalfPts[Math.Max(0, Math.Min(5, h.Level - 1))];
                    sb.Append(@"\pard\sa120\sb120");
                    if (quoteIndentTwips > 0) sb.Append(@"\li").Append(quoteIndentTwips);
                    sb.Append(@"\b\fs").Append(fs).Append(' ');
                    RenderInlinesRtf(h.Inlines, sb);
                    sb.Append(@"\b0\fs22\par ");
                    continue;
                }
                var p = block as MdParagraph;
                if (p != null)
                {
                    sb.Append(@"\pard\sa120");
                    if (quoteIndentTwips > 0) sb.Append(@"\li").Append(quoteIndentTwips).Append(@"\i ");
                    sb.Append(@"\fs22 ");
                    RenderInlinesRtf(p.Inlines, sb);
                    if (quoteIndentTwips > 0) sb.Append(@"\i0");
                    sb.Append(@"\par ");
                    continue;
                }
                var list = block as MdList;
                if (list != null)
                {
                    RenderListRtf(list, sb, 0, quoteIndentTwips);
                    continue;
                }
                var bq = block as MdBlockquote;
                if (bq != null)
                {
                    RenderBlocksRtf(bq.Blocks, sb, quoteIndentTwips + 480);
                    continue;
                }
                var code = block as MdCodeBlock;
                if (code != null)
                {
                    sb.Append(@"\pard\sa120");
                    if (quoteIndentTwips > 0) sb.Append(@"\li").Append(quoteIndentTwips);
                    sb.Append(@"\f1\fs20 ");
                    string[] codeLines = SplitLines(code.Code);
                    for (int c = 0; c < codeLines.Length; ++c)
                    {
                        if (c > 0) sb.Append(@"\line ");
                        AppendRtfEscaped(codeLines[c], sb);
                    }
                    sb.Append(@"\f0\fs22\par ");
                    continue;
                }
                if (block is MdHorizontalRule)
                {
                    sb.Append(@"\pard\sa120\brdrb\brdrs\brdrw10\brsp20 \par ");
                }
            }
        }

        static void RenderListRtf(MdList list, StringBuilder sb, int depth, int quoteIndentTwips)
        {
            int indent = quoteIndentTwips + (depth + 1) * 360;
            for (int i = 0; i < list.Items.Count; ++i)
            {
                MdListItem item = list.Items[i];
                sb.Append(@"\pard\fi-360\li").Append(indent).Append(@"\sa80\fs22 ");
                if (item.IsTask)
                    sb.Append(item.IsChecked ? @"\u9745? " : @"\u9744? ");
                else if (list.Ordered)
                    sb.Append((list.StartNumber + i).ToString(CultureInfo.InvariantCulture)).Append(". ");
                else
                    sb.Append(@"\u8226? ");
                RenderInlinesRtf(item.Inlines, sb);
                sb.Append(@"\par ");
                for (int b = 0; b < item.SubBlocks.Count; ++b)
                {
                    var subList = item.SubBlocks[b] as MdList;
                    if (subList != null)
                        RenderListRtf(subList, sb, depth + 1, quoteIndentTwips);
                }
            }
        }

        static void RenderInlinesRtf(List<MdInline> inlines, StringBuilder sb)
        {
            for (int i = 0; i < inlines.Count; ++i)
            {
                MdInline inline = inlines[i];
                var t = inline as MdText;
                if (t != null) { AppendRtfEscaped(t.Text, sb); continue; }
                var c = inline as MdCode;
                if (c != null)
                {
                    sb.Append(@"{\f1 ");
                    AppendRtfEscaped(c.Code, sb);
                    sb.Append('}');
                    continue;
                }
                var se = inline as MdStrongEm;
                if (se != null)
                {
                    sb.Append(@"{\b\i ");
                    RenderInlinesRtf(se.Inlines, sb);
                    sb.Append('}');
                    continue;
                }
                var st = inline as MdStrong;
                if (st != null)
                {
                    sb.Append(@"{\b ");
                    RenderInlinesRtf(st.Inlines, sb);
                    sb.Append('}');
                    continue;
                }
                var em = inline as MdEm;
                if (em != null)
                {
                    sb.Append(@"{\i ");
                    RenderInlinesRtf(em.Inlines, sb);
                    sb.Append('}');
                    continue;
                }
                var del = inline as MdStrike;
                if (del != null)
                {
                    sb.Append(@"{\strike ");
                    RenderInlinesRtf(del.Inlines, sb);
                    sb.Append('}');
                    continue;
                }
                var link = inline as MdLink;
                if (link != null)
                {
                    sb.Append(@"{\field{\*\fldinst{HYPERLINK """);
                    AppendRtfFieldUrl(link.Url, sb);
                    sb.Append(@"""}}{\fldrslt{\ul ");
                    RenderInlinesRtf(link.Inlines, sb);
                    sb.Append("}}}");
                    continue;
                }
                if (inline is MdLineBreak)
                    sb.Append(@"\line ");
            }
        }

        static void AppendRtfFieldUrl(string url, StringBuilder sb)
        {
            if (String.IsNullOrEmpty(url)) return;
            for (int i = 0; i < url.Length; ++i)
            {
                char ch = url[i];
                if (ch == '\\' || ch == '"') sb.Append('\\').Append(ch);
                else if (ch >= 32 && ch <= 126) sb.Append(ch);
            }
        }

        static void AppendRtfEscaped(string value, StringBuilder sb)
        {
            if (String.IsNullOrEmpty(value)) return;
            for (int i = 0; i < value.Length; ++i)
            {
                char ch = value[i];
                if (ch == '\\' || ch == '{' || ch == '}')
                    sb.Append('\\').Append(ch);
                else if (ch == '\n')
                    sb.Append(@"\line ");
                else if (ch == '\t')
                    sb.Append(@"\tab ");
                else if (ch <= 127)
                    sb.Append(ch);
                else
                    sb.Append(@"\u").Append(unchecked((short)ch).ToString(CultureInfo.InvariantCulture)).Append('?');
            }
        }

    }
}
