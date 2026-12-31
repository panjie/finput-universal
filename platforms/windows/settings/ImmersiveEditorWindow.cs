using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Globalization;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Documents;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Media.Animation;
using System.Windows.Media.Effects;
using System.Windows.Media.Imaging;
using System.Windows.Shapes;
using System.Windows.Threading;

namespace Finput
{
    internal sealed class ImmersiveEditorWindow
    {
        internal const string DraftFileName = "immersive_draft.txt";
        const string RecentFileName = "immersive_last_submission.txt";
        const string ImmersivePropName = "Finput.ImmersiveEditor";

        const int SW_RESTORE = 9;
        const uint MONITOR_DEFAULTTONEAREST = 2;
        const uint CF_TEXT = 1;
        const uint CF_OEMTEXT = 7;
        const uint CF_DIB = 8;
        const uint CF_UNICODETEXT = 13;
        const uint CF_HDROP = 15;
        const uint CF_LOCALE = 16;
        const uint CF_DIBV5 = 17;
        const uint GMEM_MOVEABLE = 0x0002;
        const int MaxClipboardFormatBytes = 32 * 1024 * 1024;
        const uint INPUT_KEYBOARD = 1;
        const uint KEYEVENTF_KEYUP = 0x0002;
        const ushort VK_ESCAPE = 0x1B;
        const ushort VK_SHIFT = 0x10;
        const ushort VK_CONTROL = 0x11;
        const ushort VK_MENU = 0x12;
        const ushort VK_LWIN = 0x5B;
        const ushort VK_RWIN = 0x5C;
        const ushort VK_V = 0x56;
        const uint SWP_NOZORDER = 0x0004;
        const uint SWP_NOACTIVATE = 0x0010;
        const int GWL_EXSTYLE = -20;
        const long WS_EX_LAYERED = 0x00080000L;
        const uint LWA_ALPHA = 0x00000002;
        const double EntranceWindowFadeMs = 190.0;
        const double EntranceSheetMs = 250.0;
        const double EntranceChromeDelayMs = 55.0;
        const double EntranceChromeMs = 195.0;
        const double EntranceSheetOffsetY = 26.0;
        const double EntranceSheetStartScale = 0.968;
        const uint PROCESS_QUERY_LIMITED_INFORMATION = 0x1000;
        const uint TOKEN_QUERY = 0x0008;
        const int TokenIntegrityLevel = 25;

        [StructLayout(LayoutKind.Sequential)]
        struct POINT { public int X, Y; }

        [StructLayout(LayoutKind.Sequential)]
        struct RECT { public int Left, Top, Right, Bottom; }

        [StructLayout(LayoutKind.Sequential)]
        struct MONITORINFO
        {
            public int cbSize;
            public RECT rcMonitor;
            public RECT rcWork;
            public uint dwFlags;
        }

        [StructLayout(LayoutKind.Sequential)]
        struct INPUT
        {
            public uint type;
            public InputUnion U;
        }

        [StructLayout(LayoutKind.Explicit)]
        struct InputUnion
        {
            [FieldOffset(0)] public KEYBDINPUT ki;
            [FieldOffset(0)] public MOUSEINPUT mi;
        }

        [StructLayout(LayoutKind.Sequential)]
        struct KEYBDINPUT
        {
            public ushort wVk;
            public ushort wScan;
            public uint dwFlags;
            public uint time;
            public IntPtr dwExtraInfo;
        }

        [StructLayout(LayoutKind.Sequential)]
        struct MOUSEINPUT
        {
            public int dx, dy;
            public uint mouseData, dwFlags, time;
            public IntPtr dwExtraInfo;
        }

        [StructLayout(LayoutKind.Sequential)]
        struct SID_AND_ATTRIBUTES
        {
            public IntPtr Sid;
            public uint Attributes;
        }

        [StructLayout(LayoutKind.Sequential)]
        struct TOKEN_MANDATORY_LABEL
        {
            public SID_AND_ATTRIBUTES Label;
        }

