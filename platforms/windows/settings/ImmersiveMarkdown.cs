using System;
using System.Collections.Generic;
using System.Globalization;
using System.Text;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Documents;
using System.Windows.Media;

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

    internal enum MdLiveBlockKind
    {
        Paragraph,
        Heading,
        Blockquote,
        ListItem,
        CodeFenceOpen,
        CodeFenceBody,
        CodeFenceClose,
        HorizontalRule
    }

    [Flags]
    internal enum MdLiveSpanStyle
    {
        None = 0,
        Syntax = 1 << 0,
        Bold = 1 << 1,
        Italic = 1 << 2,
        Strikethrough = 1 << 3,
        Code = 1 << 4,
        Link = 1 << 5,
        LinkUrl = 1 << 6,
        ListMarker = 1 << 7,
        TaskUnchecked = 1 << 8,
        TaskChecked = 1 << 9,
        TaskDoneText = 1 << 10,
        FenceLang = 1 << 11,
        HeadingPrefix = 1 << 12
    }

    internal struct MdLiveSpan
    {
        public int Start;
        public int Length;
        public MdLiveSpanStyle Style;
    }

    internal sealed class MdLiveLineLayout
    {
        public MdLiveBlockKind Kind;
        public int HeadingLevel;
        public int QuoteDepth;
        public bool QuotePrevSame;
        public bool QuoteNextSame;
        public int ListIndentSpaces;
        public int ListMarkerStart;
        public int ListMarkerEnd;
        public int ListTaskStart;
        public int ListTaskEnd;
        public int ListBodyStart;
        public bool IsTask;
        public bool IsTaskChecked;
        public bool IsLastCodeLine;
        public bool IsFirstLine;
        public List<MdLiveSpan> Spans = new List<MdLiveSpan>();

        internal string BuildStateKey(string text, int typographyVersion)
        {
            return String.Concat(
                typographyVersion.ToString(CultureInfo.InvariantCulture), "|",
                ((int)Kind).ToString(CultureInfo.InvariantCulture), "|",
                HeadingLevel.ToString(CultureInfo.InvariantCulture), "|",
                QuoteDepth.ToString(CultureInfo.InvariantCulture), "|",
                QuotePrevSame ? "1" : "0",
                QuoteNextSame ? "1" : "0",
                IsLastCodeLine ? "1" : "0",
                IsFirstLine ? "1" : "0", "|",
                text ?? "");
        }
    }

    internal sealed class MdLiveStyleCacheEntry
    {
        public Paragraph Owner;
        public string StateKey;
    }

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

        static SolidColorBrush PreviewBrush(string hex)
        {
            var b = new SolidColorBrush((Color)ColorConverter.ConvertFromString(hex));
            b.Freeze();
            return b;
        }

        internal static FlowDocument BuildPreviewDocument(string markdown, FontFamily baseFont, double baseFontSizeDip)
        {
            var ink = PreviewBrush("#EBE3D4");
            var gold = PreviewBrush("#D8B478");
            var softInk = PreviewBrush("#CFC5B4");
            var quoteBorder = PreviewBrush("#6B5839");
            var codeBg = PreviewBrush("#25221C");
            var codeBorder = PreviewBrush("#383228");
            var ruleBrush = PreviewBrush("#473F33");
            var monoFont = new FontFamily("Consolas, Cascadia Mono, Courier New");

            var doc = new FlowDocument {
                PagePadding = new Thickness(0),
                FontFamily = baseFont,
                FontSize = baseFontSizeDip,
                Foreground = ink,
                TextAlignment = TextAlignment.Left
            };

            List<MdBlock> blocks = Parse(markdown);
            if (blocks.Count == 0) return doc;
            AddBlocksToFlow(doc.Blocks, blocks, baseFontSizeDip, ink, gold, softInk, quoteBorder, codeBg, codeBorder, ruleBrush, monoFont);
            return doc;
        }

        static void AddBlocksToFlow(BlockCollection target, List<MdBlock> blocks, double baseFontSizeDip,
            Brush ink, Brush gold, Brush softInk, Brush quoteBorder, Brush codeBg, Brush codeBorder,
            Brush ruleBrush, FontFamily monoFont)
        {
            double[] headingMultipliers = { 1.48, 1.30, 1.16, 1.06, 1.0, 0.94 };
            double baseGap = Math.Round(baseFontSizeDip * 0.55);

            for (int i = 0; i < blocks.Count; ++i)
            {
                MdBlock block = blocks[i];
                var h = block as MdHeading;
                if (h != null)
                {
                    int idx = Math.Max(0, Math.Min(5, h.Level - 1));
                    double size = Math.Round(baseFontSizeDip * headingMultipliers[idx]);
                    var p = new Paragraph {
                        FontSize = size,
                        FontWeight = FontWeights.SemiBold,
                        Foreground = h.Level <= 2 ? gold : ink,
                        Margin = new Thickness(0, i == 0 ? 0 : Math.Round(baseGap * 1.15), 0, Math.Round(baseGap * 0.65)),
                        LineHeight = Math.Round(size * 1.45)
                    };
                    AddInlinesToFlow(p.Inlines, h.Inlines, gold, codeBg, monoFont);
                    target.Add(p);
                    continue;
                }

                var para = block as MdParagraph;
                if (para != null)
                {
                    var p = new Paragraph {
                        Margin = new Thickness(0, 0, 0, baseGap),
                        LineHeight = Math.Round(baseFontSizeDip * 1.75)
                    };
                    AddInlinesToFlow(p.Inlines, para.Inlines, gold, codeBg, monoFont);
                    target.Add(p);
                    continue;
                }

                var list = block as MdList;
                if (list != null)
                {
                    target.Add(BuildFlowList(list, baseFontSizeDip, baseGap, ink, gold, softInk, quoteBorder, codeBg, codeBorder, ruleBrush, monoFont));
                    continue;
                }

                var bq = block as MdBlockquote;
                if (bq != null)
                {
                    var section = new Section {
                        BorderBrush = quoteBorder,
                        BorderThickness = new Thickness(3, 0, 0, 0),
                        Padding = new Thickness(14, 2, 0, 2),
                        Margin = new Thickness(0, 0, 0, baseGap),
                        Foreground = softInk
                    };
                    AddBlocksToFlow(section.Blocks, bq.Blocks, baseFontSizeDip, softInk, gold, softInk, quoteBorder, codeBg, codeBorder, ruleBrush, monoFont);
                    target.Add(section);
                    continue;
                }

                var code = block as MdCodeBlock;
                if (code != null)
                {
                    double codeSize = Math.Max(12.0, Math.Round(baseFontSizeDip * 0.84));
                    var p = new Paragraph {
                        FontFamily = monoFont,
                        FontSize = codeSize,
                        Foreground = ink,
                        Background = codeBg,
                        BorderBrush = codeBorder,
                        BorderThickness = new Thickness(1),
                        Padding = new Thickness(14, 10, 14, 10),
                        Margin = new Thickness(0, 0, 0, baseGap),
                        LineHeight = Math.Round(codeSize * 1.48)
                    };
                    p.Inlines.Add(new Run(code.Code));
                    target.Add(p);
                    continue;
                }

                if (block is MdHorizontalRule)
                {
                    var rule = new BlockUIContainer(new Border {
                        Height = 1,
                        Background = ruleBrush,
                        Margin = new Thickness(0, Math.Round(baseGap * 0.6), 0, Math.Round(baseGap * 0.6))
                    });
                    target.Add(rule);
                }
            }
        }

        static System.Windows.Documents.List BuildFlowList(MdList list, double baseFontSizeDip, double baseGap,
            Brush ink, Brush gold, Brush softInk, Brush quoteBorder, Brush codeBg, Brush codeBorder,
            Brush ruleBrush, FontFamily monoFont)
        {
            bool anyTask = false;
            for (int i = 0; i < list.Items.Count; ++i)
                if (list.Items[i].IsTask) { anyTask = true; break; }

            var flowList = new System.Windows.Documents.List {
                MarkerStyle = anyTask ? TextMarkerStyle.None : (list.Ordered ? TextMarkerStyle.Decimal : TextMarkerStyle.Disc),
                StartIndex = list.Ordered ? Math.Max(1, list.StartNumber) : 1,
                MarkerOffset = 8,
                Padding = new Thickness(anyTask ? 10 : 26, 0, 0, 0),
                Margin = new Thickness(0, 0, 0, baseGap)
            };

            for (int i = 0; i < list.Items.Count; ++i)
            {
                MdListItem mdItem = list.Items[i];
                var item = new System.Windows.Documents.ListItem();
                var p = new Paragraph {
                    Margin = new Thickness(0, 0, 0, Math.Round(baseGap * 0.38)),
                    LineHeight = Math.Round(baseFontSizeDip * 1.72)
                };
                if (mdItem.IsTask)
                {
                    p.Inlines.Add(new Run(mdItem.IsChecked ? "\u2611 " : "\u2610 ") {
                        Foreground = mdItem.IsChecked ? gold : softInk
                    });
                }
                AddInlinesToFlow(p.Inlines, mdItem.Inlines, gold, codeBg, monoFont);
                item.Blocks.Add(p);
                if (mdItem.SubBlocks.Count > 0)
                {
                    AddBlocksToFlow(item.Blocks, mdItem.SubBlocks, baseFontSizeDip, ink, gold, softInk, quoteBorder, codeBg, codeBorder, ruleBrush, monoFont);
                }
                flowList.ListItems.Add(item);
            }
            return flowList;
        }

        static void AddInlinesToFlow(InlineCollection target, List<MdInline> inlines, Brush gold, Brush codeBg, FontFamily monoFont)
        {
            for (int i = 0; i < inlines.Count; ++i)
            {
                MdInline inline = inlines[i];
                var t = inline as MdText;
                if (t != null) { target.Add(new Run(t.Text)); continue; }
                var c = inline as MdCode;
                if (c != null)
                {
                    target.Add(new Run(" " + c.Code + " ") {
                        FontFamily = monoFont,
                        Background = codeBg
                    });
                    continue;
                }
                var se = inline as MdStrongEm;
                if (se != null)
                {
                    var span = new Bold(new Italic());
                    AddInlinesToFlow(((Italic)span.Inlines.FirstInline).Inlines, se.Inlines, gold, codeBg, monoFont);
                    target.Add(span);
                    continue;
                }
                var st = inline as MdStrong;
                if (st != null)
                {
                    var bold = new Bold();
                    AddInlinesToFlow(bold.Inlines, st.Inlines, gold, codeBg, monoFont);
                    target.Add(bold);
                    continue;
                }
                var em = inline as MdEm;
                if (em != null)
                {
                    var italic = new Italic();
                    AddInlinesToFlow(italic.Inlines, em.Inlines, gold, codeBg, monoFont);
                    target.Add(italic);
                    continue;
                }
                var del = inline as MdStrike;
                if (del != null)
                {
                    var span = new Span { TextDecorations = TextDecorations.Strikethrough };
                    AddInlinesToFlow(span.Inlines, del.Inlines, gold, codeBg, monoFont);
                    target.Add(span);
                    continue;
                }
                var link = inline as MdLink;
                if (link != null)
                {
                    var span = new Span {
                        Foreground = gold,
                        TextDecorations = TextDecorations.Underline
                    };
                    AddInlinesToFlow(span.Inlines, link.Inlines, gold, codeBg, monoFont);
                    target.Add(span);
                    continue;
                }
                if (inline is MdLineBreak)
                    target.Add(new LineBreak());
            }
        }

        internal static bool TryHandleEnter(string text, int selStart, int selLength,
            out int replaceStart, out int replaceLength, out string replacement, out int newCaret)
        {
            replaceStart = 0;
            replaceLength = 0;
            replacement = "";
            newCaret = 0;
            if (text == null || selLength != 0 || selStart < 0 || selStart > text.Length) return false;

            int lineStart = selStart > 0 ? text.LastIndexOf('\n', selStart - 1) : -1;
            lineStart = lineStart < 0 ? 0 : lineStart + 1;
            int lineEnd = text.IndexOf('\n', selStart);
            if (lineEnd < 0) lineEnd = text.Length;
            int contentEnd = lineEnd;
            if (contentEnd > lineStart && text[contentEnd - 1] == '\r') --contentEnd;

            string line = text.Substring(lineStart, contentEnd - lineStart);
            int beforeCaretLen = Math.Max(0, Math.Min(line.Length, selStart - lineStart));
            string newline = (text.IndexOf("\r\n", StringComparison.Ordinal) >= 0 || text.IndexOf('\n') < 0) ? "\r\n" : "\n";

            int idx = 0;
            while (idx < line.Length && (line[idx] == ' ' || line[idx] == '\t')) ++idx;
            string indent = line.Substring(0, idx);
            if (idx >= line.Length) return false;

            string nextPrefix = null;
            int markerEnd = -1;

            // Blockquote continuation: "> "
            if (line[idx] == '>')
            {
                int after = idx + 1;
                if (after < line.Length && line[after] == ' ') ++after;
                markerEnd = after;
                nextPrefix = indent + "> ";
            }
            // Unordered / task list continuation: "- [ ] ", "- [x] ", "- ", "* ", "+ "
            else if ((line[idx] == '-' || line[idx] == '*' || line[idx] == '+') &&
                     idx + 1 < line.Length && (line[idx + 1] == ' ' || line[idx + 1] == '\t'))
            {
                char bullet = line[idx];
                int after = idx + 2;
                if (after + 3 <= line.Length && line[after] == '[' &&
                    (line[after + 1] == ' ' || line[after + 1] == 'x' || line[after + 1] == 'X') &&
                    line[after + 2] == ']')
                {
                    int taskEnd = after + 3;
                    if (taskEnd < line.Length && (line[taskEnd] == ' ' || line[taskEnd] == '\t')) ++taskEnd;
                    markerEnd = taskEnd;
                    nextPrefix = indent + bullet + " [ ] ";
                }
                else
                {
                    markerEnd = after;
                    nextPrefix = indent + bullet + " ";
                }
            }
            // Ordered list continuation: "1. " or "1) "
            else if (line[idx] >= '0' && line[idx] <= '9')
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
                        markerEnd = numEnd + 2;
                        nextPrefix = indent + (number + 1).ToString(CultureInfo.InvariantCulture) + line[numEnd] + " ";
                    }
                }
            }

            if (nextPrefix == null || markerEnd < 0)
                return false;

            string itemBody = line.Substring(markerEnd);
            if (String.IsNullOrWhiteSpace(itemBody))
            {
                // Empty marker line: exit list / blockquote when caret is anywhere after the marker start.
                if (beforeCaretLen <= idx)
                    return false;
                replaceStart = lineStart;
                replaceLength = contentEnd - lineStart;
                replacement = "";
                newCaret = lineStart;
                return true;
            }

            if (beforeCaretLen < markerEnd)
                return false;

            replaceStart = selStart;
            replaceLength = 0;
            replacement = newline + nextPrefix;
            newCaret = selStart + replacement.Length;
            return true;
        }

        internal static bool TryHandleTab(string text, int selStart, int selLength, bool shift,
            out int replaceStart, out int replaceLength, out string replacement, out int newSelStart, out int newSelLength)
        {
            replaceStart = 0;
            replaceLength = 0;
            replacement = "";
            newSelStart = selStart;
            newSelLength = selLength;
            if (text == null || selStart < 0 || selLength < 0 || selStart + selLength > text.Length)
                return false;

            int blockStart = selStart > 0 ? text.LastIndexOf('\n', selStart - 1) : -1;
            blockStart = blockStart < 0 ? 0 : blockStart + 1;
            int effectiveEnd = selLength > 0 ? selStart + selLength - 1 : selStart;
            int blockEnd = text.IndexOf('\n', effectiveEnd);
            if (blockEnd < 0) blockEnd = text.Length;
            else if (blockEnd > blockStart && text[blockEnd - 1] == '\r') --blockEnd;

            string slice = text.Substring(blockStart, blockEnd - blockStart);
            string[] lines = slice.Split('\n');
            bool hasListLine = false;
            bool hasIndent = false;

            for (int i = 0; i < lines.Length; ++i)
            {
                string clean = lines[i].EndsWith("\r", StringComparison.Ordinal)
                    ? lines[i].Substring(0, lines[i].Length - 1)
                    : lines[i];
                ParsedListLine parsed;
                if (TryParseListLine(clean, out parsed)) hasListLine = true;
                if (clean.Length > 0 && (clean[0] == ' ' || clean[0] == '\t')) hasIndent = true;
            }

            if (!hasListLine && !(shift && hasIndent))
                return false;

            var sb = new StringBuilder();
            int firstLineDelta = 0;
            int totalDelta = 0;
            for (int i = 0; i < lines.Length; ++i)
            {
                string line = lines[i];
                bool hasCr = line.EndsWith("\r", StringComparison.Ordinal);
                string clean = hasCr ? line.Substring(0, line.Length - 1) : line;
                int delta = 0;
                string updated;
                if (!shift)
                {
                    updated = "  " + clean;
                    delta = 2;
                }
                else
                {
                    int remove = 0;
                    if (clean.Length > 0 && clean[0] == '\t') remove = 1;
                    else
                    {
                        while (remove < 2 && remove < clean.Length && clean[remove] == ' ') ++remove;
                    }
                    updated = clean.Substring(remove);
                    delta = -remove;
                }
                if (i == 0) firstLineDelta = delta;
                totalDelta += delta;
                if (i > 0) sb.Append('\n');
                sb.Append(updated);
                if (hasCr) sb.Append('\r');
            }

            replaceStart = blockStart;
            replaceLength = blockEnd - blockStart;
            replacement = sb.ToString();
            if (selLength == 0)
            {
                newSelStart = Math.Max(blockStart, selStart + firstLineDelta);
                newSelLength = 0;
            }
            else
            {
                newSelStart = Math.Max(blockStart, selStart + firstLineDelta);
                newSelLength = Math.Max(0, selLength + (totalDelta - firstLineDelta));
            }
            return true;
        }

        internal static bool TryToggleWrap(string text, int selStart, int selLength, string marker,
            out int replaceStart, out int replaceLength, out string replacement, out int newSelStart, out int newSelLength)
        {
            replaceStart = selStart;
            replaceLength = selLength;
            replacement = "";
            newSelStart = selStart;
            newSelLength = selLength;
            if (text == null || String.IsNullOrEmpty(marker) || selStart < 0 || selLength < 0 || selStart + selLength > text.Length)
                return false;

            int mLen = marker.Length;
            if (selLength == 0)
            {
                if (selStart >= mLen && selStart + mLen <= text.Length &&
                    String.CompareOrdinal(text, selStart - mLen, marker, 0, mLen) == 0 &&
                    String.CompareOrdinal(text, selStart, marker, 0, mLen) == 0)
                {
                    replaceStart = selStart - mLen;
                    replaceLength = mLen * 2;
                    replacement = "";
                    newSelStart = replaceStart;
                    newSelLength = 0;
                    return true;
                }
                replaceStart = selStart;
                replaceLength = 0;
                replacement = marker + marker;
                newSelStart = selStart + mLen;
                newSelLength = 0;
                return true;
            }

            string selected = text.Substring(selStart, selLength);
            if (selected.Length >= mLen * 2 &&
                selected.StartsWith(marker, StringComparison.Ordinal) &&
                selected.EndsWith(marker, StringComparison.Ordinal))
            {
                replaceStart = selStart;
                replaceLength = selLength;
                replacement = selected.Substring(mLen, selected.Length - mLen * 2);
                newSelStart = selStart;
                newSelLength = replacement.Length;
                return true;
            }

            if (selStart >= mLen && selStart + selLength + mLen <= text.Length &&
                String.CompareOrdinal(text, selStart - mLen, marker, 0, mLen) == 0 &&
                String.CompareOrdinal(text, selStart + selLength, marker, 0, mLen) == 0)
            {
                replaceStart = selStart - mLen;
                replaceLength = selLength + mLen * 2;
                replacement = selected;
                newSelStart = replaceStart;
                newSelLength = selected.Length;
                return true;
            }

            replaceStart = selStart;
            replaceLength = selLength;
            replacement = marker + selected + marker;
            newSelStart = selStart + mLen;
            newSelLength = selected.Length;
            return true;
        }

        static readonly Brush LiveInk = PreviewBrush("#EBE3D4");
        static readonly Brush LiveBoldInk = PreviewBrush("#F7F1E5");
        static readonly Brush LiveGold = PreviewBrush("#D8B478");
        static readonly Brush LiveSoftInk = PreviewBrush("#CFC5B4");
        static readonly Brush LiveStrikeInk = PreviewBrush("#8E8577");
        static readonly Brush LiveSyntax = PreviewBrush("#645B4E");
        static readonly Brush LiveLinkUrl = PreviewBrush("#6E6557");
        static readonly Brush LiveCodeFg = PreviewBrush("#E5CCA0");
        static readonly Brush LiveCodeBg = PreviewBrush("#27241E");
        static readonly Brush LiveCodeBlockBg = PreviewBrush("#25221C");
        static readonly Brush LiveCodeBorder = PreviewBrush("#383228");
        static readonly Brush LiveQuoteBorder = PreviewBrush("#6B5839");
        static readonly Brush LiveRuleBrush = PreviewBrush("#473F33");
        static readonly Brush LiveHrMarker = PreviewBrush("#595145");
        static readonly Brush LiveFenceLang = PreviewBrush("#9E8D70");
        static readonly FontFamily LiveMonoFont = new FontFamily("Consolas, Cascadia Mono, Courier New");
        static readonly double[] LiveHeadingMultipliers = { 1.38, 1.24, 1.14, 1.06, 1.0, 0.94 };

        static void AddLiveSpan(List<MdLiveSpan> spans, int start, int length, MdLiveSpanStyle style)
        {
            if (length <= 0 || style == MdLiveSpanStyle.None) return;
            if (spans.Count > 0)
            {
                MdLiveSpan last = spans[spans.Count - 1];
                if (last.Style == style && last.Start + last.Length == start)
                {
                    last.Length += length;
                    spans[spans.Count - 1] = last;
                    return;
                }
            }
            spans.Add(new MdLiveSpan { Start = start, Length = length, Style = style });
        }

        static bool TryMatchHeadingRange(string line, int offset, out int level, out int prefixEnd,
            out int contentStart, out int contentEnd, out int trailingStart, out int trailingEnd)
        {
            level = 0;
            prefixEnd = offset;
            contentStart = offset;
            contentEnd = line.Length;
            trailingStart = line.Length;
            trailingEnd = line.Length;

            int indent = 0;
            int idx = offset;
            while (idx < line.Length)
            {
                if (line[idx] == ' ') { indent += 1; ++idx; }
                else if (line[idx] == '\t') { indent += 4; ++idx; }
                else break;
            }
            if (indent > 3 || idx >= line.Length || line[idx] != '#') return false;
            int hashEnd = idx;
            while (hashEnd < line.Length && line[hashEnd] == '#' && hashEnd - idx < 6) ++hashEnd;
            if (hashEnd >= line.Length || (line[hashEnd] != ' ' && line[hashEnd] != '\t')) return false;

            level = hashEnd - idx;
            int pEnd = hashEnd;
            while (pEnd < line.Length && (line[pEnd] == ' ' || line[pEnd] == '\t')) ++pEnd;
            prefixEnd = pEnd;
            contentStart = pEnd;

            int cEnd = line.Length;
            while (cEnd > contentStart && (line[cEnd - 1] == ' ' || line[cEnd - 1] == '\t')) --cEnd;
            int hashTrim = cEnd;
            while (hashTrim > contentStart && line[hashTrim - 1] == '#') --hashTrim;
            if (hashTrim < cEnd && (hashTrim == contentStart || line[hashTrim - 1] == ' ' || line[hashTrim - 1] == '\t'))
            {
                int trailStart = hashTrim;
                while (trailStart > contentStart && (line[trailStart - 1] == ' ' || line[trailStart - 1] == '\t')) --trailStart;
                contentEnd = trailStart;
                trailingStart = trailStart;
                trailingEnd = line.Length;
            }
            else
            {
                contentEnd = line.Length;
                trailingStart = line.Length;
                trailingEnd = line.Length;
            }
            return true;
        }

        static bool TryMatchListRange(string line, int offset, out int indentSpaces, out int markerStart,
            out int markerEnd, out bool isTask, out bool isChecked, out int taskStart, out int taskEnd,
            out int bodyStart)
        {
            indentSpaces = 0;
            markerStart = offset;
            markerEnd = offset;
            isTask = false;
            isChecked = false;
            taskStart = offset;
            taskEnd = offset;
            bodyStart = offset;

            string slice = offset == 0 ? line : line.Substring(offset);
            if (IsHorizontalRule(slice)) return false;

            int idx = offset;
            while (idx < line.Length)
            {
                if (line[idx] == ' ') { indentSpaces += 1; ++idx; }
                else if (line[idx] == '\t') { indentSpaces += 4; ++idx; }
                else break;
            }
            if (idx >= line.Length) return false;

            char ch = line[idx];
            if ((ch == '-' || ch == '*' || ch == '+') &&
                idx + 1 < line.Length && (line[idx + 1] == ' ' || line[idx + 1] == '\t'))
            {
                markerStart = idx;
                markerEnd = idx + 1;
                int after = idx + 2;
                if (after + 3 <= line.Length && line[after] == '[' &&
                    (line[after + 1] == ' ' || line[after + 1] == 'x' || line[after + 1] == 'X') &&
                    line[after + 2] == ']' &&
                    (after + 3 == line.Length || line[after + 3] == ' ' || line[after + 3] == '\t'))
                {
                    isTask = true;
                    isChecked = line[after + 1] == 'x' || line[after + 1] == 'X';
                    taskStart = after;
                    taskEnd = after + 3;
                    bodyStart = after + 3 < line.Length ? after + 4 : after + 3;
                }
                else
                {
                    bodyStart = after;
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
                        markerStart = idx;
                        markerEnd = numEnd + 1;
                        bodyStart = numEnd + 2;
                        return true;
                    }
                }
            }
            return false;
        }

        static int FindClosingDelimiterInRange(string text, int start, int end, string marker, bool requireWordBoundary)
        {
            int len = marker.Length;
            for (int pos = start; pos <= end - len; ++pos)
            {
                if (text[pos] == '\\' && pos + 1 < end && IsEscapablePunctuation(text[pos + 1]))
                {
                    ++pos;
                    continue;
                }
                if (text[pos] == '`')
                {
                    int run = 0;
                    while (pos + run < end && text[pos + run] == '`') ++run;
                    int close = text.IndexOf(new string('`', run), pos + run, end - (pos + run), StringComparison.Ordinal);
                    if (close >= 0) { pos = close + run - 1; continue; }
                }
                if (String.CompareOrdinal(text, pos, marker, 0, len) != 0)
                    continue;
                if (pos == start) continue;
                char prev = text[pos - 1];
                if (prev == ' ' || prev == '\t') continue;
                if (requireWordBoundary && pos + len < end && Char.IsLetterOrDigit(text[pos + len]))
                    continue;
                if (len == 1 && pos + 1 < end && text[pos + 1] == marker[0])
                    continue;
                return pos;
            }
            return -1;
        }

        static void AnalyzeInlineSpans(string line, int start, int end, int depth,
            MdLiveSpanStyle inherited, List<MdLiveSpan> spans)
        {
            if (start >= end) return;
            if (depth >= MaxNestingDepth)
            {
                AddLiveSpan(spans, start, end - start, inherited);
                return;
            }

            int plainStart = start;
            int i = start;
            while (i < end)
            {
                char ch = line[i];

                // Backslash escape for ASCII punctuation.
                if (ch == '\\' && i + 1 < end && IsEscapablePunctuation(line[i + 1]))
                {
                    AddLiveSpan(spans, plainStart, i - plainStart, inherited);
                    AddLiveSpan(spans, i, 1, inherited | MdLiveSpanStyle.Syntax);
                    AddLiveSpan(spans, i + 1, 1, inherited);
                    i += 2;
                    plainStart = i;
                    continue;
                }

                // Inline code span.
                if (ch == '`')
                {
                    int run = 1;
                    while (i + run < end && line[i + run] == '`') ++run;
                    string ticks = new string('`', run);
                    int close = (i + run < end)
                        ? line.IndexOf(ticks, i + run, end - (i + run), StringComparison.Ordinal)
                        : -1;
                    if (close > i + run)
                    {
                        AddLiveSpan(spans, plainStart, i - plainStart, inherited);
                        AddLiveSpan(spans, i, run, inherited | MdLiveSpanStyle.Syntax | MdLiveSpanStyle.Code);
                        AddLiveSpan(spans, i + run, close - (i + run), inherited | MdLiveSpanStyle.Code);
                        AddLiveSpan(spans, close, run, inherited | MdLiveSpanStyle.Syntax | MdLiveSpanStyle.Code);
                        i = close + run;
                        plainStart = i;
                        continue;
                    }
                    i += run;
                    continue;
                }

                // Inline link [label](url).
                if (ch == '[')
                {
                    int closeBracket = -1;
                    for (int k = i + 1; k < end; ++k)
                    {
                        if (line[k] == '\\' && k + 1 < end) { ++k; continue; }
                        if (line[k] == ']') { closeBracket = k; break; }
                        if (line[k] == '[') break;
                    }
                    if (closeBracket > i + 1 && closeBracket + 1 < end && line[closeBracket + 1] == '(')
                    {
                        int closeParen = line.IndexOf(')', closeBracket + 2, end - (closeBracket + 2));
                        if (closeParen > closeBracket + 2)
                        {
                            string url = line.Substring(closeBracket + 2, closeParen - (closeBracket + 2)).Trim();
                            if (IsAllowedLinkUrl(url))
                            {
                                AddLiveSpan(spans, plainStart, i - plainStart, inherited);
                                AddLiveSpan(spans, i, 1, inherited | MdLiveSpanStyle.Syntax);
                                AnalyzeInlineSpans(line, i + 1, closeBracket, depth + 1,
                                    inherited | MdLiveSpanStyle.Link, spans);
                                AddLiveSpan(spans, closeBracket, 1, inherited | MdLiveSpanStyle.Syntax);
                                AddLiveSpan(spans, closeBracket + 1, closeParen - closeBracket, inherited | MdLiveSpanStyle.LinkUrl);
                                i = closeParen + 1;
                                plainStart = i;
                                continue;
                            }
                        }
                    }
                }

                // Bold+Italic (***)
                if (i + 2 < end && ch == '*' && line[i + 1] == '*' && line[i + 2] == '*')
                {
                    if (i + 3 < end && line[i + 3] != ' ' && line[i + 3] != '\t')
                    {
                        int close = FindClosingDelimiterInRange(line, i + 3, end, "***", false);
                        if (close > i + 3)
                        {
                            AddLiveSpan(spans, plainStart, i - plainStart, inherited);
                            AddLiveSpan(spans, i, 3, inherited | MdLiveSpanStyle.Syntax);
                            AnalyzeInlineSpans(line, i + 3, close, depth + 1,
                                inherited | MdLiveSpanStyle.Bold | MdLiveSpanStyle.Italic, spans);
                            AddLiveSpan(spans, close, 3, inherited | MdLiveSpanStyle.Syntax);
                            i = close + 3;
                            plainStart = i;
                            continue;
                        }
                    }
                }

                // Bold (** or __)
                if (i + 1 < end && ((ch == '*' && line[i + 1] == '*') || (ch == '_' && line[i + 1] == '_')))
                {
                    bool isUnderscore = ch == '_';
                    bool validStart = !isUnderscore || i == start || !Char.IsLetterOrDigit(line[i - 1]);
                    if (validStart && i + 2 < end && line[i + 2] != ' ' && line[i + 2] != '\t')
                    {
                        string marker = isUnderscore ? "__" : "**";
                        int close = FindClosingDelimiterInRange(line, i + 2, end, marker, isUnderscore);
                        if (close > i + 2)
                        {
                            AddLiveSpan(spans, plainStart, i - plainStart, inherited);
                            AddLiveSpan(spans, i, 2, inherited | MdLiveSpanStyle.Syntax);
                            AnalyzeInlineSpans(line, i + 2, close, depth + 1,
                                inherited | MdLiveSpanStyle.Bold, spans);
                            AddLiveSpan(spans, close, 2, inherited | MdLiveSpanStyle.Syntax);
                            i = close + 2;
                            plainStart = i;
                            continue;
                        }
                    }
                }

                // Strikethrough (~~)
                if (i + 1 < end && ch == '~' && line[i + 1] == '~')
                {
                    if (i + 2 < end && line[i + 2] != ' ' && line[i + 2] != '\t')
                    {
                        int close = FindClosingDelimiterInRange(line, i + 2, end, "~~", false);
                        if (close > i + 2)
                        {
                            AddLiveSpan(spans, plainStart, i - plainStart, inherited);
                            AddLiveSpan(spans, i, 2, inherited | MdLiveSpanStyle.Syntax);
                            AnalyzeInlineSpans(line, i + 2, close, depth + 1,
                                inherited | MdLiveSpanStyle.Strikethrough, spans);
                            AddLiveSpan(spans, close, 2, inherited | MdLiveSpanStyle.Syntax);
                            i = close + 2;
                            plainStart = i;
                            continue;
                        }
                    }
                }

                // Italic (* or _)
                if (ch == '*' || ch == '_')
                {
                    bool isUnderscore = ch == '_';
                    bool validStart = !isUnderscore || i == start || !Char.IsLetterOrDigit(line[i - 1]);
                    if (validStart && i + 1 < end && line[i + 1] != ' ' && line[i + 1] != '\t' && line[i + 1] != ch)
                    {
                        string marker = isUnderscore ? "_" : "*";
                        int close = FindClosingDelimiterInRange(line, i + 1, end, marker, isUnderscore);
                        if (close > i + 1)
                        {
                            AddLiveSpan(spans, plainStart, i - plainStart, inherited);
                            AddLiveSpan(spans, i, 1, inherited | MdLiveSpanStyle.Syntax);
                            AnalyzeInlineSpans(line, i + 1, close, depth + 1,
                                inherited | MdLiveSpanStyle.Italic, spans);
                            AddLiveSpan(spans, close, 1, inherited | MdLiveSpanStyle.Syntax);
                            i = close + 1;
                            plainStart = i;
                            continue;
                        }
                    }
                }

                ++i;
            }
            AddLiveSpan(spans, plainStart, end - plainStart, inherited);
        }

        internal static List<MdLiveLineLayout> AnalyzeLiveLines(string[] lines)
        {
            var result = new List<MdLiveLineLayout>(lines != null ? lines.Length : 0);
            if (lines == null || lines.Length == 0) return result;

            bool inFence = false;
            char fenceChar = '\0';
            int fenceLen = 0;
            int lastFenceIndex = -1;

            for (int i = 0; i < lines.Length; ++i)
            {
                string line = lines[i] ?? "";
                var layout = new MdLiveLineLayout { IsFirstLine = (i == 0) };

                if (inFence)
                {
                    if (IsFenceClose(line, fenceChar, fenceLen))
                    {
                        layout.Kind = MdLiveBlockKind.CodeFenceClose;
                        layout.IsLastCodeLine = true;
                        AddLiveSpan(layout.Spans, 0, line.Length, MdLiveSpanStyle.Syntax);
                        inFence = false;
                        lastFenceIndex = -1;
                    }
                    else
                    {
                        layout.Kind = MdLiveBlockKind.CodeFenceBody;
                        lastFenceIndex = i;
                    }
                    result.Add(layout);
                    continue;
                }

                char fc;
                int fl;
                string lang;
                if (TryParseFenceStart(line, out fc, out fl, out lang))
                {
                    layout.Kind = MdLiveBlockKind.CodeFenceOpen;
                    inFence = true;
                    fenceChar = fc;
                    fenceLen = fl;
                    lastFenceIndex = i;

                    int idx;
                    MeasureIndent(line, out idx);
                    int fenceEnd = idx + fl;
                    AddLiveSpan(layout.Spans, idx, fl, MdLiveSpanStyle.Syntax);
                    if (fenceEnd < line.Length && !String.IsNullOrEmpty(lang))
                    {
                        int langStart = fenceEnd;
                        while (langStart < line.Length && (line[langStart] == ' ' || line[langStart] == '\t')) ++langStart;
                        int langEnd = line.Length;
                        while (langEnd > langStart && (line[langEnd - 1] == ' ' || line[langEnd - 1] == '\t')) --langEnd;
                        AddLiveSpan(layout.Spans, langStart, langEnd - langStart, MdLiveSpanStyle.FenceLang);
                    }
                    result.Add(layout);
                    continue;
                }

                // Blockquote prefix peeling (> or > > ...)
                int quoteDepth = 0;
                int offset = 0;
                while (quoteDepth < MaxNestingDepth)
                {
                    int indent = 0;
                    int idx = offset;
                    while (idx < line.Length)
                    {
                        if (line[idx] == ' ') { indent += 1; ++idx; }
                        else if (line[idx] == '\t') { indent += 4; ++idx; }
                        else break;
                    }
                    if (indent > 3 || idx >= line.Length || line[idx] != '>') break;
                    int next = idx + 1;
                    if (next < line.Length && line[next] == ' ') ++next;
                    AddLiveSpan(layout.Spans, idx, next - idx, MdLiveSpanStyle.Syntax);
                    offset = next;
                    ++quoteDepth;
                }

                if (quoteDepth > 0)
                {
                    layout.Kind = MdLiveBlockKind.Blockquote;
                    layout.QuoteDepth = quoteDepth;
                    int hLevel, pEnd, cStart, cEnd, tStart, tEnd;
                    int listIndent, mStart, mEnd, taskS, taskE, bStart;
                    bool isTask, isChecked;
                    if (TryMatchHeadingRange(line, offset, out hLevel, out pEnd, out cStart, out cEnd, out tStart, out tEnd))
                    {
                        layout.HeadingLevel = hLevel;
                        AddLiveSpan(layout.Spans, offset, pEnd - offset, MdLiveSpanStyle.HeadingPrefix);
                        AnalyzeInlineSpans(line, cStart, cEnd, 0, MdLiveSpanStyle.None, layout.Spans);
                        AddLiveSpan(layout.Spans, tStart, tEnd - tStart, MdLiveSpanStyle.HeadingPrefix);
                    }
                    else if (TryMatchListRange(line, offset, out listIndent, out mStart, out mEnd,
                        out isTask, out isChecked, out taskS, out taskE, out bStart))
                    {
                        AddLiveSpan(layout.Spans, mStart, mEnd - mStart, MdLiveSpanStyle.ListMarker);
                        if (isTask)
                        {
                            AddLiveSpan(layout.Spans, taskS, taskE - taskS,
                                isChecked ? MdLiveSpanStyle.TaskChecked : MdLiveSpanStyle.TaskUnchecked);
                        }
                        AnalyzeInlineSpans(line, bStart, line.Length, 0,
                            isTask && isChecked ? MdLiveSpanStyle.TaskDoneText : MdLiveSpanStyle.None, layout.Spans);
                    }
                    else
                    {
                        AnalyzeInlineSpans(line, offset, line.Length, 0, MdLiveSpanStyle.None, layout.Spans);
                    }
                    result.Add(layout);
                    continue;
                }

                if (IsHorizontalRule(line))
                {
                    layout.Kind = MdLiveBlockKind.HorizontalRule;
                    AddLiveSpan(layout.Spans, 0, line.Length, MdLiveSpanStyle.Syntax);
                    result.Add(layout);
                    continue;
                }

                int headingLevel, hPrefixEnd, hContentStart, hContentEnd, hTrailStart, hTrailEnd;
                if (TryMatchHeadingRange(line, 0, out headingLevel, out hPrefixEnd,
                    out hContentStart, out hContentEnd, out hTrailStart, out hTrailEnd))
                {
                    layout.Kind = MdLiveBlockKind.Heading;
                    layout.HeadingLevel = headingLevel;
                    AddLiveSpan(layout.Spans, 0, hPrefixEnd, MdLiveSpanStyle.HeadingPrefix);
                    AnalyzeInlineSpans(line, hContentStart, hContentEnd, 0, MdLiveSpanStyle.None, layout.Spans);
                    AddLiveSpan(layout.Spans, hTrailStart, hTrailEnd - hTrailStart, MdLiveSpanStyle.HeadingPrefix);
                    result.Add(layout);
                    continue;
                }

                int lIndent, lmStart, lmEnd, ltStart, ltEnd, lbStart;
                bool lIsTask, lIsChecked;
                if (TryMatchListRange(line, 0, out lIndent, out lmStart, out lmEnd,
                    out lIsTask, out lIsChecked, out ltStart, out ltEnd, out lbStart))
                {
                    layout.Kind = MdLiveBlockKind.ListItem;
                    layout.ListIndentSpaces = lIndent;
                    layout.ListMarkerStart = lmStart;
                    layout.ListMarkerEnd = lmEnd;
                    layout.ListTaskStart = ltStart;
                    layout.ListTaskEnd = ltEnd;
                    layout.ListBodyStart = lbStart;
                    layout.IsTask = lIsTask;
                    layout.IsTaskChecked = lIsChecked;
                    AddLiveSpan(layout.Spans, lmStart, lmEnd - lmStart, MdLiveSpanStyle.ListMarker);
                    if (lIsTask)
                    {
                        AddLiveSpan(layout.Spans, ltStart, ltEnd - ltStart,
                            lIsChecked ? MdLiveSpanStyle.TaskChecked : MdLiveSpanStyle.TaskUnchecked);
                    }
                    AnalyzeInlineSpans(line, lbStart, line.Length, 0,
                        lIsTask && lIsChecked ? MdLiveSpanStyle.TaskDoneText : MdLiveSpanStyle.None, layout.Spans);
                    result.Add(layout);
                    continue;
                }

                layout.Kind = MdLiveBlockKind.Paragraph;
                AnalyzeInlineSpans(line, 0, line.Length, 0, MdLiveSpanStyle.None, layout.Spans);
                result.Add(layout);
            }

            // Close visual bottom border on an unclosed code fence at EOF.
            if (inFence && lastFenceIndex >= 0 && lastFenceIndex < result.Count)
                result[lastFenceIndex].IsLastCodeLine = true;

            // Link consecutive blockquote lines so the left accent border renders seamlessly.
            for (int i = 0; i < result.Count; ++i)
            {
                if (result[i].Kind != MdLiveBlockKind.Blockquote) continue;
                if (i > 0 && result[i - 1].Kind == MdLiveBlockKind.Blockquote &&
                    result[i - 1].QuoteDepth == result[i].QuoteDepth)
                    result[i].QuotePrevSame = true;
                if (i + 1 < result.Count && result[i + 1].Kind == MdLiveBlockKind.Blockquote &&
                    result[i + 1].QuoteDepth == result[i].QuoteDepth)
                    result[i].QuoteNextSame = true;
            }

            return result;
        }

        static TextPointer AdvanceTextPointer(TextPointer cur, ref int curOffset, int targetOffset, TextPointer limit)
        {
            while (cur != null && curOffset < targetOffset && cur.CompareTo(limit) < 0)
            {
                TextPointerContext ctx = cur.GetPointerContext(LogicalDirection.Forward);
                if (ctx == TextPointerContext.Text)
                {
                    int runLen = cur.GetTextRunLength(LogicalDirection.Forward);
                    int need = targetOffset - curOffset;
                    if (need <= runLen)
                    {
                        curOffset = targetOffset;
                        return cur.GetPositionAtOffset(need, LogicalDirection.Forward);
                    }
                    curOffset += runLen;
                    cur = cur.GetPositionAtOffset(runLen, LogicalDirection.Forward);
                }
                else
                {
                    cur = cur.GetNextContextPosition(LogicalDirection.Forward);
                }
            }
            return cur ?? limit;
        }

        static double MeasureRunWidth(string text, int start, int end, FontFamily family, double fontSizeDip, FontWeight weight)
        {
            if (String.IsNullOrEmpty(text) || start < 0 || end <= start || start >= text.Length)
                return 0.0;
            int clampedEnd = Math.Min(text.Length, end);
            string slice = text.Substring(start, clampedEnd - start);
            var typeface = new Typeface(family, FontStyles.Normal, weight, FontStretches.Normal);
#pragma warning disable 618
            var formatted = new FormattedText(
                slice,
                CultureInfo.CurrentUICulture,
                FlowDirection.LeftToRight,
                typeface,
                fontSizeDip,
                LiveInk);
#pragma warning restore 618
            return formatted.WidthIncludingTrailingWhitespace;
        }

        static double MeasureListPrefixWidth(string text, MdLiveLineLayout layout, FontFamily baseFont,
            double baseFontSizeDip, double inlineCodeSize)
        {
            if (String.IsNullOrEmpty(text) || layout.ListBodyStart <= 0)
                return Math.Round(baseFontSizeDip);
            double width = 0.0;
            width += MeasureRunWidth(text, 0, layout.ListMarkerStart, baseFont, baseFontSizeDip, FontWeights.Normal);
            width += MeasureRunWidth(text, layout.ListMarkerStart, layout.ListMarkerEnd, baseFont, baseFontSizeDip, FontWeights.SemiBold);
            if (layout.IsTask)
            {
                width += MeasureRunWidth(text, layout.ListMarkerEnd, layout.ListTaskStart, baseFont, baseFontSizeDip, FontWeights.Normal);
                width += MeasureRunWidth(text, layout.ListTaskStart, layout.ListTaskEnd, LiveMonoFont, inlineCodeSize,
                    layout.IsTaskChecked ? FontWeights.SemiBold : FontWeights.Normal);
                width += MeasureRunWidth(text, layout.ListTaskEnd, layout.ListBodyStart, baseFont, baseFontSizeDip, FontWeights.Normal);
            }
            else
            {
                width += MeasureRunWidth(text, layout.ListMarkerEnd, layout.ListBodyStart, baseFont, baseFontSizeDip, FontWeights.Normal);
            }
            return Math.Max(0.0, Math.Min(baseFontSizeDip * 12.0, width));
        }

        internal static void ApplyLiveParagraphStyle(Paragraph para, string text, MdLiveLineLayout layout,
            FontFamily baseFont, double baseFontSizeDip, double bodyLineHeight)
        {
            double codeSize = Math.Max(12.0, Math.Round(baseFontSizeDip * 0.84));
            double inlineCodeSize = Math.Max(12.0, Math.Round(baseFontSizeDip * 0.88));
            double linkUrlSize = Math.Max(11.0, Math.Round(baseFontSizeDip * 0.80));
            double headingPrefixSize = Math.Max(12.0, Math.Round(baseFontSizeDip * 0.85));

            // Clear all inline formatting so removed markers immediately revert to clean text.
            if (!String.IsNullOrEmpty(text))
            {
                var full = new TextRange(para.ContentStart, para.ContentEnd);
                full.ClearAllProperties();
            }

            // Reset block-level defaults first. Every block snaps to exact multiples of bodyLineHeight
            // so the stationery horizontal writing rules stay aligned across headings, lists, quotes, HRs, and code blocks.
            para.FontFamily = baseFont;
            para.FontSize = baseFontSizeDip;
            para.FontWeight = FontWeights.Normal;
            para.FontStyle = FontStyles.Normal;
            para.Foreground = LiveInk;
            para.Background = Brushes.Transparent;
            para.BorderBrush = null;
            para.BorderThickness = new Thickness(0);
            para.Padding = new Thickness(0);
            para.Margin = new Thickness(0);
            para.TextIndent = 0;
            para.LineHeight = bodyLineHeight;
            para.LineStackingStrategy = LineStackingStrategy.BlockLineHeight;

            double activeFontSize = baseFontSizeDip;

            switch (layout.Kind)
            {
                case MdLiveBlockKind.Heading:
                {
                    int idx = Math.Max(0, Math.Min(5, layout.HeadingLevel - 1));
                    double size = Math.Round(baseFontSizeDip * LiveHeadingMultipliers[idx]);
                    activeFontSize = size;
                    para.FontSize = size;
                    para.FontWeight = FontWeights.SemiBold;
                    para.Foreground = layout.HeadingLevel <= 2 ? LiveGold : LiveInk;
                    break;
                }
                case MdLiveBlockKind.Blockquote:
                {
                    para.BorderBrush = LiveQuoteBorder;
                    para.BorderThickness = new Thickness(3, 0, 0, 0);
                    para.Padding = new Thickness(14, 0, 0, 0);
                    double left = Math.Max(0, layout.QuoteDepth - 1) * 16.0;
                    para.Margin = new Thickness(left, 0, 0, 0);
                    para.Foreground = LiveSoftInk;
                    if (layout.HeadingLevel > 0)
                    {
                        int idx = Math.Max(0, Math.Min(5, layout.HeadingLevel - 1));
                        double size = Math.Round(baseFontSizeDip * LiveHeadingMultipliers[idx]);
                        activeFontSize = size;
                        para.FontSize = size;
                        para.FontWeight = FontWeights.SemiBold;
                        para.Foreground = layout.HeadingLevel <= 2 ? LiveGold : LiveSoftInk;
                    }
                    break;
                }
                case MdLiveBlockKind.ListItem:
                {
                    int level = Math.Min(6, layout.ListIndentSpaces / 2);
                    double leftBase = level * Math.Round(baseFontSizeDip * 0.55);
                    double hang = MeasureListPrefixWidth(text, layout, baseFont, baseFontSizeDip, inlineCodeSize);
                    para.Margin = new Thickness(leftBase + hang, 0, 0, 0);
                    para.TextIndent = -hang;
                    break;
                }
                case MdLiveBlockKind.CodeFenceOpen:
                {
                    activeFontSize = codeSize;
                    int vBorder = layout.IsLastCodeLine ? 2 : 1;
                    para.FontFamily = LiveMonoFont;
                    para.FontSize = codeSize;
                    para.LineHeight = Math.Max(14.0, bodyLineHeight - vBorder);
                    para.Foreground = LiveSyntax;
                    para.Background = LiveCodeBlockBg;
                    para.BorderBrush = LiveCodeBorder;
                    para.BorderThickness = new Thickness(1, 1, 1, layout.IsLastCodeLine ? 1 : 0);
                    para.Padding = new Thickness(14, 0, 14, 0);
                    break;
                }
                case MdLiveBlockKind.CodeFenceBody:
                {
                    activeFontSize = codeSize;
                    int vBorder = layout.IsLastCodeLine ? 1 : 0;
                    para.FontFamily = LiveMonoFont;
                    para.FontSize = codeSize;
                    para.LineHeight = Math.Max(14.0, bodyLineHeight - vBorder);
                    para.Foreground = LiveInk;
                    para.Background = LiveCodeBlockBg;
                    para.BorderBrush = LiveCodeBorder;
                    para.BorderThickness = new Thickness(1, 0, 1, layout.IsLastCodeLine ? 1 : 0);
                    para.Padding = new Thickness(14, 0, 14, 0);
                    break;
                }
                case MdLiveBlockKind.CodeFenceClose:
                {
                    activeFontSize = codeSize;
                    para.FontFamily = LiveMonoFont;
                    para.FontSize = codeSize;
                    para.LineHeight = Math.Max(14.0, bodyLineHeight - 1);
                    para.Foreground = LiveSyntax;
                    para.Background = LiveCodeBlockBg;
                    para.BorderBrush = LiveCodeBorder;
                    para.BorderThickness = new Thickness(1, 0, 1, 1);
                    para.Padding = new Thickness(14, 0, 14, 0);
                    break;
                }
                case MdLiveBlockKind.HorizontalRule:
                {
                    double hrSize = Math.Max(10.0, Math.Round(baseFontSizeDip * 0.65));
                    activeFontSize = hrSize;
                    para.FontSize = hrSize;
                    para.LineHeight = Math.Max(14.0, bodyLineHeight - 1);
                    para.Foreground = LiveHrMarker;
                    para.BorderBrush = LiveQuoteBorder;
                    para.BorderThickness = new Thickness(0, 0, 0, 1);
                    break;
                }
            }

            if (String.IsNullOrEmpty(text) || layout.Spans.Count == 0)
                return;

            TextPointer limit = para.ContentEnd;
            TextPointer cur = para.ContentStart;
            int curOffset = 0;

            for (int i = 0; i < layout.Spans.Count; ++i)
            {
                MdLiveSpan span = layout.Spans[i];
                if (span.Length <= 0 || span.Start >= text.Length) continue;
                int spanEnd = Math.Min(text.Length, span.Start + span.Length);
                if (spanEnd <= span.Start) continue;

                cur = AdvanceTextPointer(cur, ref curOffset, span.Start, limit);
                TextPointer rangeStart = cur;
                cur = AdvanceTextPointer(cur, ref curOffset, spanEnd, limit);
                TextPointer rangeEnd = cur;

                var tr = new TextRange(rangeStart, rangeEnd);
                MdLiveSpanStyle st = span.Style;

                if ((st & MdLiveSpanStyle.HeadingPrefix) != 0)
                {
                    tr.ApplyPropertyValue(TextElement.ForegroundProperty, LiveSyntax);
                    tr.ApplyPropertyValue(TextElement.FontWeightProperty, FontWeights.Normal);
                    tr.ApplyPropertyValue(TextElement.FontSizeProperty, headingPrefixSize);
                    continue;
                }
                if ((st & MdLiveSpanStyle.FenceLang) != 0)
                {
                    tr.ApplyPropertyValue(TextElement.ForegroundProperty, LiveFenceLang);
                    tr.ApplyPropertyValue(TextElement.FontStyleProperty, FontStyles.Italic);
                    continue;
                }
                if ((st & MdLiveSpanStyle.ListMarker) != 0)
                {
                    tr.ApplyPropertyValue(TextElement.ForegroundProperty, LiveGold);
                    tr.ApplyPropertyValue(TextElement.FontWeightProperty, FontWeights.SemiBold);
                    continue;
                }
                if ((st & MdLiveSpanStyle.TaskUnchecked) != 0)
                {
                    tr.ApplyPropertyValue(TextElement.FontFamilyProperty, LiveMonoFont);
                    tr.ApplyPropertyValue(TextElement.FontSizeProperty, inlineCodeSize);
                    tr.ApplyPropertyValue(TextElement.ForegroundProperty, LiveSoftInk);
                    continue;
                }
                if ((st & MdLiveSpanStyle.TaskChecked) != 0)
                {
                    tr.ApplyPropertyValue(TextElement.FontFamilyProperty, LiveMonoFont);
                    tr.ApplyPropertyValue(TextElement.FontSizeProperty, inlineCodeSize);
                    tr.ApplyPropertyValue(TextElement.ForegroundProperty, LiveGold);
                    tr.ApplyPropertyValue(TextElement.FontWeightProperty, FontWeights.SemiBold);
                    continue;
                }
                if ((st & MdLiveSpanStyle.LinkUrl) != 0)
                {
                    tr.ApplyPropertyValue(TextElement.ForegroundProperty, LiveLinkUrl);
                    tr.ApplyPropertyValue(TextElement.FontSizeProperty, Math.Min(activeFontSize, linkUrlSize));
                    tr.ApplyPropertyValue(TextElement.FontWeightProperty, FontWeights.Normal);
                    continue;
                }
                if ((st & MdLiveSpanStyle.Syntax) != 0)
                {
                    tr.ApplyPropertyValue(TextElement.ForegroundProperty, LiveSyntax);
                    tr.ApplyPropertyValue(TextElement.FontWeightProperty, FontWeights.Normal);
                    tr.ApplyPropertyValue(TextElement.FontStyleProperty, FontStyles.Normal);
                    if ((st & MdLiveSpanStyle.Code) != 0)
                    {
                        tr.ApplyPropertyValue(TextElement.FontFamilyProperty, LiveMonoFont);
                        tr.ApplyPropertyValue(TextElement.FontSizeProperty, Math.Min(activeFontSize, inlineCodeSize));
                        tr.ApplyPropertyValue(TextElement.BackgroundProperty, LiveCodeBg);
                    }
                    continue;
                }

                if ((st & MdLiveSpanStyle.Code) != 0)
                {
                    tr.ApplyPropertyValue(TextElement.FontFamilyProperty, LiveMonoFont);
                    tr.ApplyPropertyValue(TextElement.FontSizeProperty, Math.Min(activeFontSize, inlineCodeSize));
                    tr.ApplyPropertyValue(TextElement.BackgroundProperty, LiveCodeBg);
                    tr.ApplyPropertyValue(TextElement.ForegroundProperty, LiveCodeFg);
                }
                if ((st & MdLiveSpanStyle.Bold) != 0)
                {
                    tr.ApplyPropertyValue(TextElement.FontWeightProperty, FontWeights.Bold);
                    if ((st & MdLiveSpanStyle.Code) == 0 && (st & MdLiveSpanStyle.Link) == 0 &&
                        (st & MdLiveSpanStyle.TaskDoneText) == 0 && (st & MdLiveSpanStyle.Strikethrough) == 0 &&
                        layout.Kind != MdLiveBlockKind.Heading)
                    {
                        tr.ApplyPropertyValue(TextElement.ForegroundProperty, LiveBoldInk);
                    }
                }
                if ((st & MdLiveSpanStyle.Italic) != 0)
                {
                    tr.ApplyPropertyValue(TextElement.FontStyleProperty, FontStyles.Italic);
                }
                bool isLink = (st & MdLiveSpanStyle.Link) != 0;
                bool isStrike = (st & MdLiveSpanStyle.Strikethrough) != 0 || (st & MdLiveSpanStyle.TaskDoneText) != 0;
                if (isLink)
                {
                    tr.ApplyPropertyValue(TextElement.ForegroundProperty, LiveGold);
                }
                if (isStrike && !isLink && (st & MdLiveSpanStyle.Code) == 0)
                {
                    tr.ApplyPropertyValue(TextElement.ForegroundProperty, LiveStrikeInk);
                }
                if (isLink && isStrike)
                {
                    var decs = new TextDecorationCollection();
                    decs.Add(TextDecorations.Underline);
                    decs.Add(TextDecorations.Strikethrough);
                    decs.Freeze();
                    tr.ApplyPropertyValue(Inline.TextDecorationsProperty, decs);
                }
                else if (isLink)
                {
                    tr.ApplyPropertyValue(Inline.TextDecorationsProperty, TextDecorations.Underline);
                }
                else if (isStrike)
                {
                    tr.ApplyPropertyValue(Inline.TextDecorationsProperty, TextDecorations.Strikethrough);
                }
            }
        }
    }
}