        [DllImport("user32.dll")] static extern IntPtr MonitorFromWindow(IntPtr hwnd, uint dwFlags);
        [DllImport("user32.dll")] static extern IntPtr MonitorFromPoint(POINT pt, uint dwFlags);
        [DllImport("user32.dll")] static extern bool GetMonitorInfo(IntPtr hMonitor, ref MONITORINFO lpmi);
        [DllImport("user32.dll")] static extern bool GetCursorPos(out POINT lpPoint);
        [DllImport("user32.dll")] static extern bool IsWindow(IntPtr hwnd);
        [DllImport("user32.dll")] static extern bool IsIconic(IntPtr hwnd);
        [DllImport("user32.dll")] static extern bool ShowWindow(IntPtr hwnd, int nCmdShow);
        [DllImport("user32.dll")] static extern bool SetForegroundWindow(IntPtr hwnd);
        [DllImport("user32.dll")] static extern IntPtr GetForegroundWindow();
        [DllImport("user32.dll")] static extern bool BringWindowToTop(IntPtr hwnd);
        [DllImport("user32.dll")] static extern IntPtr SetActiveWindow(IntPtr hwnd);
        [DllImport("user32.dll")] static extern IntPtr SetFocus(IntPtr hwnd);
        [DllImport("user32.dll")] static extern bool AttachThreadInput(uint idAttach, uint idAttachTo, bool fAttach);
        [DllImport("user32.dll")] static extern bool AllowSetForegroundWindow(uint dwProcessId);
        [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint processId);
        [DllImport("kernel32.dll")] static extern uint GetCurrentThreadId();
        [DllImport("user32.dll")] static extern bool SetWindowPos(IntPtr hwnd, IntPtr insertAfter, int x, int y, int cx, int cy, uint flags);
        [DllImport("user32.dll", EntryPoint = "GetWindowLongPtrW")] static extern IntPtr GetWindowLongPtr64(IntPtr hwnd, int index);
        [DllImport("user32.dll", EntryPoint = "GetWindowLongW")] static extern int GetWindowLong32(IntPtr hwnd, int index);
        [DllImport("user32.dll", EntryPoint = "SetWindowLongPtrW")] static extern IntPtr SetWindowLongPtr64(IntPtr hwnd, int index, IntPtr value);
        [DllImport("user32.dll", EntryPoint = "SetWindowLongW")] static extern int SetWindowLong32(IntPtr hwnd, int index, int value);
        [DllImport("user32.dll")] static extern bool SetLayeredWindowAttributes(IntPtr hwnd, uint crKey, byte bAlpha, uint dwFlags);
        [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern bool SetProp(IntPtr hwnd, string lpString, IntPtr hData);
        [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern IntPtr RemoveProp(IntPtr hwnd, string lpString);
        [DllImport("user32.dll")] static extern short GetAsyncKeyState(int vKey);
        [DllImport("user32.dll")] static extern uint SendInput(uint nInputs, INPUT[] pInputs, int cbSize);
        [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern uint RegisterClipboardFormat(string lpszFormat);
        [DllImport("user32.dll")] static extern bool OpenClipboard(IntPtr hWndNewOwner);
        [DllImport("user32.dll")] static extern bool CloseClipboard();
        [DllImport("user32.dll")] static extern bool EmptyClipboard();
        [DllImport("user32.dll")] static extern IntPtr GetClipboardData(uint uFormat);
        [DllImport("user32.dll")] static extern IntPtr SetClipboardData(uint uFormat, IntPtr hMem);
        [DllImport("user32.dll")] static extern bool IsClipboardFormatAvailable(uint format);
        [DllImport("user32.dll")] static extern int CountClipboardFormats();
        [DllImport("user32.dll")] static extern uint EnumClipboardFormats(uint format);
        [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClipboardFormatName(uint format, StringBuilder lpszFormatName, int cchMaxCount);
        [DllImport("user32.dll")] static extern uint GetClipboardSequenceNumber();
        [DllImport("kernel32.dll")] static extern IntPtr GlobalAlloc(uint uFlags, UIntPtr dwBytes);
        [DllImport("kernel32.dll")] static extern UIntPtr GlobalSize(IntPtr hMem);
        [DllImport("kernel32.dll")] static extern IntPtr GlobalLock(IntPtr hMem);
        [DllImport("kernel32.dll")] static extern bool GlobalUnlock(IntPtr hMem);
        [DllImport("kernel32.dll")] static extern IntPtr GlobalFree(IntPtr hMem);
        [DllImport("kernel32.dll")] static extern ushort GetUserDefaultUILanguage();
        [DllImport("kernel32.dll")] static extern IntPtr OpenProcess(uint access, bool inherit, uint pid);
        [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr handle);
        [DllImport("advapi32.dll")] static extern bool OpenProcessToken(IntPtr process, uint access, out IntPtr token);
        [DllImport("advapi32.dll")] static extern bool GetTokenInformation(IntPtr token, int infoClass, IntPtr info, uint length, out uint returnLength);
        [DllImport("advapi32.dll")] static extern IntPtr GetSidSubAuthorityCount(IntPtr pSid);
        [DllImport("advapi32.dll")] static extern IntPtr GetSidSubAuthority(IntPtr pSid, uint subAuthority);

        static readonly uint cfHtmlFormat = RegisterClipboardFormat("HTML Format");
        static readonly uint cfRtfFormat = RegisterClipboardFormat("Rich Text Format");
        static readonly uint cfDataObject = RegisterClipboardFormat("DataObject");
        static readonly uint cfOlePrivateData = RegisterClipboardFormat("Ole Private Data");
        static readonly uint cfExcludeMonitor = RegisterClipboardFormat("ExcludeClipboardContentFromMonitorProcessing");
        static readonly uint cfCanIncludeHistory = RegisterClipboardFormat("CanIncludeInClipboardHistory");
        static readonly uint cfCanUploadCloud = RegisterClipboardFormat("CanUploadToCloudClipboard");

        struct ClipboardFormatEntry
        {
            public uint Format;
            public byte[] Data;
        }

        struct EditSnapshot
        {
            public string Text;
            // Stack entries replace a range of the adjacent snapshot. A null
            // Text on lastSnapshot refers to the current formatted lines.
            public int Offset, RemoveLength;
            public int SelStart;
            public int SelLength;
            public int Tick;
            public bool Coalesceable;
        }

        const int MaxUndoEntries = 200;

        readonly string profileDir;
        readonly IntPtr targetForeground;
        readonly IntPtr targetFocus;
        readonly bool japaneseUi;
        readonly bool enhancedEffects;
        readonly bool enhancedMotion;
        readonly bool entranceAnimationEnabled;
        readonly DispatcherTimer draftTimer;
        readonly DispatcherTimer hudFadeTimer;
        readonly List<EditSnapshot> undoStack = new List<EditSnapshot>();
        readonly List<EditSnapshot> redoStack = new List<EditSnapshot>();
        DispatcherTimer focusRetryTimer;

        string currentFontName;
        string cachedLiveFontName;
        FontFamily cachedLiveFontFamily;
        int currentFontSizePt;
        bool imeComposing;
        bool exitHandled;
        bool caretScrollPending;
        bool chromeQuiet;
        int focusRetryCount;
        bool acquiredForegroundOnce;
        bool previewActive;
        readonly Dictionary<Paragraph, int> lineNumbers = new Dictionary<Paragraph, int>();
        string[] formattedLines;
        List<Paragraph> formattedParagraphs;
        int[] lineStarts;
        int lastKnownStart;
        // Only the suffix following a changed line needs new offsets.
        int LineStart(int index)
        {
            while (lastKnownStart < index)
            {
                int i = lastKnownStart++;
                lineStarts[i + 1] = lineStarts[i] + formattedLines[i].Length + 1;
            }
            return lineStarts[index];
        }
        List<MdLiveLineLayout> formattedLayouts;
        // During a typing burst the line array is authoritative. Materialize
        // a full string only for a draft, structural edit or history replay.
        string formattedText;
        bool hasFormattedLines;
        string FormattedText
        {
            get
            {
                if (!hasFormattedLines) return null;
                if (formattedText == null) formattedText = String.Join("\n", formattedLines);
                return formattedText;
            }
        }
        void InvalidateLines()
        {
            if (hasFormattedLines && lastSnapshot.Text == null)
                lastSnapshot.Text = FormattedText;
            hasFormattedLines = false;
            formattedText = null;
        }
        int formattedCount;
        bool formattingInProgress;
        bool liveFormatPending;
        Paragraph pendingParagraph;
        bool liveFlushQueued;
        bool restoringHistory;
        int typographyVersion;
        EditSnapshot lastSnapshot;

        ScrollViewer deskScroller;
        Grid sheetStack;
        Border paperHost;
        DockPanel sheetContent;
        Grid writingArea;
        Border draftBanner;
        RichTextBox editor;
        System.Windows.Controls.FlowDocumentScrollViewer previewViewer;
        ImageBrush ruledPaperBrush;
        TextBlock placeholder;
        TextBlock headerCounter;
        TextBlock hudFontLabel;
        TextBlock hudCountLabel;
        Border hudPill;
        StackPanel topActions;
        Button previewBtn;
        ScaleTransform paperScale;
        TranslateTransform paperSlide;
        TranslateTransform topActionsSlide;
        TranslateTransform hudPillSlide;
        IntPtr windowHwnd;
        bool entrancePending;
        bool entranceRunning;
        bool layeredAlphaActive;
        System.Diagnostics.Stopwatch entranceClock;

        internal Window Window { get; private set; }

        internal static bool SupportsEnhancedEffects()
        {
            return (RenderCapability.Tier >> 16) >= 2;
        }

        static IntPtr GetWindowLongPtrCompat(IntPtr hwnd, int index)
        {
            return IntPtr.Size == 8
                ? GetWindowLongPtr64(hwnd, index)
                : new IntPtr(GetWindowLong32(hwnd, index));
        }

        static IntPtr SetWindowLongPtrCompat(IntPtr hwnd, int index, IntPtr value)
        {
            return IntPtr.Size == 8
                ? SetWindowLongPtr64(hwnd, index, value)
                : new IntPtr(SetWindowLong32(hwnd, index, value.ToInt32()));
        }

        internal static bool ComputeEntranceFrame(
            double elapsedMs,
            out byte windowAlpha,
            out double sheetOffsetY,
            out double sheetScale,
            out double chromeProgress)
        {
            if (elapsedMs <= 0.0)
            {
                windowAlpha = 0;
                sheetOffsetY = EntranceSheetOffsetY;
                sheetScale = EntranceSheetStartScale;
                chromeProgress = 0.0;
                return false;
            }
            double fadeT = Math.Min(1.0, elapsedMs / EntranceWindowFadeMs);
            double fadeInv = 1.0 - fadeT;
            double fadeEase = 1.0 - fadeInv * fadeInv * fadeInv;
            windowAlpha = (byte)Math.Round(Math.Max(0.0, Math.Min(255.0, fadeEase * 255.0)));

            double sheetT = Math.Min(1.0, elapsedMs / EntranceSheetMs);
            double sheetInv = 1.0 - sheetT;
            double sheetEase = 1.0 - sheetInv * sheetInv * sheetInv * sheetInv;
            sheetOffsetY = EntranceSheetOffsetY * (1.0 - sheetEase);
            sheetScale = EntranceSheetStartScale + (1.0 - EntranceSheetStartScale) * sheetEase;

            double chromeT = Math.Max(0.0, Math.Min(1.0, (elapsedMs - EntranceChromeDelayMs) / EntranceChromeMs));
            double chromeInv = 1.0 - chromeT;
            chromeProgress = 1.0 - chromeInv * chromeInv * chromeInv;

            double totalMs = Math.Max(EntranceSheetMs, EntranceChromeDelayMs + EntranceChromeMs);
            return elapsedMs >= totalMs;
        }

        internal ImmersiveEditorWindow(string dir, IntPtr targetFg, IntPtr targetFocusHwnd,
            string overrideFont = null, int overrideFontSize = 0)
        {
            profileDir = dir;
            targetForeground = targetFg;
            targetFocus = targetFocusHwnd;
            enhancedEffects = SupportsEnhancedEffects();
            entranceAnimationEnabled = SystemParameters.ClientAreaAnimation;
            enhancedMotion = enhancedEffects && entranceAnimationEnabled;

            var prefs = Profile.Load(dir);
            currentFontName = Preferences.NormalizeImmersiveFont(
                !String.IsNullOrWhiteSpace(overrideFont) ? overrideFont : prefs.ImmersiveFont);
            currentFontSizePt = Preferences.NormalizeImmersiveFontSize(
                overrideFontSize > 0 ? overrideFontSize : prefs.ImmersiveFontSize);
            japaneseUi = prefs.UiLanguage == "ja" ||
                (prefs.UiLanguage != "zh" && (GetUserDefaultUILanguage() & 0x3ff) == 0x11);

            draftTimer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(450) };
            draftTimer.Tick += delegate {
                draftTimer.Stop();
                SaveDraft(FormattedText ?? GetEditorText());
            };

            if (enhancedMotion)
            {
                hudFadeTimer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(1600) };
                hudFadeTimer.Tick += delegate {
                    hudFadeTimer.Stop();
                    SetChromeQuiet(true);
                };
            }

            BuildWindow();
            LoadExistingDraft();
        }

        string T(string zh, string ja) { return japaneseUi ? ja : zh; }

        internal static FontFamily ResolveFontFamily(string fontName)
        {
            string clean = Preferences.NormalizeImmersiveFont(fontName);
            return new FontFamily(clean + ", Noto Serif SC, Source Han Serif SC, Songti SC, STSong, SimSun, Georgia");
        }

        static Color Hex(string value) { return (Color)ColorConverter.ConvertFromString(value); }

        static SolidColorBrush Brush(string value, double opacity = 1.0)
        {
            var b = new SolidColorBrush(Hex(value)) { Opacity = opacity };
            b.Freeze();
            return b;
        }

        // Pre-baked OPAQUE Bgr32 dark cotton-paper tile (zero alpha-blending overhead on CPU/RenderTier 0).
        // Optionally bakes the stationery horizontal writing rule right into the bottom of each lineHeight tile.
        static ImageBrush CreateOpaquePaperBrush(int tileHeight, bool includeRuleLine)
        {
            const int width = 128;
            int height = Math.Max(16, tileHeight);
            var pixels = new byte[width * height * 4];
            uint state = 0x5A17C93Du;
            int ruleRow = includeRuleLine ? Math.Max(1, height - 5) : -1;
            const int baseR = 0x1C, baseG = 0x1B, baseB = 0x18;

            for (int y = 0; y < height; ++y)
            {
                bool isRule = y == ruleRow;
                // Subtle horizontal laid-paper fiber variation every 4px.
                int laid = (y & 3) == 0 ? 1 : ((y & 3) == 2 ? -1 : 0);
                for (int x = 0; x < width; ++x)
                {
                    state ^= state << 13;
                    state ^= state >> 17;
                    state ^= state << 5;
                    int grain = ((int)(state & 7) - 3) / 2 + laid; // -2..+2 subtle tactile paper grain
                    int r, g, b;
                    if (isRule)
                    {
                        r = 0x31; g = 0x2D; b = 0x26;
                    }
                    else
                    {
                        r = baseR + grain;
                        g = baseG + grain;
                        b = baseB + grain;
                    }
                    int idx = (y * width + x) * 4;
                    pixels[idx] = (byte)b;
                    pixels[idx + 1] = (byte)g;
                    pixels[idx + 2] = (byte)r;
                    pixels[idx + 3] = 255;
                }
            }
            var bmp = BitmapSource.Create(width, height, 96, 96, PixelFormats.Bgr32, null, pixels, width * 4);
            bmp.Freeze();
            var brush = new ImageBrush(bmp) {
                TileMode = TileMode.Tile,
                Viewport = new Rect(0, 0, width, height),
                ViewportUnits = BrushMappingMode.Absolute,
                Stretch = Stretch.None
            };
            brush.Freeze();
            return brush;
        }

        RECT GetTargetMonitorRect()
        {
            IntPtr monitor = IntPtr.Zero;
            if (targetForeground != IntPtr.Zero && IsWindow(targetForeground))
                monitor = MonitorFromWindow(targetForeground, MONITOR_DEFAULTTONEAREST);
            if (monitor == IntPtr.Zero)
            {
                POINT pt;
                if (GetCursorPos(out pt))
                    monitor = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
            }
            if (monitor == IntPtr.Zero)
                monitor = MonitorFromPoint(new POINT { X = 0, Y = 0 }, MONITOR_DEFAULTTONEAREST);
            var info = new MONITORINFO { cbSize = Marshal.SizeOf(typeof(MONITORINFO)) };
            if (monitor != IntPtr.Zero && GetMonitorInfo(monitor, ref info))
                return info.rcMonitor;
            return new RECT {
                Left = 0,
                Top = 0,
                Right = (int)SystemParameters.PrimaryScreenWidth,
                Bottom = (int)SystemParameters.PrimaryScreenHeight
            };
        }

        string FormatLetterDate()
        {
            DateTime now = DateTime.Now;
            if (japaneseUi)
            {
                string[] jaDays = { "日", "月", "火", "水", "木", "金", "土" };
                return String.Format(CultureInfo.InvariantCulture, "{0}年{1}月{2}日（{3}）",
                    now.Year, now.Month, now.Day, jaDays[(int)now.DayOfWeek]);
            }
            string[] zhDays = { "星期日", "星期一", "星期二", "星期三", "星期四", "星期五", "星期六" };
            return String.Format(CultureInfo.InvariantCulture, "{0}年{1}月{2}日 · {3}",
                now.Year, now.Month, now.Day, zhDays[(int)now.DayOfWeek]);
        }

        void BuildWindow()
        {
            System.Windows.Media.Brush deskBrush;
            if (enhancedEffects)
            {
                var radial = new RadialGradientBrush(Hex("#181613"), Hex("#0B0B0C")) {
                    Center = new Point(0.5, 0.34),
                    GradientOrigin = new Point(0.5, 0.28),
                    RadiusX = 0.72,
                    RadiusY = 0.76
                };
                radial.Freeze();
                deskBrush = radial;
            }
            else
            {
                deskBrush = Brush("#0D0D0E");
            }

            Window = new Window {
                Title = T("Finput · 沉浸写作", "Finput · 没入編集"),
                WindowStyle = WindowStyle.None,
                ResizeMode = ResizeMode.NoResize,
                WindowStartupLocation = WindowStartupLocation.Manual,
                ShowInTaskbar = false,
                AllowsTransparency = false,
                Background = deskBrush,
                Opacity = 1,
                UseLayoutRounding = true
            };
            TextOptions.SetTextFormattingMode(Window, TextFormattingMode.Ideal);
            TextOptions.SetTextRenderingMode(Window, TextRenderingMode.ClearType);

            var root = new Grid();
            if (enhancedMotion)
                root.MouseMove += delegate { WakeChrome(); };

            // Outer scrollable desk hosting the centered realistic A4 stationery sheet.
            deskScroller = new ScrollViewer {
                VerticalScrollBarVisibility = ScrollBarVisibility.Auto,
                HorizontalScrollBarVisibility = ScrollBarVisibility.Disabled,
                Focusable = false,
                Background = Brushes.Transparent,
                Padding = new Thickness(0)
            };
            ApplySubtleScrollbarStyle(deskScroller);

            var deskColumn = new StackPanel {
                HorizontalAlignment = HorizontalAlignment.Center,
                Margin = new Thickness(32, 42, 32, 84)
            };

            // Optional draft-restored gentle notification banner above the A4 sheet.
            draftBanner = BuildDraftBanner();
            deskColumn.Children.Add(draftBanner);

            // Stacked paper sheet illusion + adaptive shadow + main A4 stationery sheet.
            sheetStack = new Grid {
                HorizontalAlignment = HorizontalAlignment.Center
            };

            if (enhancedEffects)
            {
                // GPU-accelerated soft shadow on a dedicated sibling behind paperHost (never wraps TextBox,
                // so ClearType stays crisp and typing/caret blinks never re-run the blur shader).
                sheetStack.Children.Add(new Border {
                    Background = Brush("#141311"),
                    CornerRadius = new CornerRadius(2),
                    IsHitTestVisible = false,
                    Effect = new DropShadowEffect {
                        Color = Colors.Black,
                        BlurRadius = 46,
                        ShadowDepth = 16,
                        Direction = 270,
                        Opacity = 0.72
                    }
                });
            }
            else
            {
                // Soft multi-step desk shadow behind the A4 pad (pure vector borders, zero shader cost on RenderTier 0/1).
                sheetStack.Children.Add(new Border {
                    Background = Brush("#070708"),
                    CornerRadius = new CornerRadius(10),
                    Margin = new Thickness(-14, -4, -14, -18),
                    IsHitTestVisible = false
                });
                sheetStack.Children.Add(new Border {
                    Background = Brush("#0A0A0A"),
                    CornerRadius = new CornerRadius(6),
                    Margin = new Thickness(-7, -2, -7, -11),
                    IsHitTestVisible = false
                });
            }

            // Two thin peeking dark paper sheets underneath for physical stationery-pad depth.
            sheetStack.Children.Add(new Border {
                Background = Brush("#12110F"),
                BorderBrush = Brush("#201E1A"),
                BorderThickness = new Thickness(1),
                CornerRadius = new CornerRadius(2),
                Margin = new Thickness(10, 10, 10, -7),
                IsHitTestVisible = false
            });
            sheetStack.Children.Add(new Border {
                Background = Brush("#161512"),
                BorderBrush = Brush("#26231D"),
                BorderThickness = new Thickness(1),
                CornerRadius = new CornerRadius(2),
                Margin = new Thickness(5, 5, 5, -3),
                IsHitTestVisible = false
            });

            paperHost = new Border {
                Background = CreateOpaquePaperBrush(128, false),
                BorderBrush = Brush("#332F28"),
                BorderThickness = new Thickness(1),
                CornerRadius = new CornerRadius(2)
            };

            // Inner 1px top/left highlight rim simulating heavy cotton-paper bevel.
            var innerRim = new Border {
                BorderBrush = Brush("#3E3930"),
                BorderThickness = new Thickness(1, 1, 0, 0),
                CornerRadius = new CornerRadius(1)
            };

            var paperInterior = new Grid();
            if (enhancedEffects)
            {
                // Subtle warm overhead desk-lamp sheen on the upper edge of the paper.
                var topSheen = new LinearGradientBrush(
                    Color.FromArgb(16, 245, 224, 190),
                    Color.FromArgb(0, 245, 224, 190),
                    90);
                topSheen.Freeze();
                paperInterior.Children.Add(new Rectangle {
                    Height = 150,
                    VerticalAlignment = VerticalAlignment.Top,
                    Fill = topSheen,
                    IsHitTestVisible = false
                });
            }

            // Letter content inside A4 margins.
            sheetContent = new DockPanel {
                Margin = new Thickness(80, 54, 80, 74)
            };

            // Letterhead (date + stationery emblem + double hairline rule).
            var letterhead = new StackPanel { Margin = new Thickness(0, 0, 0, 26) };
            DockPanel.SetDock(letterhead, Dock.Top);

            var headerRow = new DockPanel { Margin = new Thickness(0, 0, 0, 12) };
            headerCounter = new TextBlock {
                Text = FormatCharCount(0),
                Foreground = Brush("#7C7467"),
                FontSize = 12.5,
                VerticalAlignment = VerticalAlignment.Bottom
            };
            DockPanel.SetDock(headerCounter, Dock.Right);
            headerRow.Children.Add(headerCounter);

            var headerStamp = new TextBlock {
                Text = T("信 笺", "便 箋"),
                Foreground = Brush("#6B6254"),
                FontSize = 12.5,
                Margin = new Thickness(0, 0, 14, 0),
                VerticalAlignment = VerticalAlignment.Bottom
            };
            DockPanel.SetDock(headerStamp, Dock.Right);
            headerRow.Children.Add(headerStamp);

            var dateBlock = new TextBlock {
                Text = FormatLetterDate(),
                Foreground = Brush("#867E70"),
                FontSize = 13,
                VerticalAlignment = VerticalAlignment.Bottom
            };
            headerRow.Children.Add(dateBlock);
            letterhead.Children.Add(headerRow);

            // Classic double stationery rule.
            letterhead.Children.Add(new Border {
                Height = 1,
                Background = Brush("#473F33")
            });
            letterhead.Children.Add(new Border {
                Height = 1,
                Margin = new Thickness(0, 2.5, 0, 0),
                Background = Brush("#2E2922")
            });
            sheetContent.Children.Add(letterhead);

            // Writing area: pre-baked opaque ruled stationery bitmap directly behind TextBox.
            writingArea = new Grid();

            placeholder = new TextBlock {
                Text = T("展笺落笔…", "ここに書き始めてください…"),
                Foreground = Brush("#544E44"),
                IsHitTestVisible = false,
                VerticalAlignment = VerticalAlignment.Top,
                HorizontalAlignment = HorizontalAlignment.Left,
                Margin = new Thickness(2, 0, 0, 0)
            };
            writingArea.Children.Add(placeholder);

            var initialDoc = new FlowDocument {
                PagePadding = new Thickness(0),
                TextAlignment = TextAlignment.Left
            };
            initialDoc.Blocks.Add(new Paragraph { Margin = new Thickness(0) });

            editor = new RichTextBox(initialDoc) {
                AcceptsReturn = true,
                AcceptsTab = true,
                IsUndoEnabled = false,
                AutoWordSelection = false,
                VerticalScrollBarVisibility = ScrollBarVisibility.Disabled,
                HorizontalScrollBarVisibility = ScrollBarVisibility.Disabled,
                Background = Brushes.Transparent,
                BorderThickness = new Thickness(0),
                Padding = new Thickness(0),
                Margin = new Thickness(0),
                Foreground = Brush("#EBE3D4"),
                CaretBrush = Brush("#D8B478"),
                SelectionBrush = Brush("#7D633E"),
                SelectionOpacity = 0.48,
                SpellCheck = { IsEnabled = false }
            };
            ConfigureEditorCommands(editor);
            DataObject.AddPastingHandler(editor, OnEditorPasting);
            editor.TextChanged += OnEditorTextChanged;
            editor.SelectionChanged += delegate { QueueEnsureCaretVisible(); };
            TextCompositionManager.AddPreviewTextInputStartHandler(editor, OnImeStart);
            TextCompositionManager.AddPreviewTextInputUpdateHandler(editor, OnImeUpdate);
            TextCompositionManager.AddPreviewTextInputHandler(editor, OnImeCommit);
            writingArea.Children.Add(editor);

            previewViewer = new System.Windows.Controls.FlowDocumentScrollViewer {
                Visibility = Visibility.Collapsed,
                Background = Brushes.Transparent,
                IsToolBarVisible = false,
                VerticalScrollBarVisibility = ScrollBarVisibility.Disabled,
                HorizontalScrollBarVisibility = ScrollBarVisibility.Disabled,
                Padding = new Thickness(0),
                Margin = new Thickness(0),
                Focusable = true,
                FocusVisualStyle = null
            };
            writingArea.Children.Add(previewViewer);

            sheetContent.Children.Add(writingArea);
            paperInterior.Children.Add(sheetContent);
            innerRim.Child = paperInterior;
            paperHost.Child = innerRim;

            sheetStack.Children.Add(paperHost);
            deskColumn.Children.Add(sheetStack);

            deskScroller.Content = deskColumn;
            // Clicking anywhere on the sheet or surrounding desk focuses the writing editor.
            paperHost.MouseDown += delegate { FocusEditor(); };
            deskScroller.MouseDown += delegate { FocusEditor(); };
            root.Children.Add(deskScroller);

            // Minimalist top-right floating controls (static calm opacity, instant hover highlight).
            topActions = BuildTopActions();
            root.Children.Add(topActions);

            // Minimalist bottom floating status & shortcut pill.
            hudPill = BuildBottomHud();
            root.Children.Add(hudPill);

            Window.Content = root;
            FocusManager.SetFocusedElement(Window, editor);
            ApplyTypography();

            Window.SourceInitialized += OnSourceInitialized;
            Window.Loaded += OnLoaded;
            Window.Activated += OnWindowActivated;
            Window.ContentRendered += OnContentRendered;
            Window.PreviewKeyDown += OnWindowPreviewKeyDown;
            Window.KeyDown += OnWindowKeyDown;
            Window.PreviewMouseWheel += OnPreviewMouseWheel;
            Window.Closing += OnWindowClosing;
            Window.Closed += OnWindowClosed;
        }

        Border BuildDraftBanner()
        {
            var banner = new Border {
                Visibility = Visibility.Collapsed,
                Background = Brush("#221F1A"),
                BorderBrush = Brush("#3C352A"),
                BorderThickness = new Thickness(1),
                CornerRadius = new CornerRadius(8),
                Padding = new Thickness(14, 8, 10, 8),
                Margin = new Thickness(0, 0, 0, 14),
                HorizontalAlignment = HorizontalAlignment.Center
            };
            var row = new StackPanel { Orientation = Orientation.Horizontal };
            row.Children.Add(new TextBlock {
                Text = T("已恢复上次未提交的草稿", "前回の未確定下書きを復元しました"),
                Foreground = Brush("#CBBFA9"),
                FontSize = 12.5,
                VerticalAlignment = VerticalAlignment.Center,
                Margin = new Thickness(0, 0, 12, 0)
            });
            var clearBtn = CreateGhostButton(T("清空重写", "クリア"), true);
            clearBtn.Click += delegate { ClearEditorAndDraft(); };
            row.Children.Add(clearBtn);

            var dismissBtn = CreateGhostButton("×", false);
            dismissBtn.Margin = new Thickness(6, 0, 0, 0);
            dismissBtn.Click += delegate { draftBanner.Visibility = Visibility.Collapsed; editor.Focus(); };
            row.Children.Add(dismissBtn);

            banner.Child = row;
            return banner;
        }

        StackPanel BuildTopActions()
        {
            var panel = new StackPanel {
                Orientation = Orientation.Horizontal,
                HorizontalAlignment = HorizontalAlignment.Right,
                VerticalAlignment = VerticalAlignment.Top,
                Margin = new Thickness(0, 18, 22, 0),
                Opacity = 0.58
            };
            panel.MouseEnter += delegate {
                if (entranceRunning) return;
                if (enhancedMotion) SetChromeQuiet(false);
                else panel.Opacity = 0.96;
            };
            panel.MouseLeave += delegate {
                if (entranceRunning) return;
                if (!enhancedMotion) panel.Opacity = 0.58;
            };

            var clearBtn = CreateGhostButton(T("清空", "クリア"), false);
            clearBtn.Click += delegate { ClearEditorAndDraft(); };
            panel.Children.Add(clearBtn);

            previewBtn = CreateGhostButton(T("预览  Ctrl+P", "プレビュー  Ctrl+P"), false);
            previewBtn.Margin = new Thickness(8, 0, 0, 0);
            previewBtn.Click += delegate { TogglePreview(); };
            panel.Children.Add(previewBtn);

            var discardBtn = CreateGhostButton(T("放弃  Ctrl+W", "破棄  Ctrl+W"), false);
            discardBtn.Margin = new Thickness(8, 0, 0, 0);
            discardBtn.Click += delegate { ExitWithoutCommit(); };
            panel.Children.Add(discardBtn);

            var commitBtn = CreateGhostButton(T("完成并回填  Esc", "完了して挿入  Esc"), true);
            commitBtn.Margin = new Thickness(8, 0, 0, 0);
            commitBtn.Click += delegate { CommitAndExit(); };
            panel.Children.Add(commitBtn);

            return panel;
        }

        Border BuildBottomHud()
        {
            var pill = new Border {
                HorizontalAlignment = HorizontalAlignment.Center,
                VerticalAlignment = VerticalAlignment.Bottom,
                Margin = new Thickness(0, 0, 0, 18),
                Background = Brush("#151412"),
                BorderBrush = Brush("#2E2A23"),
                BorderThickness = new Thickness(1),
                CornerRadius = new CornerRadius(18),
                Padding = new Thickness(16, 7, 16, 7),
                Opacity = 0.68
            };
            pill.MouseEnter += delegate {
                if (entranceRunning) return;
                if (enhancedMotion) SetChromeQuiet(false);
                else pill.Opacity = 0.96;
            };
            pill.MouseLeave += delegate {
                if (entranceRunning) return;
                if (!enhancedMotion) pill.Opacity = 0.68;
            };

            var row = new StackPanel { Orientation = Orientation.Horizontal };
            AddHudHint(row, "Esc", T("完成并回填", "完了・挿入"));
            AddHudDot(row);
            AddHudHint(row, "Ctrl+P", T("预览", "プレビュー"));
            AddHudDot(row);
            AddHudHint(row, "Ctrl+W", T("放弃退出", "破棄して閉じる"));
            AddHudDot(row);
            AddHudHint(row, "Ctrl+±", T("字号", "文字サイズ"));
            AddHudDot(row);

            hudFontLabel = new TextBlock {
                Foreground = Brush("#8D8475"),
                FontSize = 12,
                VerticalAlignment = VerticalAlignment.Center
            };
            row.Children.Add(hudFontLabel);
            AddHudDot(row);

            hudCountLabel = new TextBlock {
                Text = FormatCharCount(0),
                Foreground = Brush("#B9AE9A"),
                FontSize = 12,
                VerticalAlignment = VerticalAlignment.Center
            };
            row.Children.Add(hudCountLabel);

            pill.Child = row;
            return pill;
        }

        static void AddHudHint(StackPanel parent, string key, string label)
        {
            var keycap = new Border {
                Background = Brush("#25221D"),
                BorderBrush = Brush("#39342B"),
                BorderThickness = new Thickness(1),
                CornerRadius = new CornerRadius(4),
                Padding = new Thickness(5, 1, 5, 1),
                Margin = new Thickness(0, 0, 6, 0),
                VerticalAlignment = VerticalAlignment.Center,
                Child = new TextBlock {
                    Text = key,
                    Foreground = Brush("#D2BE9B"),
                    FontSize = 11
                }
            };
            parent.Children.Add(keycap);
            parent.Children.Add(new TextBlock {
                Text = label,
                Foreground = Brush("#9B9283"),
                FontSize = 12,
                VerticalAlignment = VerticalAlignment.Center
            });
        }

        static void AddHudDot(StackPanel parent)
        {
            parent.Children.Add(new TextBlock {
                Text = "·",
                Foreground = Brush("#4F483E"),
                FontSize = 12,
                Margin = new Thickness(10, 0, 10, 0),
                VerticalAlignment = VerticalAlignment.Center
            });
        }

        static Button CreateGhostButton(string label, bool accent)
        {
            var btn = new Button {
                Content = label,
                Focusable = false,
                Cursor = Cursors.Hand,
                FontSize = 12,
                Padding = new Thickness(11, 5, 11, 5),
                Foreground = Brush(accent ? "#E5CDA1" : "#AFA697"),
                Background = Brush(accent ? "#2C251C" : "#1C1A17"),
                BorderBrush = Brush(accent ? "#52432D" : "#302C25"),
                BorderThickness = new Thickness(1)
            };
            var template = new ControlTemplate(typeof(Button));
            var borderFactory = new FrameworkElementFactory(typeof(Border), "bd");
            borderFactory.SetValue(Border.CornerRadiusProperty, new CornerRadius(6));
            borderFactory.SetValue(Border.BackgroundProperty, new TemplateBindingExtension(Control.BackgroundProperty));
            borderFactory.SetValue(Border.BorderBrushProperty, new TemplateBindingExtension(Control.BorderBrushProperty));
            borderFactory.SetValue(Border.BorderThicknessProperty, new TemplateBindingExtension(Control.BorderThicknessProperty));
            borderFactory.SetValue(Border.PaddingProperty, new TemplateBindingExtension(Control.PaddingProperty));
            var presenter = new FrameworkElementFactory(typeof(ContentPresenter));
            presenter.SetValue(FrameworkElement.HorizontalAlignmentProperty, HorizontalAlignment.Center);
            presenter.SetValue(FrameworkElement.VerticalAlignmentProperty, VerticalAlignment.Center);
            borderFactory.AppendChild(presenter);
            template.VisualTree = borderFactory;

            var hoverTrigger = new Trigger { Property = UIElement.IsMouseOverProperty, Value = true };
            hoverTrigger.Setters.Add(new Setter(Border.BackgroundProperty, Brush(accent ? "#3B3123" : "#27241F"), "bd"));
            template.Triggers.Add(hoverTrigger);
            btn.Template = template;
            return btn;
        }

        static void ApplySubtleScrollbarStyle(ScrollViewer scroller)
        {
            const string xaml =
                "<Style xmlns='http://schemas.microsoft.com/winfx/2006/xaml/presentation' TargetType='ScrollBar'>" +
                " <Setter Property='Width' Value='10' />" +
                " <Setter Property='Background' Value='Transparent' />" +
                " <Setter Property='Template'>" +
                "  <Setter.Value>" +
                "   <ControlTemplate TargetType='ScrollBar'>" +
                "    <Track Name='PART_Track' IsDirectionReversed='True'>" +
                "     <Track.Thumb>" +
                "      <Thumb>" +
                "       <Thumb.Template>" +
                "        <ControlTemplate TargetType='Thumb'>" +
                "         <Border Width='5' CornerRadius='2.5' Background='#804E483E' />" +
                "        </ControlTemplate>" +
                "       </Thumb.Template>" +
                "      </Thumb>" +
                "     </Track.Thumb>" +
                "    </Track>" +
                "   </ControlTemplate>" +
                "  </Setter.Value>" +
                " </Setter>" +
                "</Style>";
            var style = (Style)System.Windows.Markup.XamlReader.Parse(xaml);
            scroller.Resources.Add(typeof(System.Windows.Controls.Primitives.ScrollBar), style);
        }

        void ConfigureEditorCommands(RichTextBox rtb)
        {
            // Disable built-in RichTextBox rich-text formatting commands so Markdown syntax stays the single source of truth.
            RoutedUICommand[] blocked = {
                EditingCommands.ToggleBold,
                EditingCommands.ToggleItalic,
                EditingCommands.ToggleUnderline,
                EditingCommands.ToggleSubscript,
                EditingCommands.ToggleSuperscript,
                EditingCommands.IncreaseFontSize,
                EditingCommands.DecreaseFontSize,
                EditingCommands.AlignLeft,
                EditingCommands.AlignCenter,
                EditingCommands.AlignRight,
                EditingCommands.AlignJustify,
                EditingCommands.ToggleBullets,
                EditingCommands.ToggleNumbering,
                EditingCommands.IncreaseIndentation,
                EditingCommands.DecreaseIndentation
            };
            for (int i = 0; i < blocked.Length; ++i)
            {
                rtb.CommandBindings.Add(new CommandBinding(
                    blocked[i],
                    delegate(object s, ExecutedRoutedEventArgs args) { args.Handled = true; },
                    delegate(object s, CanExecuteRoutedEventArgs args) { args.CanExecute = false; args.Handled = true; }));
            }
            rtb.CommandBindings.Add(new CommandBinding(
                ApplicationCommands.Undo,
                delegate(object s, ExecutedRoutedEventArgs args) { PerformUndo(); args.Handled = true; },
                delegate(object s, CanExecuteRoutedEventArgs args) { args.CanExecute = undoStack.Count > 0; args.Handled = true; }));
            rtb.CommandBindings.Add(new CommandBinding(
                ApplicationCommands.Redo,
                delegate(object s, ExecutedRoutedEventArgs args) { PerformRedo(); args.Handled = true; },
                delegate(object s, CanExecuteRoutedEventArgs args) { args.CanExecute = redoStack.Count > 0; args.Handled = true; }));
        }

        void OnEditorPasting(object sender, DataObjectPastingEventArgs e)
        {
            if (previewActive || editor == null) return;
            string pasted = null;
            if (e.DataObject != null)
            {
                if (e.DataObject.GetDataPresent(DataFormats.UnicodeText, true))
                    pasted = e.DataObject.GetData(DataFormats.UnicodeText, true) as string;
                else if (e.DataObject.GetDataPresent(DataFormats.Text, true))
                    pasted = e.DataObject.GetData(DataFormats.Text, true) as string;
            }
            e.CancelCommand();
            if (String.IsNullOrEmpty(pasted)) return;

            string norm = pasted.Replace("\r\n", "\n").Replace('\r', '\n');
            int selStart, selLen;
            GetEditorSelection(out selStart, out selLen);
            ApplyEditorEdit(selStart, selLen, norm, selStart + norm.Length, 0);
        }

        static void AppendInlineText(InlineCollection inlines, StringBuilder sb)
        {
            if (inlines == null) return;
            for (Inline inline = inlines.FirstInline; inline != null; inline = inline.NextInline)
            {
                var run = inline as Run;
                if (run != null)
                {
                    sb.Append(run.Text);
                    continue;
                }
                var span = inline as Span;
                if (span != null)
                {
                    AppendInlineText(span.Inlines, sb);
                    continue;
                }
                if (inline is LineBreak)
                {
                    sb.Append('\n');
                }
            }
        }

        static string ExtractParagraphText(Paragraph para)
        {
            if (para == null || para.Inlines.FirstInline == null) return "";
            if (para.Inlines.Count == 1)
            {
                var single = para.Inlines.FirstInline as Run;
                if (single != null) return single.Text ?? "";
            }
            var sb = new StringBuilder();
            AppendInlineText(para.Inlines, sb);
            return sb.ToString();
        }

        internal string GetEditorText()
        {
            if (editor == null || editor.Document == null) return "";
            var sb = new StringBuilder();
            bool first = true;
            for (Block block = editor.Document.Blocks.FirstBlock; block != null; block = block.NextBlock)
            {
                if (!first) sb.Append('\n');
                first = false;
                var para = block as Paragraph;
                if (para != null)
                    AppendInlineText(para.Inlines, sb);
                else
                    sb.Append(new TextRange(block.ContentStart, block.ContentEnd).Text.Replace("\r\n", "\n").Replace('\r', '\n'));
            }
            return sb.ToString();
        }

        bool IsEditorEmpty()
        {
            if (editor == null || editor.Document == null) return true;
            Block first = editor.Document.Blocks.FirstBlock;
            if (first == null) return true;
            if (first.NextBlock != null) return false;
            var para = first as Paragraph;
            if (para != null) return ExtractParagraphText(para).Length == 0;
            return new TextRange(first.ContentStart, first.ContentEnd).Text.Length == 0;
        }

        static int GetOffsetInParagraph(Paragraph para, TextPointer pos)
        {
            if (para == null || pos == null) return 0;
            if (pos.CompareTo(para.ContentStart) <= 0) return 0;
            if (pos.CompareTo(para.ContentEnd) >= 0) return ExtractParagraphText(para).Length;
            string slice = new TextRange(para.ContentStart, pos).Text;
            if (slice.IndexOf('\r') >= 0) slice = slice.Replace("\r\n", "\n").Replace('\r', '\n');
            return slice.Length;
        }

        int GetFlatOffsetFromPointer(TextPointer pos)
        {
            if (editor == null || editor.Document == null || pos == null) return 0;
            int offset = 0;
            int index;
            if (hasFormattedLines && pos.Paragraph != null && lineNumbers.TryGetValue(pos.Paragraph, out index))
            {
                offset = LineStart(index);
                return offset + GetOffsetInParagraph(pos.Paragraph, pos);
            }
            bool first = true;
            for (Block block = editor.Document.Blocks.FirstBlock; block != null; block = block.NextBlock)
            {
                if (!first) ++offset;
                first = false;
                var para = block as Paragraph;
                if (para == null)
                {
                    if (pos.CompareTo(block.ContentEnd) <= 0)
                        return offset + new TextRange(block.ContentStart, pos).Text.Replace("\r\n", "\n").Replace('\r', '\n').Length;
                    offset += new TextRange(block.ContentStart, block.ContentEnd).Text.Replace("\r\n", "\n").Replace('\r', '\n').Length;
                    continue;
                }
                if (pos.CompareTo(para.ContentStart) < 0)
                    return offset;
                if (pos.CompareTo(para.ContentEnd) <= 0)
                    return offset + GetOffsetInParagraph(para, pos);
                offset += ExtractParagraphText(para).Length;
            }
            return offset;
        }

        TextPointer GetPointerFromFlatOffset(int targetOffset)
        {
            if (editor == null || editor.Document == null) return null;
            if (targetOffset <= 0)
            {
                var firstPara = editor.Document.Blocks.FirstBlock as Paragraph;
                return firstPara != null ? firstPara.ContentStart : editor.Document.ContentStart;
            }
            if (hasFormattedLines && formattedParagraphs.Count == editor.Document.Blocks.Count)
            {
                LineStart(formattedLines.Length - 1);
                int index = Array.BinarySearch(lineStarts, targetOffset);
                if (index < 0) index = ~index - 1;
                return PointerInLine(formattedParagraphs[index], targetOffset - lineStarts[index]);
            }
            int remaining = targetOffset;
            bool first = true;
            Paragraph lastPara = null;
            for (Block block = editor.Document.Blocks.FirstBlock; block != null; block = block.NextBlock)
            {
                if (!first)
                    --remaining;
                first = false;
                var para = block as Paragraph;
                if (para == null) continue;
                lastPara = para;
                int len = ExtractParagraphText(para).Length;
                if (remaining <= len) return PointerInLine(para, remaining);
                remaining -= len;
            }
            return lastPara != null ? lastPara.ContentEnd : editor.Document.ContentEnd;
        }

        static TextPointer PointerInLine(Paragraph para, int left)
        {
            if (left <= 0) return para.ContentStart;
            for (TextPointer cur = para.ContentStart; cur != null && cur.CompareTo(para.ContentEnd) < 0;)
            {
                if (cur.GetPointerContext(LogicalDirection.Forward) == TextPointerContext.Text)
                {
                    int run = cur.GetTextRunLength(LogicalDirection.Forward);
                    if (left <= run) return cur.GetPositionAtOffset(left, LogicalDirection.Forward);
                    left -= run;
                    cur = cur.GetPositionAtOffset(run, LogicalDirection.Forward);
                }
                else cur = cur.GetNextContextPosition(LogicalDirection.Forward);
            }
            return para.ContentEnd;
        }

        void GetEditorSelection(out int selStart, out int selLength)
        {
            if (editor == null || editor.Selection == null)
            {
                selStart = 0;
                selLength = 0;
                return;
            }
            int s = GetFlatOffsetFromPointer(editor.Selection.Start);
            int e = GetFlatOffsetFromPointer(editor.Selection.End);
            if (e < s) { int tmp = s; s = e; e = tmp; }
            selStart = s;
            selLength = e - s;
        }

        void SetEditorSelection(int selStart, int selLength)
        {
            if (editor == null || editor.Document == null) return;
            TextPointer pStart = GetPointerFromFlatOffset(Math.Max(0, selStart));
            TextPointer pEnd = selLength > 0 ? GetPointerFromFlatOffset(Math.Max(0, selStart + selLength)) : pStart;
            if (pStart != null && pEnd != null)
                editor.Selection.Select(pStart, pEnd);
        }

        static bool ParagraphContainsLineBreak(InlineCollection inlines)
        {
            for (Inline inline = inlines.FirstInline; inline != null; inline = inline.NextInline)
            {
                if (inline is LineBreak) return true;
                var span = inline as Span;
                if (span != null && ParagraphContainsLineBreak(span.Inlines)) return true;
            }
            return false;
        }

        void NormalizeDocumentStructure()
        {
            if (editor == null || editor.Document == null) return;
            BlockCollection blocks = editor.Document.Blocks;
            if (blocks.Count == 0)
            {
                blocks.Add(new Paragraph { Margin = new Thickness(0) });
                return;
            }
            bool needsFix = false;
            for (Block b = blocks.FirstBlock; b != null; b = b.NextBlock)
            {
                var p = b as Paragraph;
                if (p == null || ParagraphContainsLineBreak(p.Inlines))
                {
                    needsFix = true;
                    break;
                }
            }
            if (!needsFix) return;

            int selStart, selLen;
            GetEditorSelection(out selStart, out selLen);
            string fullText = GetEditorText().Replace("\r\n", "\n").Replace('\r', '\n');
            string[] lines = fullText.Split('\n');
            blocks.Clear();
            for (int i = 0; i < lines.Length; ++i)
            {
                var p = new Paragraph { Margin = new Thickness(0) };
                if (lines[i].Length > 0) p.Inlines.Add(new Run(lines[i]));
                blocks.Add(p);
            }
            SetEditorSelection(selStart, selLen);
        }

        void SetEditorText(string text, int selStart, int selLength, bool resetHistory)
        {
            if (editor == null || editor.Document == null) return;
            string norm = (text ?? "").Replace("\r\n", "\n").Replace('\r', '\n');
            string[] lines = norm.Split('\n');
            InvalidateLines();
            formattingInProgress = true;
            try
            {
                editor.Document.Blocks.Clear();
                for (int i = 0; i < lines.Length; ++i)
                {
                    var p = new Paragraph { Margin = new Thickness(0) };
                    if (lines[i].Length > 0) p.Inlines.Add(new Run(lines[i]));
                    editor.Document.Blocks.Add(p);
                }
                SetEditorSelection(Math.Max(0, Math.Min(norm.Length, selStart)),
                    Math.Max(0, Math.Min(norm.Length - Math.Max(0, Math.Min(norm.Length, selStart)), selLength)));
            }
            finally
            {
                formattingInProgress = false;
            }
            ApplyLiveFormatting(true);
            if (resetHistory)
            {
                undoStack.Clear();
                redoStack.Clear();
                int curStart, curLen;
                GetEditorSelection(out curStart, out curLen);
                lastSnapshot = new EditSnapshot {
                    Text = norm,
                    SelStart = curStart,
                    SelLength = curLen,
                    Tick = Environment.TickCount,
                    Coalesceable = false
                };
            }
            UpdatePlaceholderVisibility();
            UpdateCounts();
        }

        void UpdateWritingAreaBackground()
        {
            if (writingArea == null) return;
            writingArea.Background = previewActive
                ? (System.Windows.Media.Brush)Brushes.Transparent
                : ruledPaperBrush;
        }

        internal void ApplyLiveFormatting(bool forceAll)
        {
            if (editor == null || editor.Document == null) return;
            if (imeComposing)
            {
                if (forceAll) pendingParagraph = null;
                liveFormatPending = true;
                return;
            }
            if (formattingInProgress) return;
            if (!forceAll && hasFormattedLines && !liveFormatPending) return;
            var dirty = pendingParagraph;
            pendingParagraph = null;
            liveFormatPending = false;
            if (!forceAll && dirty != null && TryFormatParagraph(dirty)) return;
            InvalidateLines();
            formattingInProgress = true;
            try
            {
                lineNumbers.Clear();
                NormalizeDocumentStructure();
                var paras = new List<Paragraph>();
                for (Block b = editor.Document.Blocks.FirstBlock; b != null; b = b.NextBlock)
                {
                    var p = b as Paragraph;
                    if (p != null) paras.Add(p);
                }
                if (paras.Count == 0)
                {
                    var p = new Paragraph { Margin = new Thickness(0) };
                    editor.Document.Blocks.Add(p);
                    paras.Add(p);
                }

                var lines = new string[paras.Count];
                for (int i = 0; i < paras.Count; ++i)
                    lines[i] = ExtractParagraphText(paras[i]);

                List<MdLiveLineLayout> layouts = ImmersiveMarkdown.AnalyzeLiveLines(lines);
                UpdateWritingAreaBackground();

                FontFamily baseFont = ResolveFontFamily(currentFontName);
                double fontSizeDip = currentFontSizePt * (96.0 / 72.0);
                double bodyLineHeight = Math.Max(24, (int)Math.Round(fontSizeDip * 1.88));

                Paragraph caretPara = (editor.Selection != null && editor.Selection.IsEmpty && editor.CaretPosition != null)
                    ? editor.CaretPosition.Paragraph
                    : null;

                for (int i = 0; i < paras.Count; ++i)
                {
                    Paragraph para = paras[i];
                    lineNumbers.Add(para, i);
                    MdLiveLineLayout layout = layouts[i];
                    string key = layout.BuildStateKey(lines[i], typographyVersion);
                    var cached = para.Tag as MdLiveStyleCacheEntry;
                    if (!forceAll && cached != null && ReferenceEquals(cached.Owner, para) && cached.StateKey == key)
                        continue;

                    ImmersiveMarkdown.ApplyLiveParagraphStyle(para, lines[i], layout, baseFont, fontSizeDip, bodyLineHeight);
                    para.Tag = new MdLiveStyleCacheEntry { Owner = para, StateKey = key };

                    if (ReferenceEquals(para, caretPara) &&
                        (lines[i].Length == 0 || (layout.Kind == MdLiveBlockKind.Paragraph && layout.Spans.Count == 0)))
                    {
                        editor.Selection.ClearAllProperties();
                    }
                }
                formattedLines = lines;
                formattedParagraphs = paras;
                lineStarts = new int[lines.Length];
                lastKnownStart = 0;
                formattedLayouts = layouts;
                hasFormattedLines = true;
                formattedText = String.Join("\n", lines);
                formattedCount = CountReadableChars(formattedText);
            }
            finally
            {
                formattingInProgress = false;
            }
        }

        static bool DependsOnNeighbors(MdLiveBlockKind kind)
        {
            return kind == MdLiveBlockKind.Blockquote || kind == MdLiveBlockKind.CodeFenceOpen ||
                kind == MdLiveBlockKind.CodeFenceBody || kind == MdLiveBlockKind.CodeFenceClose;
        }

        // WPF change offsets are document symbols, not plain text offsets.
        Paragraph ChangedParagraph(TextChangedEventArgs args)
        {
            if (formattedLines == null || editor.Document.Blocks.Count != formattedLines.Length) return null;
            Paragraph para = null;
            foreach (TextChange change in args.Changes)
            {
                TextPointer start = editor.Document.ContentStart.GetPositionAtOffset(change.Offset);
                if (start == null) return null;
                TextPointer end = start.GetPositionAtOffset(change.AddedLength);
                if (para != null && para != start.Paragraph) return null;
                para = start.Paragraph;
                if (para == null || end == null || para != end.Paragraph) return null;
            }
            return para;
        }

        // A plain paragraph split leaves all other blocks and their styles intact.
        // Complex edits and Markdown with cross-line state take the full path.
        bool TryFormatSplit(TextChangedEventArgs args)
        {
            if (!hasFormattedLines || liveFormatPending || imeComposing ||
                args.Changes.Count != 1 || editor.Document.Blocks.Count != formattedLines.Length + 1)
                return false;
            foreach (TextChange change in args.Changes)
            {
                if (change.RemovedLength != 0 || change.Offset < 1) return false;
                var pos = editor.Document.ContentStart.GetPositionAtOffset(change.Offset - 1);
                var left = pos == null ? null : pos.Paragraph;
                var right = left == null ? null : left.NextBlock as Paragraph;
                int i;
                if (right == null || !lineNumbers.TryGetValue(left, out i) ||
                    lineNumbers.ContainsKey(right) || DependsOnNeighbors(formattedLayouts[i].Kind) ||
                    ParagraphContainsLineBreak(left.Inlines) || ParagraphContainsLineBreak(right.Inlines))
                    return false;
                string a = ExtractParagraphText(left), b = ExtractParagraphText(right);
                if (a + b != formattedLines[i]) return false;
                var pair = ImmersiveMarkdown.AnalyzeLiveLines(new[] { a, b });
                if (DependsOnNeighbors(pair[0].Kind) || DependsOnNeighbors(pair[1].Kind)) return false;
                var lines = new string[formattedLines.Length + 1];
                Array.Copy(formattedLines, lines, i + 1);
                Array.Copy(formattedLines, i + 1, lines, i + 2, formattedLines.Length - i - 1);
                lines[i] = a;
                lines[i + 1] = b;
                InvalidateLines();
                formattedLines = lines;
                formattedParagraphs.Insert(i + 1, right);
                lineStarts = new int[lines.Length];
                lastKnownStart = 0;
                formattedLayouts.Insert(i + 1, pair[1]);
                int next = i + 1;
                for (Block p = right; p != null; p = p.NextBlock)
                    lineNumbers[(Paragraph)p] = next++;
                if (!TryFormatParagraph(left, false)) return false;
                return TryFormatParagraph(right);
            }
            return false;
        }

        bool TryFormatParagraph(Paragraph para, bool publish = true, bool record = false)
        {
            int i;
            if (para == null || formattedLines == null || editor.Document.Blocks.Count != formattedLines.Length ||
                !lineNumbers.TryGetValue(para, out i) ||
                ParagraphContainsLineBreak(para.Inlines)) return false;
            string line = ExtractParagraphText(para);
            if (line == formattedLines[i] && hasFormattedLines) return true;
            var old = formattedLayouts[i];
            MdLiveLineLayout layout;
            if (old.Kind == MdLiveBlockKind.CodeFenceBody && line.IndexOfAny(new[] { '`', '~' }) < 0)
                layout = old; // No closing delimiter, no inline styling inside a fence.
            else
            {
                layout = ImmersiveMarkdown.AnalyzeLiveLines(new[] { line })[0];
                if (old.Kind == MdLiveBlockKind.Blockquote && layout.Kind == old.Kind &&
                    old.QuoteDepth == layout.QuoteDepth)
                {
                    layout.QuotePrevSame = old.QuotePrevSame;
                    layout.QuoteNextSame = old.QuoteNextSame;
                }
                else if (DependsOnNeighbors(old.Kind) || DependsOnNeighbors(layout.Kind)) return false;
            }
            layout.IsFirstLine = i == 0;

            formattingInProgress = true;
            try
            {
                double size = currentFontSizePt * (96.0 / 72.0);
                if (cachedLiveFontFamily == null || cachedLiveFontName != currentFontName)
                {
                    cachedLiveFontName = currentFontName;
                    cachedLiveFontFamily = ResolveFontFamily(currentFontName);
                }
                ImmersiveMarkdown.ApplyLiveParagraphStyle(para, line, layout, cachedLiveFontFamily,
                    size, Math.Max(24, (int)Math.Round(size * 1.88)));
                para.Tag = new MdLiveStyleCacheEntry { Owner = para, StateKey = layout.BuildStateKey(line, typographyVersion) };
                if (editor.Selection.IsEmpty && para == editor.CaretPosition.Paragraph &&
                    (line.Length == 0 || (layout.Kind == MdLiveBlockKind.Paragraph && layout.Spans.Count == 0)))
                    editor.Selection.ClearAllProperties();
                string previous = formattedLines[i];
                formattedCount += CountReadableChars(line) - CountReadableChars(previous);
                lastKnownStart = Math.Min(lastKnownStart, i);
                formattedLines[i] = line;
                formattedLayouts[i] = layout;
                if (publish)
                {
                    hasFormattedLines = true;
                    formattedText = null;
                    if (record)
                    {
                        var oldLine = lastSnapshot;
                        oldLine.Text = previous;
                        var change = Delta(oldLine, line);
                        int offset = LineStart(i);
                        bool inserted = change.Text.Length == 0 && change.RemoveLength == 1 &&
                            line[change.Offset] != ' ';
                        change.Offset += offset;
                        PushUndo(change, null, inserted);
                    }
                }
                return true;
            }
            finally { formattingInProgress = false; }
        }

        void QueueFlushLiveFormatting()
        {
            if (liveFlushQueued || Window == null) return;
            liveFlushQueued = true;
            Window.Dispatcher.BeginInvoke(DispatcherPriority.Input, new Action(delegate {
                liveFlushQueued = false;
                if (exitHandled || imeComposing) return;
                ApplyLiveFormatting(false);
                if (!restoringHistory)
                    RecordUndoIfChanged(false);
                UpdatePlaceholderVisibility();
                UpdateCounts();
                QueueEnsureCaretVisible();
                draftTimer.Stop();
                draftTimer.Start();
                if (hudFadeTimer != null)
                {
                    hudFadeTimer.Stop();
                    hudFadeTimer.Start();
                }
            }));
        }

        static EditSnapshot Delta(EditSnapshot target, string from)
        {
            string to = target.Text ?? "";
            int prefix = 0, suffix = 0, common = Math.Min(from.Length, to.Length);
            while (prefix < common && from[prefix] == to[prefix]) ++prefix;
            while (suffix < common - prefix && from[from.Length - suffix - 1] == to[to.Length - suffix - 1])
                ++suffix;
            target.Offset = prefix;
            target.RemoveLength = from.Length - prefix - suffix;
            target.Text = to.Substring(prefix, to.Length - prefix - suffix);
            return target;
        }

        static EditSnapshot Expand(EditSnapshot target, string from)
        {
            target.Text = from.Remove(target.Offset, target.RemoveLength).Insert(target.Offset, target.Text);
            return target;
        }

        void RecordUndoIfChanged(bool forceSeparate)
        {
            // A queued IME flush can arrive after an ordinary edit has already
            // been recorded. Its current snapshot is the line array itself.
            if (hasFormattedLines && lastSnapshot.Text == null) return;
            string currentText = FormattedText ?? GetEditorText();
            if (currentText == (lastSnapshot.Text ?? "")) return;
            var change = Delta(lastSnapshot, currentText);
            bool inserted = !forceSeparate && change.Text.Length == 0 && change.RemoveLength == 1 &&
                currentText[change.Offset] != '\n' && currentText[change.Offset] != ' ';
            PushUndo(change, currentText, inserted);
        }

        void PushUndo(EditSnapshot change, string currentText, bool inserted)
        {
            int curStart, curLen;
            GetEditorSelection(out curStart, out curLen);
            int now = Environment.TickCount;
            bool isSingleCharInsert = inserted && curLen == 0 && curStart == change.Offset + 1;
            bool withinBurst = unchecked(now - lastSnapshot.Tick) >= 0 && unchecked(now - lastSnapshot.Tick) < 700;

            redoStack.Clear();
            if (isSingleCharInsert && withinBurst && lastSnapshot.Coalesceable && undoStack.Count > 0)
            {
                int i = undoStack.Count - 1;
                var prior = undoStack[i];
                if (change.Offset == prior.Offset + prior.RemoveLength)
                    ++prior.RemoveLength;
                else
                {
                    string full = currentText ?? FormattedText;
                    prior = Delta(Expand(prior, Expand(change, full).Text), full);
                }
                undoStack[i] = prior;
            }
            else
            {
                undoStack.Add(change);
                if (undoStack.Count > MaxUndoEntries)
                    undoStack.RemoveAt(0);
            }

            lastSnapshot = new EditSnapshot {
                Text = currentText,
                SelStart = curStart,
                SelLength = curLen,
                Tick = now,
                Coalesceable = isSingleCharInsert
            };
        }

        internal void PerformUndo() { ReplayChange(undoStack, redoStack); }
        internal void PerformRedo() { ReplayChange(redoStack, undoStack); }

        void ReplayChange(List<EditSnapshot> from, List<EditSnapshot> to)
        {
            if (previewActive || imeComposing || from.Count == 0) return;
            int idx = from.Count - 1;
            if (lastSnapshot.Text == null) lastSnapshot.Text = FormattedText ?? GetEditorText();
            var change = from[idx];
            var target = Expand(change, lastSnapshot.Text);
            var inverse = lastSnapshot;
            inverse.Offset = change.Offset;
            inverse.RemoveLength = change.Text.Length;
            inverse.Text = lastSnapshot.Text.Substring(change.Offset, change.RemoveLength);

            restoringHistory = true;
            try
            {
                // Use WPF's normal paragraph/structural invalidation. The dirty
                // range is in flat UTF-16 offsets, not WPF symbol offsets.
                if (FormattedText == lastSnapshot.Text && !liveFormatPending &&
                    !(change.Offset > 0 && Char.IsHighSurrogate(formattedText[change.Offset - 1])))
                {
                    var start = GetPointerFromFlatOffset(change.Offset);
                    var end = GetPointerFromFlatOffset(change.Offset + change.RemoveLength);
                    new TextRange(start, end).Text = change.Text;
                }
                // A pending IME flush or WPF newline normalization may prevent
                // an exact range replacement. Keep full restoration as fallback.
                if (FormattedText != target.Text)
                    SetEditorText(target.Text, target.SelStart, target.SelLength, false);
                else
                    SetEditorSelection(target.SelStart, target.SelLength);
                lastSnapshot = target;
                from.RemoveAt(idx);
                to.Add(inverse);
            }
            finally { restoringHistory = false; }
            draftTimer.Stop();
            draftTimer.Start();
            QueueEnsureCaretVisible();
        }

        void ApplyTypography()
        {
            var family = ResolveFontFamily(currentFontName);
            double fontSizeDip = currentFontSizePt * (96.0 / 72.0);
            int lineHeight = Math.Max(24, (int)Math.Round(fontSizeDip * 1.88));
            ++typographyVersion;

            editor.FontFamily = family;
            editor.FontSize = fontSizeDip;
            if (editor.Document != null)
            {
                editor.Document.FontFamily = family;
                editor.Document.FontSize = fontSizeDip;
                editor.Document.LineHeight = lineHeight;
                editor.Document.LineStackingStrategy = LineStackingStrategy.BlockLineHeight;
            }

            placeholder.FontFamily = family;
            placeholder.FontSize = fontSizeDip;
            TextBlock.SetLineHeight(placeholder, lineHeight);
            TextBlock.SetLineStackingStrategy(placeholder, LineStackingStrategy.BlockLineHeight);

            headerCounter.FontFamily = family;
            ruledPaperBrush = CreateOpaquePaperBrush(lineHeight, true);
            ApplyLiveFormatting(true);
            UpdateWritingAreaBackground();
            if (previewActive)
                RefreshPreview();
            if (hudFontLabel != null)
                hudFontLabel.Text = currentFontName + " · " + currentFontSizePt + " pt";
        }

        void UpdateA4Dimensions(double dipWidth, double dipHeight)
        {
            double paperWidth = Math.Min(840.0, Math.Max(540.0, dipWidth - 112.0));
            double a4Height = Math.Round(paperWidth * 1.41421356);
            double minHeight = Math.Max(a4Height, dipHeight - 110.0);
            paperHost.Width = paperWidth;
            paperHost.MinHeight = minHeight;
            double sidePad = Math.Round(Math.Max(44.0, paperWidth * 0.10));
            if (sheetContent != null)
                sheetContent.Margin = new Thickness(sidePad, 54, sidePad, 74);
        }

        void PrepareEntranceAnimation(IntPtr hwnd)
        {
            if (hwnd == IntPtr.Zero) return;
            long exStyle = GetWindowLongPtrCompat(hwnd, GWL_EXSTYLE).ToInt64();
            if ((exStyle & WS_EX_LAYERED) == 0)
                SetWindowLongPtrCompat(hwnd, GWL_EXSTYLE, new IntPtr(exStyle | WS_EX_LAYERED));
            if (SetLayeredWindowAttributes(hwnd, 0, 0, LWA_ALPHA))
                layeredAlphaActive = true;

            if (sheetStack != null)
            {
                sheetStack.RenderTransformOrigin = new Point(0.5, 0.35);
                paperScale = new ScaleTransform(EntranceSheetStartScale, EntranceSheetStartScale);
                paperSlide = new TranslateTransform(0, EntranceSheetOffsetY);
                var group = new TransformGroup();
                group.Children.Add(paperScale);
                group.Children.Add(paperSlide);
                sheetStack.RenderTransform = group;
            }
            if (topActions != null)
            {
                topActions.Opacity = 0;
                topActionsSlide = new TranslateTransform(0, -8);
                topActions.RenderTransform = topActionsSlide;
            }
            if (hudPill != null)
            {
                hudPill.Opacity = 0;
                hudPillSlide = new TranslateTransform(0, 10);
                hudPill.RenderTransform = hudPillSlide;
            }
            entrancePending = true;
        }

        void StartEntranceAnimation()
        {
            if (!entrancePending || entranceRunning || exitHandled) return;
            entrancePending = false;
            entranceRunning = true;
            entranceClock = System.Diagnostics.Stopwatch.StartNew();
            CompositionTarget.Rendering += OnEntranceRendering;
            ApplyEntranceTick(10.0);
        }

        void ApplyEntranceTick(double elapsedMs)
        {
            byte alpha;
            double offsetY, scale, chrome;
            bool done = ComputeEntranceFrame(elapsedMs, out alpha, out offsetY, out scale, out chrome);

            if (layeredAlphaActive && windowHwnd != IntPtr.Zero)
                SetLayeredWindowAttributes(windowHwnd, 0, alpha, LWA_ALPHA);
            if (paperScale != null)
            {
                paperScale.ScaleX = scale;
                paperScale.ScaleY = scale;
            }
            if (paperSlide != null)
                paperSlide.Y = offsetY;
            if (topActions != null)
                topActions.Opacity = (topActions.IsMouseOver ? 0.96 : 0.58) * chrome;
            if (topActionsSlide != null)
                topActionsSlide.Y = -8.0 * (1.0 - chrome);
            if (hudPill != null)
                hudPill.Opacity = (hudPill.IsMouseOver ? 0.96 : 0.68) * chrome;
            if (hudPillSlide != null)
                hudPillSlide.Y = 10.0 * (1.0 - chrome);

            if (done)
                StopEntranceAnimation(true);
        }

        void OnEntranceRendering(object sender, EventArgs e)
        {
            if (exitHandled || !entranceRunning || entranceClock == null)
            {
                StopEntranceAnimation(false);
                return;
            }
            ApplyEntranceTick(entranceClock.Elapsed.TotalMilliseconds + 10.0);
        }

        void StopEntranceAnimation(bool revealFinalState)
        {
            if (entranceRunning)
                CompositionTarget.Rendering -= OnEntranceRendering;
            entranceRunning = false;
            entrancePending = false;
            if (entranceClock != null)
            {
                entranceClock.Stop();
                entranceClock = null;
            }
            if (!revealFinalState) return;

            if (layeredAlphaActive && windowHwnd != IntPtr.Zero)
                SetLayeredWindowAttributes(windowHwnd, 0, 255, LWA_ALPHA);
            if (sheetStack != null)
                sheetStack.RenderTransform = null;
            paperScale = null;
            paperSlide = null;
            if (topActions != null)
            {
                topActions.RenderTransform = null;
                topActions.Opacity = topActions.IsMouseOver ? 0.96 : 0.58;
            }
            topActionsSlide = null;
            if (hudPill != null)
            {
                hudPill.RenderTransform = null;
                hudPill.Opacity = hudPill.IsMouseOver ? 0.96 : 0.68;
            }
            hudPillSlide = null;
            if (hudFadeTimer != null && !exitHandled)
                hudFadeTimer.Start();
        }

        void OnSourceInitialized(object sender, EventArgs e)
        {
            var source = (HwndSource)PresentationSource.FromVisual(Window);
            if (source == null) return;
            IntPtr hwnd = source.Handle;
            windowHwnd = hwnd;
            SetProp(hwnd, ImmersivePropName, (IntPtr)1);

            RECT mon = GetTargetMonitorRect();
            int pxWidth = Math.Max(640, mon.Right - mon.Left);
            int pxHeight = Math.Max(480, mon.Bottom - mon.Top);
            SetWindowPos(hwnd, IntPtr.Zero, mon.Left, mon.Top, pxWidth, pxHeight, SWP_NOZORDER | SWP_NOACTIVATE);

            double dipWidth = pxWidth;
            double dipHeight = pxHeight;
            if (source.CompositionTarget != null)
            {
                var m = source.CompositionTarget.TransformFromDevice;
                dipWidth = pxWidth * m.M11;
                dipHeight = pxHeight * m.M22;
            }
            Window.Left = mon.Left * (dipWidth / pxWidth);
            Window.Top = mon.Top * (dipHeight / pxHeight);
            Window.Width = dipWidth;
            Window.Height = dipHeight;
            UpdateA4Dimensions(dipWidth, dipHeight);

            if (entranceAnimationEnabled && Window.ShowActivated && Window.Opacity > 0.01)
                PrepareEntranceAnimation(hwnd);
        }

        void OnLoaded(object sender, RoutedEventArgs e)
        {
            BringToFront();
            FocusEditor();
            if (editor != null && editor.Document != null)
                editor.CaretPosition = editor.Document.ContentEnd;
            if (!acquiredForegroundOnce && !exitHandled)
                StartFocusRetryTimer();

            if (!entrancePending && hudFadeTimer != null)
                hudFadeTimer.Start();
        }

        void OnWindowActivated(object sender, EventArgs e)
        {
            acquiredForegroundOnce = true;
            StopFocusRetryTimer();
            FocusEditor();
        }

        void OnContentRendered(object sender, EventArgs e)
        {
            if (exitHandled) return;
            StartEntranceAnimation();
            if (!acquiredForegroundOnce)
                BringToFront();
            else
                FocusEditor();
        }

        void FocusEditor()
        {
            if (previewActive && previewViewer != null)
            {
                if (!previewViewer.IsKeyboardFocused)
                {
                    previewViewer.Focus();
                    Keyboard.Focus(previewViewer);
                }
                return;
            }
            if (editor == null) return;
            if (!editor.IsKeyboardFocused)
            {
                editor.Focus();
                Keyboard.Focus(editor);
            }
        }

        void TogglePreview()
        {
            SetPreviewMode(!previewActive);
        }

        void SetPreviewMode(bool active)
        {
            if (previewActive == active) return;
            previewActive = active;
            if (previewBtn != null)
            {
                previewBtn.Content = active
                    ? T("编辑  Ctrl+P", "編集  Ctrl+P")
                    : T("预览  Ctrl+P", "プレビュー  Ctrl+P");
            }
            if (active)
            {
                RefreshPreview();
                if (editor != null) editor.Visibility = Visibility.Collapsed;
                if (placeholder != null) placeholder.Visibility = Visibility.Collapsed;
                UpdateWritingAreaBackground();
                if (previewViewer != null) previewViewer.Visibility = Visibility.Visible;
            }
            else
            {
                if (previewViewer != null) previewViewer.Visibility = Visibility.Collapsed;
                UpdateWritingAreaBackground();
                if (editor != null) editor.Visibility = Visibility.Visible;
                UpdatePlaceholderVisibility();
            }
            FocusEditor();
        }

        void RefreshPreview()
        {
            if (previewViewer == null) return;
            var family = ResolveFontFamily(currentFontName);
            double fontSizeDip = currentFontSizePt * (96.0 / 72.0);
            string text = GetEditorText();
            previewViewer.Document = ImmersiveMarkdown.BuildPreviewDocument(text, family, fontSizeDip);
        }

        void ApplyEditorEdit(int replaceStart, int replaceLength, string replacement, int selStart, int selLength)
        {
            if (editor == null || editor.Document == null) return;
            string raw = replacement ?? "";
            int rawRelStart = selStart - replaceStart;
            int rawRelEnd = rawRelStart + selLength;
            int crBeforeStart = 0;
            int crBeforeEnd = 0;
            var normBuilder = new StringBuilder(raw.Length);
            for (int i = 0; i < raw.Length; ++i)
            {
                if (raw[i] == '\r')
                {
                    if (i + 1 < raw.Length && raw[i + 1] == '\n')
                    {
                        if (i < rawRelStart) ++crBeforeStart;
                        if (i < rawRelEnd) ++crBeforeEnd;
                        continue;
                    }
                    normBuilder.Append('\n');
                    continue;
                }
                normBuilder.Append(raw[i]);
            }
            string norm = normBuilder.ToString();
            int normSelStart = Math.Max(0, selStart - crBeforeStart);
            int normSelLen = Math.Max(0, selLength - (crBeforeEnd - crBeforeStart));

            TextPointer pStart = GetPointerFromFlatOffset(Math.Max(0, replaceStart));
            TextPointer pEnd = GetPointerFromFlatOffset(Math.Max(0, replaceStart + replaceLength));
            if (pStart == null || pEnd == null) return;

            InvalidateLines();
            formattingInProgress = true;
            try
            {
                var range = new TextRange(pStart, pEnd);
                range.Text = norm;
                SetEditorSelection(normSelStart, normSelLen);
            }
            finally
            {
                formattingInProgress = false;
            }

            ApplyLiveFormatting(false);
            if (!restoringHistory)
                RecordUndoIfChanged(true);
            UpdatePlaceholderVisibility();
            UpdateCounts();
            draftTimer.Stop();
            draftTimer.Start();
            QueueEnsureCaretVisible();
        }

        void StopFocusRetryTimer()
        {
            if (focusRetryTimer != null)
                focusRetryTimer.Stop();
        }

        void StartFocusRetryTimer()
        {
            if (exitHandled || acquiredForegroundOnce) return;
            if (focusRetryTimer == null)
            {
                focusRetryTimer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(50) };
                focusRetryTimer.Tick += delegate {
                    if (exitHandled || acquiredForegroundOnce || ++focusRetryCount > 10)
                    {
                        StopFocusRetryTimer();
                        return;
                    }
                    BringToFront();
                };
            }
            focusRetryTimer.Start();
        }

        static bool TryForceForeground(IntPtr hwnd)
        {
            if (hwnd == IntPtr.Zero) return false;
            SetForegroundWindow(hwnd);
            if (GetForegroundWindow() == hwnd) return true;

            IntPtr fg = GetForegroundWindow();
            uint fgPid;
            uint fgThread = fg != IntPtr.Zero ? GetWindowThreadProcessId(fg, out fgPid) : 0;
            uint curThread = GetCurrentThreadId();
            bool attached = false;
            if (fgThread != 0 && fgThread != curThread)
                attached = AttachThreadInput(fgThread, curThread, true);
            try
            {
                BringWindowToTop(hwnd);
                SetForegroundWindow(hwnd);
                SetActiveWindow(hwnd);
                SetFocus(hwnd);
            }
            finally
            {
                if (attached)
                    AttachThreadInput(fgThread, curThread, false);
            }
            return GetForegroundWindow() == hwnd;
        }

        void SetChromeQuiet(bool quiet)
        {
            if (chromeQuiet == quiet) return;
            chromeQuiet = quiet;
            double targetHud = quiet ? 0.38 : 0.94;
            double targetTop = quiet ? 0.28 : 0.94;
            var dur = TimeSpan.FromMilliseconds(240);
            if (hudPill != null) hudPill.BeginAnimation(UIElement.OpacityProperty, new DoubleAnimation(targetHud, dur));
            if (topActions != null) topActions.BeginAnimation(UIElement.OpacityProperty, new DoubleAnimation(targetTop, dur));
        }

        void WakeChrome()
        {
            if (entranceRunning || entrancePending || hudFadeTimer == null) return;
            hudFadeTimer.Stop();
            if (chromeQuiet) SetChromeQuiet(false);
            hudFadeTimer.Start();
        }

        internal void BringToFront()
        {
            if (exitHandled) return;
            var helper = new WindowInteropHelper(Window);
            IntPtr hwnd = helper.Handle;
            if (Window.WindowState == WindowState.Minimized || (hwnd != IntPtr.Zero && IsIconic(hwnd)))
            {
                Window.WindowState = WindowState.Normal;
                if (hwnd != IntPtr.Zero) ShowWindow(hwnd, SW_RESTORE);
            }
            if (hwnd != IntPtr.Zero) TryForceForeground(hwnd);
            Window.Activate();
            if (hwnd != IntPtr.Zero && GetForegroundWindow() != hwnd)
            {
                Window.Topmost = true;
                Window.Topmost = false;
                TryForceForeground(hwnd);
                Window.Activate();
            }
            if (hwnd != IntPtr.Zero && GetForegroundWindow() == hwnd)
            {
                acquiredForegroundOnce = true;
                StopFocusRetryTimer();
            }
            FocusEditor();
        }

        void OnImeStart(object sender, TextCompositionEventArgs e)
        {
            imeComposing = true;
            UpdatePlaceholderVisibility();
        }

        void OnImeUpdate(object sender, TextCompositionEventArgs e)
        {
            imeComposing = !String.IsNullOrEmpty(e.TextComposition.CompositionText);
            UpdatePlaceholderVisibility();
            if (!imeComposing && liveFormatPending)
                QueueFlushLiveFormatting();
        }

        void OnImeCommit(object sender, TextCompositionEventArgs e)
        {
            imeComposing = false;
            UpdatePlaceholderVisibility();
            QueueFlushLiveFormatting();
        }

        void OnEditorTextChanged(object sender, TextChangedEventArgs e)
        {
            if (formattingInProgress) return;
            var paragraph = ChangedParagraph(e);
            bool split = paragraph == null && TryFormatSplit(e);
            bool recorded = false;
            if (imeComposing || liveFormatPending)
            {
                // Multiple preedit replacements in one paragraph can share
                // a single incremental flush. Structural edits require a full pass.
                if (!liveFormatPending)
                    pendingParagraph = hasFormattedLines ? paragraph : null;
                else if (pendingParagraph != paragraph)
                    pendingParagraph = null;
                InvalidateLines();
                liveFormatPending = true;
                if (imeComposing)
                {
                    UpdatePlaceholderVisibility();
                    return;
                }
                ApplyLiveFormatting(false);
            }
            else if (!split)
            {
                if (hasFormattedLines && TryFormatParagraph(paragraph, true, !restoringHistory))
                    recorded = true;
                else
                {
                    InvalidateLines();
                    ApplyLiveFormatting(false);
                }
            }
            if (!restoringHistory && !recorded)
                RecordUndoIfChanged(false);
            UpdatePlaceholderVisibility();
            UpdateCounts();
            QueueEnsureCaretVisible();
            draftTimer.Stop();
            draftTimer.Start();
            if (hudFadeTimer != null)
            {
                hudFadeTimer.Stop();
                hudFadeTimer.Start();
            }
        }

        void UpdatePlaceholderVisibility()
        {
            if (placeholder == null || editor == null) return;
            var next = (!previewActive && !imeComposing && IsEditorEmpty())
                ? Visibility.Visible : Visibility.Collapsed;
            if (placeholder.Visibility != next)
                placeholder.Visibility = next;
        }

        void UpdateCounts()
        {
            int count = !hasFormattedLines ? CountReadableChars(GetEditorText()) : formattedCount;
            string label = FormatCharCount(count);
            if (headerCounter != null) headerCounter.Text = label;
            if (hudCountLabel != null) hudCountLabel.Text = label;
        }

        static int CountReadableChars(string text)
        {
            if (String.IsNullOrEmpty(text)) return 0;
            int n = 0;
            for (int i = 0; i < text.Length; ++i)
            {
                char ch = text[i];
                if (ch == '\r' || ch == '\n') continue;
                if (Char.IsHighSurrogate(ch) && i + 1 < text.Length && Char.IsLowSurrogate(text[i + 1]))
                    ++i;
                ++n;
            }
            return n;
        }

        string FormatCharCount(int count)
        {
            return count.ToString(CultureInfo.InvariantCulture) + (japaneseUi ? " 文字" : " 字");
        }

        void QueueEnsureCaretVisible()
        {
            if (caretScrollPending || editor == null || deskScroller == null || !editor.IsLoaded) return;
            if (deskScroller.ScrollableHeight <= 0) return;
            caretScrollPending = true;
            Window.Dispatcher.BeginInvoke(DispatcherPriority.Background, new Action(delegate {
                caretScrollPending = false;
                if (editor == null || !editor.IsLoaded || deskScroller.ScrollableHeight <= 0 || editor.CaretPosition == null) return;
                Rect rect = editor.CaretPosition.GetCharacterRect(LogicalDirection.Forward);
                if (rect.IsEmpty) return;
                double lineH = editor.Document != null && !Double.IsNaN(editor.Document.LineHeight)
                    ? editor.Document.LineHeight : 36.0;
                double pad = Math.Max(48.0, lineH * 2.0);
                Rect target = new Rect(0, Math.Max(0, rect.Top - pad * 0.5), 10, rect.Height + pad);
                editor.BringIntoView(target);
            }));
        }

        void LoadExistingDraft()
        {
            string draft = ReadDraft(profileDir);
            if (!String.IsNullOrEmpty(draft))
            {
                string norm = draft.Replace("\r\n", "\n").Replace('\r', '\n');
                SetEditorText(norm, norm.Length, 0, true);
                draftBanner.Visibility = Visibility.Visible;
            }
            else
            {
                lastSnapshot = new EditSnapshot {
                    Text = "",
                    SelStart = 0,
                    SelLength = 0,
                    Tick = Environment.TickCount,
                    Coalesceable = false
                };
            }
            UpdatePlaceholderVisibility();
            UpdateCounts();
        }

        internal static string DraftPath(string dir) { return System.IO.Path.Combine(dir, DraftFileName); }

        internal static string ReadDraft(string dir)
        {
            try
            {
                string path = DraftPath(dir);
                if (!File.Exists(path)) return "";
                return File.ReadAllText(path, new UTF8Encoding(false));
            }
            catch { return ""; }
        }

        void SaveDraft(string text)
        {
            try
            {
                if (String.IsNullOrEmpty(text))
                    DeleteDraft(profileDir);
                else
                {
                    Directory.CreateDirectory(profileDir);
                    Profile.Write(profileDir, DraftFileName, text, new UTF8Encoding(false));
                }
            }
            catch { }
        }

        internal static void DeleteDraft(string dir)
        {
            try
            {
                string path = DraftPath(dir);
                if (File.Exists(path)) File.Delete(path);
            }
            catch { }
        }

        void ClearEditorAndDraft()
        {
            draftTimer.Stop();
            SetPreviewMode(false);
            SetEditorText("", 0, 0, true);
            DeleteDraft(profileDir);
            draftBanner.Visibility = Visibility.Collapsed;
            editor.Focus();
            Keyboard.Focus(editor);
        }

        void AdjustFontSize(int delta)
        {
            int next = Math.Max(Preferences.MinImmersiveFontSize,
                Math.Min(Preferences.MaxImmersiveFontSize, currentFontSizePt + delta));
            if (next == currentFontSizePt) return;
            currentFontSizePt = next;
            ApplyTypography();
        }

        void OnPreviewMouseWheel(object sender, MouseWheelEventArgs e)
        {
            if (Keyboard.Modifiers == ModifierKeys.Control)
            {
                AdjustFontSize(e.Delta > 0 ? 1 : -1);
                e.Handled = true;
                return;
            }
            if (deskScroller != null && deskScroller.ScrollableHeight > 0)
            {
                double nextOffset = Math.Max(0, Math.Min(deskScroller.ScrollableHeight,
                    deskScroller.VerticalOffset - e.Delta * 0.65));
                deskScroller.ScrollToVerticalOffset(nextOffset);
                e.Handled = true;
            }
        }

        void OnWindowPreviewKeyDown(object sender, KeyEventArgs e)
        {
            if (e.Key == Key.ImeProcessed || imeComposing) return;
            ModifierKeys mods = Keyboard.Modifiers;
            if (mods == (ModifierKeys.Control | ModifierKeys.Shift) && e.Key == Key.R)
            {
                e.Handled = true;
                RecoverSubmission();
                return;
            }
            if (mods == ModifierKeys.Control)
            {
                if (e.Key == Key.P)
                {
                    e.Handled = true;
                    TogglePreview();
                    return;
                }
                if (e.Key == Key.W)
                {
                    e.Handled = true;
                    ExitWithoutCommit();
                    return;
                }
                if (e.Key == Key.OemPlus || e.Key == Key.Add)
                {
                    e.Handled = true;
                    AdjustFontSize(1);
                    return;
                }
                if (e.Key == Key.OemMinus || e.Key == Key.Subtract)
                {
                    e.Handled = true;
                    AdjustFontSize(-1);
                    return;
                }
                if (e.Key == Key.D0 || e.Key == Key.NumPad0)
                {
                    e.Handled = true;
                    var prefs = Profile.Load(profileDir);
                    currentFontSizePt = Preferences.NormalizeImmersiveFontSize(prefs.ImmersiveFontSize);
                    ApplyTypography();
                    return;
                }
                if (!previewActive && editor != null)
                {
                    if (e.Key == Key.Z)
                    {
                        e.Handled = true;
                        PerformUndo();
                        return;
                    }
                    if (e.Key == Key.Y)
                    {
                        e.Handled = true;
                        PerformRedo();
                        return;
                    }
                    string marker = null;
                    if (e.Key == Key.B) marker = "**";
                    else if (e.Key == Key.I) marker = "*";
                    else if (e.Key == Key.Oem3) marker = "`";
                    if (marker != null)
                    {
                        string text = GetEditorText();
                        int selStart, selLen;
                        GetEditorSelection(out selStart, out selLen);
                        int rStart, rLen, nStart, nLen;
                        string rep;
                        if (ImmersiveMarkdown.TryToggleWrap(text, selStart, selLen, marker,
                            out rStart, out rLen, out rep, out nStart, out nLen))
                        {
                            e.Handled = true;
                            ApplyEditorEdit(rStart, rLen, rep, nStart, nLen);
                            return;
                        }
                    }
                }
            }
            else if (mods == (ModifierKeys.Control | ModifierKeys.Shift) && !previewActive && editor != null)
            {
                if (e.Key == Key.Z)
                {
                    e.Handled = true;
                    PerformRedo();
                    return;
                }
                if (e.Key == Key.X)
                {
                    string text = GetEditorText();
                    int selStart, selLen;
                    GetEditorSelection(out selStart, out selLen);
                    int rStart, rLen, nStart, nLen;
                    string rep;
                    if (ImmersiveMarkdown.TryToggleWrap(text, selStart, selLen, "~~",
                        out rStart, out rLen, out rep, out nStart, out nLen))
                    {
                        e.Handled = true;
                        ApplyEditorEdit(rStart, rLen, rep, nStart, nLen);
                        return;
                    }
                }
            }
            else if (!previewActive && editor != null)
            {
                if (mods == ModifierKeys.None && e.Key == Key.Return)
                {
                    string text = GetEditorText();
                    int selStart, selLen;
                    GetEditorSelection(out selStart, out selLen);
                    int rStart, rLen, nCaret;
                    string rep;
                    if (ImmersiveMarkdown.TryHandleEnter(text, selStart, selLen,
                        out rStart, out rLen, out rep, out nCaret))
                    {
                        e.Handled = true;
                        ApplyEditorEdit(rStart, rLen, rep, nCaret, 0);
                        return;
                    }
                }
                else if (mods == ModifierKeys.Shift && e.Key == Key.Return)
                {
                    int selStart, selLen;
                    GetEditorSelection(out selStart, out selLen);
                    e.Handled = true;
                    ApplyEditorEdit(selStart, selLen, "\n", selStart + 1, 0);
                    return;
                }
                else if ((mods == ModifierKeys.None || mods == ModifierKeys.Shift) && e.Key == Key.Tab)
                {
                    string text = GetEditorText();
                    int selStart, selLen;
                    GetEditorSelection(out selStart, out selLen);
                    int rStart, rLen, nStart, nLen;
                    string rep;
                    if (ImmersiveMarkdown.TryHandleTab(text, selStart, selLen,
                        mods == ModifierKeys.Shift, out rStart, out rLen, out rep, out nStart, out nLen))
                    {
                        e.Handled = true;
                        ApplyEditorEdit(rStart, rLen, rep, nStart, nLen);
                        return;
                    }
                    if (mods == ModifierKeys.None)
                    {
                        e.Handled = true;
                        ApplyEditorEdit(selStart, selLen, "\t", selStart + 1, 0);
                        return;
                    }
                }
            }
        }

        void OnWindowKeyDown(object sender, KeyEventArgs e)
        {
            // Bubbling KeyDown runs AFTER TSF / IME has had first crack at Esc.
            // If an IME composition or candidate menu was active, TSF consumes Esc.
            if (e.Key == Key.Escape && !imeComposing && Keyboard.Modifiers == ModifierKeys.None)
            {
                e.Handled = true;
                CommitAndExit();
            }
        }

        void OnWindowClosing(object sender, CancelEventArgs e)
        {
            StopEntranceAnimation(false);
            draftTimer.Stop();
            StopFocusRetryTimer();
            if (hudFadeTimer != null) hudFadeTimer.Stop();
            if (!exitHandled)
            {
                // Preserve unsent work on unexpected close (Alt+F4, etc.).
                SaveDraft(FormattedText ?? GetEditorText());
            }
        }

        void OnWindowClosed(object sender, EventArgs e)
        {
            StopEntranceAnimation(false);
            StopFocusRetryTimer();
            var helper = new WindowInteropHelper(Window);
            if (helper.Handle != IntPtr.Zero)
                RemoveProp(helper.Handle, ImmersivePropName);
        }

        void ExitWithoutCommit()
        {
            if (exitHandled) return;
            exitHandled = true;
            StopEntranceAnimation(false);
            draftTimer.Stop();
            StopFocusRetryTimer();
            DeleteDraft(profileDir);
            Window.Hide();
            RestoreTargetFocus();
            Window.Close();
        }

        void CommitAndExit()
        {
            if (exitHandled) return;
            exitHandled = true;
            StopEntranceAnimation(false);
            draftTimer.Stop();
            StopFocusRetryTimer();
            string text = GetEditorText();
            Window.Hide();

            if (String.IsNullOrEmpty(text))
            {
                DeleteDraft(profileDir);
                RestoreTargetFocus();
                Window.Close();
                return;
            }

            SaveDraft(text);
            try
            {
                if (TryCommitToTarget(text)) ArchiveSubmission(text);
            }
            catch (Exception) { SaveDraft(text); }

            Window.Close();
        }

        // Ctrl+V only acknowledges injection. Keep one recoverable submission.
        void ArchiveSubmission(string text)
        {
            Profile.Write(profileDir, RecentFileName, text, new UTF8Encoding(false));
            DeleteDraft(profileDir);
        }

        void RecoverSubmission()
        {
            if (previewActive || !IsEditorEmpty()) return;
            string path = System.IO.Path.Combine(profileDir, RecentFileName);
            try
            {
                if (!File.Exists(path)) return;
                string text = File.ReadAllText(path);
                SetEditorText(text, text.Length, 0, true);
                SaveDraft(text);
            }
            catch (IOException) { }
            catch (UnauthorizedAccessException) { }
        }

        bool RestoreTargetFocus()
        {
            if (targetForeground == IntPtr.Zero || !IsWindow(targetForeground))
                return false;
            uint pid;
            if (GetWindowThreadProcessId(targetForeground, out pid) != 0 && pid != 0)
                AllowSetForegroundWindow(pid);
            if (IsIconic(targetForeground))
                ShowWindow(targetForeground, SW_RESTORE);
            SetForegroundWindow(targetForeground);

            int deadline = Environment.TickCount + 360;
            while (Environment.TickCount < deadline)
            {
                if (GetForegroundWindow() == targetForeground)
                {
                    Thread.Sleep(45);
                    return GetForegroundWindow() == targetForeground;
                }
                Thread.Sleep(15);
            }
            return GetForegroundWindow() == targetForeground;
        }

        static bool WaitModifiersReleased()
        {
            // Never send Ctrl+V while Esc is still physically down (Ctrl+Esc opens Start Menu!).
            var timer = System.Diagnostics.Stopwatch.StartNew();
            while (timer.ElapsedMilliseconds < 260)
            {
                bool busy =
                    (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0 ||
                    (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0 ||
                    (GetAsyncKeyState(VK_MENU) & 0x8000) != 0 ||
                    (GetAsyncKeyState(VK_LWIN) & 0x8000) != 0 ||
                    (GetAsyncKeyState(VK_RWIN) & 0x8000) != 0 ||
                    (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
                if (!busy) return true;
                Thread.Sleep(10);
            }
            return false;
        }

        static bool IsTargetHigherIntegrity(IntPtr hwnd)
        {
            uint pid;
            if (GetWindowThreadProcessId(hwnd, out pid) == 0 || pid == 0) return false;
            uint selfRid = GetProcessIntegrityRid((uint)System.Diagnostics.Process.GetCurrentProcess().Id);
            bool accessDenied;
            uint targetRid = GetProcessIntegrityRid(pid, out accessDenied);
            // Medium IL cannot open a High/System IL process token (ERROR_ACCESS_DENIED).
            // Fail closed so UIPI never silently drops Ctrl+V and deletes the user's draft.
            if (accessDenied) return true;
            return selfRid != 0 && targetRid != 0 && targetRid > selfRid;
        }

        static uint GetProcessIntegrityRid(uint pid)
        {
            bool ignored;
            return GetProcessIntegrityRid(pid, out ignored);
        }

        static uint GetProcessIntegrityRid(uint pid, out bool accessDenied)
        {
            accessDenied = false;
            IntPtr proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, false, pid);
            if (proc == IntPtr.Zero)
            {
                accessDenied = Marshal.GetLastWin32Error() == 5; // ERROR_ACCESS_DENIED
                return 0;
            }
            try
            {
                IntPtr token;
                if (!OpenProcessToken(proc, TOKEN_QUERY, out token))
                {
                    accessDenied = Marshal.GetLastWin32Error() == 5; // ERROR_ACCESS_DENIED
                    return 0;
                }
                try
                {
                    uint len = 0;
                    GetTokenInformation(token, TokenIntegrityLevel, IntPtr.Zero, 0, out len);
                    if (len == 0) return 0;
                    IntPtr buf = Marshal.AllocHGlobal((int)len);
                    try
                    {
                        if (!GetTokenInformation(token, TokenIntegrityLevel, buf, len, out len)) return 0;
                        var label = (TOKEN_MANDATORY_LABEL)Marshal.PtrToStructure(buf, typeof(TOKEN_MANDATORY_LABEL));
                        IntPtr countPtr = GetSidSubAuthorityCount(label.Label.Sid);
                        byte count = Marshal.ReadByte(countPtr);
                        if (count == 0) return 0;
                        IntPtr ridPtr = GetSidSubAuthority(label.Label.Sid, (uint)(count - 1));
                        return (uint)Marshal.ReadInt32(ridPtr);
                    }
                    finally { Marshal.FreeHGlobal(buf); }
                }
                finally { CloseHandle(token); }
            }
            finally { CloseHandle(proc); }
        }

        static bool IsSnapshotSafeClipboardFormat(uint format)
        {
            if (format == CF_TEXT || format == CF_OEMTEXT || format == CF_DIB ||
                format == CF_UNICODETEXT || format == CF_HDROP || format == CF_LOCALE || format == CF_DIBV5)
                return true;
            if (format < 0xC000 || format > 0xFFFF)
                return false;
            if (format == cfExcludeMonitor || format == cfCanIncludeHistory || format == cfCanUploadCloud)
                return false;
            var nameBuf = new StringBuilder(128);
            int len = GetClipboardFormatName(format, nameBuf, nameBuf.Capacity);
            if (len <= 0) return false;
            string name = nameBuf.ToString();
            if (String.Equals(name, "Object Descriptor", StringComparison.OrdinalIgnoreCase) ||
                String.Equals(name, "Link Source Descriptor", StringComparison.OrdinalIgnoreCase) ||
                String.Equals(name, "Embed Source", StringComparison.OrdinalIgnoreCase) ||
                String.Equals(name, "Embedded Object", StringComparison.OrdinalIgnoreCase) ||
                String.Equals(name, "Native", StringComparison.OrdinalIgnoreCase) ||
                String.Equals(name, "OwnerLink", StringComparison.OrdinalIgnoreCase) ||
                String.Equals(name, "ObjectLink", StringComparison.OrdinalIgnoreCase))
                return false;
            return true;
        }

        static bool CanSnapshotFormat(uint format, ulong size)
        {
            return size > 0 && size <= (ulong)MaxClipboardFormatBytes &&
                (IsSnapshotSafeClipboardFormat(format) || format == cfExcludeMonitor ||
                 format == cfCanIncludeHistory || format == cfCanUploadCloud);
        }

        // After OleFlushClipboard, WPF leaves a null DataObject handle (4 bytes from
        // 32-bit apps, 8 bytes from 64-bit apps) and format metadata alongside the
        // materialized data. Never replay a live handle.
        static bool CanRestoreOleMetadata(byte[] dataObject, bool hasPrivateData)
        {
            if (dataObject == null) return !hasPrivateData;
            if (dataObject.Length != 4 && dataObject.Length != 8) return false;
            foreach (byte b in dataObject)
                if (b != 0) return false;
            return true;
        }

        // Keep the clipboard open across capture and replacement. A partial
        // snapshot is never permission to destroy the original object.
        static bool CaptureLocked(List<ClipboardFormatEntry> snapshot)
        {
            int count = CountClipboardFormats();
            byte[] dataObject = null;
            bool hasPrivateData = false;
            for (uint fmt = EnumClipboardFormats(0); fmt != 0; fmt = EnumClipboardFormats(fmt))
            {
                IntPtr handle = GetClipboardData(fmt);
                if (handle == IntPtr.Zero) return false;
                ulong size = GlobalSize(handle).ToUInt64();
                if (!CanSnapshotFormat(fmt, size)) return false;
                IntPtr ptr = GlobalLock(handle);
                if (ptr == IntPtr.Zero) return false;
                try
                {
                    var bytes = new byte[(int)size];
                    Marshal.Copy(ptr, bytes, 0, bytes.Length);
                    if (fmt == cfDataObject) dataObject = bytes;
                    if (fmt == cfOlePrivateData) hasPrivateData = true;
                    snapshot.Add(new ClipboardFormatEntry { Format = fmt, Data = bytes });
                }
                finally { GlobalUnlock(handle); }
            }
            return snapshot.Count == count && CanRestoreOleMetadata(dataObject, hasPrivateData);
        }

        static bool TrySetClipboardBytes(uint format, byte[] bytes)
        {
            if (format == 0 || bytes == null || bytes.Length == 0) return false;
            IntPtr hGlobal = GlobalAlloc(GMEM_MOVEABLE, (UIntPtr)bytes.Length);
            if (hGlobal == IntPtr.Zero) return false;
            IntPtr dst = GlobalLock(hGlobal);
            if (dst == IntPtr.Zero) { GlobalFree(hGlobal); return false; }
            try { Marshal.Copy(bytes, 0, dst, bytes.Length); }
            finally { GlobalUnlock(hGlobal); }
            if (SetClipboardData(format, hGlobal) == IntPtr.Zero)
            {
                GlobalFree(hGlobal);
                return false;
            }
            return true;
        }

        static void TryMarkClipboardTransient()
        {
            byte[] dwordZero = { 0, 0, 0, 0 };
            byte[] dwordOne = { 1, 0, 0, 0 };
            if (cfExcludeMonitor != 0) TrySetClipboardBytes(cfExcludeMonitor, dwordOne);
            if (cfCanIncludeHistory != 0) TrySetClipboardBytes(cfCanIncludeHistory, dwordZero);
            if (cfCanUploadCloud != 0) TrySetClipboardBytes(cfCanUploadCloud, dwordZero);
        }

        static bool RestoreLocked(List<ClipboardFormatEntry> snapshot)
        {
            if (!EmptyClipboard()) return false;
            bool ok = true;
            foreach (var item in snapshot)
                ok &= TrySetClipboardBytes(item.Format, item.Data);
            return ok;
        }

        static bool TryRestoreClipboard(IntPtr owner, List<ClipboardFormatEntry> snapshot, uint sequence)
        {
            for (int attempt = 0; attempt < 12; ++attempt)
            {
                if (OpenClipboard(owner))
                {
                    try { return GetClipboardSequenceNumber() != sequence || RestoreLocked(snapshot); }
                    finally { CloseClipboard(); }
                }
                Thread.Sleep(12);
            }
            return false;
        }

        static bool TryWriteClipboardContent(IntPtr owner, string text, List<ClipboardFormatEntry> snapshot, out uint sequence)
        {
            sequence = 0;
            if (owner == IntPtr.Zero) return false;
            string normalizedPlain = (text ?? "").Replace("\r\n", "\n").Replace("\r", "\n").Replace("\n", "\r\n");
            byte[] unicodeBytes = Encoding.Unicode.GetBytes(normalizedPlain + "\0");
            bool hasMarkdown = ImmersiveMarkdown.HasMarkdownFormatting(text);
            byte[] htmlBytes = hasMarkdown ? ImmersiveMarkdown.BuildCfHtmlBytes(text) : null;
            byte[] rtfBytes = hasMarkdown ? ImmersiveMarkdown.BuildRtfBytes(text) : null;

            for (int attempt = 0; attempt < 12; ++attempt)
            {
                if (OpenClipboard(owner))
                {
                    bool emptied = false, complete = false;
                    try
                    {
                        if (!CaptureLocked(snapshot) || !EmptyClipboard()) return false;
                        emptied = true;
                        if (!TrySetClipboardBytes(CF_UNICODETEXT, unicodeBytes)) return false;
                        if (hasMarkdown)
                        {
                            if (cfHtmlFormat != 0) TrySetClipboardBytes(cfHtmlFormat, htmlBytes);
                            if (cfRtfFormat != 0) TrySetClipboardBytes(cfRtfFormat, rtfBytes);
                        }
                        TryMarkClipboardTransient();
                        sequence = GetClipboardSequenceNumber();
                        complete = true;
                        return true;
                    }
                    finally
                    {
                        try { if (emptied && !complete) RestoreLocked(snapshot); }
                        finally { CloseClipboard(); }
                    }
                }
                Thread.Sleep(12);
            }
            return false;
        }

        static bool SendCtrlV()
        {
            var inputs = new INPUT[4];
            inputs[0].type = INPUT_KEYBOARD;
            inputs[0].U.ki.wVk = VK_CONTROL;
            inputs[1].type = INPUT_KEYBOARD;
            inputs[1].U.ki.wVk = VK_V;
            inputs[2].type = INPUT_KEYBOARD;
            inputs[2].U.ki.wVk = VK_V;
            inputs[2].U.ki.dwFlags = KEYEVENTF_KEYUP;
            inputs[3].type = INPUT_KEYBOARD;
            inputs[3].U.ki.wVk = VK_CONTROL;
            inputs[3].U.ki.dwFlags = KEYEVENTF_KEYUP;
            return SendInput(4, inputs, Marshal.SizeOf(typeof(INPUT))) == 4;
        }

        [StructLayout(LayoutKind.Sequential)]
        struct GuiThreadInfo
        {
            public uint size, flags;
            public IntPtr active, focus, capture, menuOwner, moveSize, caret;
            public RECT caretRect;
        }

        [DllImport("user32.dll")]
        static extern bool GetGUIThreadInfo(uint thread, ref GuiThreadInfo info);

        static bool MatchesTarget(IntPtr expectedWindow, IntPtr expectedFocus, IntPtr window, IntPtr focus)
        {
            return expectedWindow != IntPtr.Zero && expectedFocus != IntPtr.Zero &&
                expectedWindow == window && expectedFocus == focus;
        }

        bool HasTargetFocus()
        {
            var info = new GuiThreadInfo { size = (uint)Marshal.SizeOf(typeof(GuiThreadInfo)) };
            return GetGUIThreadInfo(0, ref info) &&
                MatchesTarget(targetForeground, targetFocus, GetForegroundWindow(), info.focus);
        }

        bool TryCommitToTarget(string text)
        {
            // Never place immersive text on the clipboard when there is no valid target window to paste into.
            if (targetForeground == IntPtr.Zero || !IsWindow(targetForeground))
                return false;
            if (IsTargetHigherIntegrity(targetForeground))
                return false;
            if (!RestoreTargetFocus() || !HasTargetFocus())
                return false;

            var previousClipboard = new List<ClipboardFormatEntry>();
            IntPtr owner = new WindowInteropHelper(Window).Handle;
            uint seqAfterWrite;
            if (!TryWriteClipboardContent(owner, text, previousClipboard, out seqAfterWrite))
                return false;
            try
            {
                if (!WaitModifiersReleased() || !HasTargetFocus() || GetClipboardSequenceNumber() != seqAfterWrite)
                    return false;
                if (!SendCtrlV())
                    return false;

                // Give the target application (including Electron / browsers / Office) time to read the paste payload.
                Thread.Sleep(240);
                return true;
            }
            finally
            {
                // Always restore the prior clipboard (or clear it if previously empty) so exiting with Esc
                // never leaves immersive content in the clipboard.
                TryRestoreClipboard(owner, previousClipboard, seqAfterWrite);
            }
        }
    }
}
