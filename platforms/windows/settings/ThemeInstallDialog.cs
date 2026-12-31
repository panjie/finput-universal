using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Reflection;
using System.Resources;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Documents;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Media.Effects;
using System.Windows.Media.Imaging;
using System.Windows.Shapes;
using System.Windows.Threading;
using Microsoft.Win32;

namespace Finput
{
    internal enum ThemeInstallOutcome
    {
        Cancelled,
        Installed,
        Failed
    }

    internal sealed class ThemeInstallDialog
    {
        [DllImport("kernel32.dll")]
        static extern ushort GetUserDefaultUILanguage();

        [DllImport("dwmapi.dll")]
        static extern int DwmSetWindowAttribute(IntPtr hwnd, int attribute, ref int value, int size);

        readonly string profileDir;
        readonly Window ownerWindow;
        readonly Preferences prefs;
        readonly ThemeCatalog catalog;
        readonly bool systemDark;
        readonly bool japaneseUi;
        readonly string lang;
        readonly string activeScheme;
        readonly int activeVariant;

        Dictionary<string, string> chromePalette;
        bool previewDark;
        int previewVariant;
        ThemePlugin plugin;
        NativeThemeRenderer previewRenderer;
        NativeSurfaceBrush previewSurface;
        NativeOverlayElement windowOverlay, cardBgOverlay, fgOverlay, overhangOverlay, ambientOverlay;
        bool HasAnimatedOverlay { get { return windowOverlay != null || cardBgOverlay != null || fgOverlay != null || overhangOverlay != null || ambientOverlay != null; } }
        DispatcherTimer animTimer;
        readonly Stopwatch animClock = new Stopwatch();

        Window window;
        Border stageBorder;
        Grid stageGrid;
        Border cardBorder;
        Button modeToggleBtn;
        Canvas modeToggleIcon;
        Border kindPill;
        TextBlock kindText;
        TextBlock titleText, descText, metaText;
        Border errorBanner;
        TextBlock errorText;
        Button cancelBtn, primaryBtn;
        Ellipse swatchDot;

        bool installed;
        bool failed;

        ThemeInstallDialog(string profileDir, Window owner = null,
            bool? darkOverride = null, bool? japaneseOverride = null,
            string activeSchemeOverride = null, int? variantOverride = null)
        {
            this.profileDir = profileDir;
            this.ownerWindow = owner;
            try { prefs = Profile.Load(profileDir); }
            catch { prefs = new Preferences(); }
            try { catalog = ThemeManager.LoadCatalog(profileDir); }
            catch { catalog = null; }

            systemDark = darkOverride.HasValue
                ? darkOverride.Value
                : (prefs.Theme == "Dark" || (prefs.Theme == "System" && Equals(Registry.GetValue(
                    @"HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize",
                    "AppsUseLightTheme", 1), 0)));
            japaneseUi = japaneseOverride.HasValue
                ? japaneseOverride.Value
                : (prefs.UiLanguage == "ja" ||
                    (prefs.UiLanguage == "System" && (GetUserDefaultUILanguage() & 0x3ff) == 0x11));
            lang = japaneseUi ? "ja" : "zh";
            previewDark = systemDark;

            int hour = Preferences.LocalHour;
            activeScheme = !String.IsNullOrEmpty(activeSchemeOverride)
                ? activeSchemeOverride
                : prefs.EffectiveColorInCatalog(hour, catalog);
            var active = catalog.FindTheme(activeScheme);
            activeVariant = variantOverride ?? (active == null ? 0 : active.Selection("variant", prefs.OptionsFor(activeScheme)));
            chromePalette = Preferences.PaletteInCatalog(activeScheme, systemDark, activeVariant, catalog);
        }

        internal static ThemeInstallOutcome ShowInstall(string profileDir, ThemeValidationResult preview,
            Func<ThemeValidationResult> installAction, Window owner = null,
            bool? darkOverride = null, bool? japaneseOverride = null,
            string activeSchemeOverride = null, int? variantOverride = null)
        {
            var dialog = new ThemeInstallDialog(profileDir, owner, darkOverride, japaneseOverride,
                activeSchemeOverride, variantOverride);
            return dialog.RunInstall(preview, installAction);
        }

        internal static void ShowError(string profileDir, string detail, Window owner = null,
            bool? darkOverride = null, bool? japaneseOverride = null,
            string activeSchemeOverride = null, int? variantOverride = null)
        {
            var dialog = new ThemeInstallDialog(profileDir, owner, darkOverride, japaneseOverride,
                activeSchemeOverride, variantOverride);
            dialog.RunError(detail);
        }

        ThemeInstallOutcome RunInstall(ThemeValidationResult preview, Func<ThemeValidationResult> installAction)
        {
            plugin = preview.Plugin;
            previewVariant = preview.PreviewVariant;
            if (preview.PreviewPack != null && preview.PreviewPack.Length > 0 && NativeThemeRenderer.IsAvailable)
                previewRenderer = new NativeThemeRenderer(preview.PreviewPack);

            string existingDir = ThemeManager.SafeCombine(ThemeManager.UserThemesDir(profileDir), plugin.Id);
            bool isUpdate = existingDir != null && Directory.Exists(existingDir);

            window = CreateBaseWindow(408);
            window.Activated += delegate {
                if (animTimer != null && !animTimer.IsEnabled) {
                    animClock.Start();
                    animTimer.Start();
                }
            };
            window.Deactivated += delegate {
                if (animTimer != null && animTimer.IsEnabled) {
                    animTimer.Stop();
                    animClock.Stop();
                }
            };

            var root = new StackPanel { Margin = new Thickness(20, 6, 20, 20) };

            // 1. Live Preview Stage
            stageBorder = new Border {
                MinHeight = 136,
                CornerRadius = new CornerRadius(12),
                BorderThickness = new Thickness(1),
                ClipToBounds = true
            };
            stageGrid = new Grid { ClipToBounds = true };
            stageGrid.SizeChanged += delegate {
                stageGrid.Clip = new RectangleGeometry(
                    new Rect(0, 0, Math.Max(0, stageGrid.ActualWidth), Math.Max(0, stageGrid.ActualHeight)),
                    11, 11);
            };
            stageBorder.Child = stageGrid;
            root.Children.Add(stageBorder);

            // 2. Concise Plugin Header
            var infoPanel = new StackPanel { Margin = new Thickness(2, 16, 2, 0) };
            var titleRow = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Center };

            swatchDot = new Ellipse {
                Width = 12,
                Height = 12,
                Margin = new Thickness(0, 0, 9, 0),
                VerticalAlignment = VerticalAlignment.Center,
                Fill = CreatePluginSwatchBrush(plugin, systemDark)
            };
            titleRow.Children.Add(swatchDot);

            titleText = new TextBlock {
                Text = plugin.GetName(lang),
                FontSize = 18,
                FontWeight = FontWeights.SemiBold,
                TextTrimming = TextTrimming.CharacterEllipsis,
                MaxWidth = 256,
                VerticalAlignment = VerticalAlignment.Center
            };
            titleRow.Children.Add(titleText);

            kindText = new TextBlock {
                Text = KindLabel(plugin.Kind),
                FontSize = 11,
                FontWeight = FontWeights.Medium,
                VerticalAlignment = VerticalAlignment.Center
            };
            kindPill = new Border {
                CornerRadius = new CornerRadius(10),
                Padding = new Thickness(8, 2, 8, 2),
                Margin = new Thickness(9, 1, 0, 0),
                VerticalAlignment = VerticalAlignment.Center,
                Child = kindText
            };
            titleRow.Children.Add(kindPill);
            infoPanel.Children.Add(titleRow);

            string desc = plugin.GetDescription(lang);
            if (!String.IsNullOrWhiteSpace(desc))
            {
                descText = new TextBlock {
                    Text = desc,
                    FontSize = 13,
                    TextWrapping = TextWrapping.Wrap,
                    LineHeight = 19,
                    Margin = new Thickness(0, 6, 0, 0)
                };
                infoPanel.Children.Add(descText);
            }

            var metaParts = new List<string>();
            if (!String.IsNullOrWhiteSpace(plugin.Version)) metaParts.Add("v" + plugin.Version);
            if (!String.IsNullOrWhiteSpace(plugin.Author)) metaParts.Add(plugin.Author);
            if (isUpdate) metaParts.Add(japaneseUi ? "既存のバージョンを更新" : "将更新已安装版本");
            if (metaParts.Count > 0)
            {
                metaText = new TextBlock {
                    Text = String.Join(" · ", metaParts.ToArray()),
                    FontSize = 12,
                    Opacity = 0.82,
                    Margin = new Thickness(0, 6, 0, 0)
                };
                infoPanel.Children.Add(metaText);
            }
            root.Children.Add(infoPanel);

            // 3. Inline Error Banner (only visible if install fails)
            errorText = new TextBlock {
                FontSize = 12.5,
                TextWrapping = TextWrapping.Wrap,
                LineHeight = 18
            };
            errorBanner = new Border {
                CornerRadius = new CornerRadius(8),
                Padding = new Thickness(12, 9, 12, 9),
                Margin = new Thickness(0, 14, 0, 0),
                Visibility = Visibility.Collapsed,
                Child = errorText
            };
            root.Children.Add(errorBanner);

            // 4. Footer Bar
            var buttons = new StackPanel {
                Orientation = Orientation.Horizontal,
                HorizontalAlignment = HorizontalAlignment.Right,
                Margin = new Thickness(0, 20, 0, 0)
            };

            cancelBtn = CreateButton(japaneseUi ? "キャンセル" : "取消", primary: false);
            cancelBtn.IsCancel = true;
            cancelBtn.Margin = new Thickness(0, 0, 8, 0);
            cancelBtn.Click += delegate { window.Close(); };
            buttons.Children.Add(cancelBtn);

            string installLabel = isUpdate
                ? (japaneseUi ? "更新" : "更新")
                : (japaneseUi ? "インストール" : "安装");
            primaryBtn = CreateButton(installLabel, primary: true);
            primaryBtn.IsDefault = true;
            primaryBtn.Click += delegate {
                if (failed)
                {
                    window.Close();
                    return;
                }
                ExecuteInstall(installAction);
            };
            buttons.Children.Add(primaryBtn);
            root.Children.Add(buttons);
            window.Content = root;

            ApplyChromeColors();
            RebuildPreviewStage();

            window.Closed += delegate { DisposePreview(); };
            window.ShowDialog();
            if (installed) return ThemeInstallOutcome.Installed;
            return failed ? ThemeInstallOutcome.Failed : ThemeInstallOutcome.Cancelled;
        }

        void ExecuteInstall(Func<ThemeValidationResult> installAction)
        {
            primaryBtn.IsEnabled = false;
            cancelBtn.IsEnabled = false;
            ThemeValidationResult result;
            try
            {
                result = installAction();
            }
            catch (Exception ex)
            {
                result = new ThemeValidationResult { Valid = false, Error = ex.GetBaseException().Message };
            }

            if (result != null && result.Valid)
            {
                installed = true;
                window.Close();
            }
            else
            {
                failed = true;
                errorText.Text = result != null && !String.IsNullOrEmpty(result.Error)
                    ? result.Error
                    : (japaneseUi ? "インストールに失敗しました。" : "安装失败。");
                errorBanner.Visibility = Visibility.Visible;
                cancelBtn.Visibility = Visibility.Collapsed;
                primaryBtn.Content = japaneseUi ? "閉じる" : "关闭";
                primaryBtn.IsEnabled = true;
                primaryBtn.IsDefault = true;
                primaryBtn.Focus();
            }
        }

        void RunError(string detail)
        {
            window = CreateBaseWindow(396);
            var root = new StackPanel { Margin = new Thickness(20, 8, 20, 20) };

            var header = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Center };
            var iconGrid = new Grid { Width = 30, Height = 30, Margin = new Thickness(0, 0, 11, 0) };
            iconGrid.Children.Add(new Ellipse {
                Fill = ParseBrush(systemDark ? "#33E05252" : "#1AD93838", Colors.Crimson)
            });
            iconGrid.Children.Add(new System.Windows.Shapes.Path {
                Data = Geometry.Parse("M15,9.5 V16.2 M15,20.2 V20.5"),
                Stroke = ParseBrush(systemDark ? "#FF8E8E" : "#C23B3B", Colors.Crimson),
                StrokeThickness = 2.1,
                StrokeStartLineCap = PenLineCap.Round,
                StrokeEndLineCap = PenLineCap.Round
            });
            header.Children.Add(iconGrid);
            header.Children.Add(new TextBlock {
                Text = japaneseUi ? "プラグインをインストールできません" : "无法安装主题插件",
                FontSize = 16,
                FontWeight = FontWeights.SemiBold,
                Foreground = PaletteBrush(chromePalette, "Ink", systemDark ? "#F0F4F1" : "#182D25"),
                VerticalAlignment = VerticalAlignment.Center
            });
            root.Children.Add(header);

            var detailBox = new Border {
                CornerRadius = new CornerRadius(10),
                Padding = new Thickness(13, 10, 13, 10),
                Margin = new Thickness(0, 14, 0, 0),
                Background = PaletteBrush(chromePalette, "Card", systemDark ? "#1C2420" : "#FFFFFF"),
                BorderBrush = PaletteBrush(chromePalette, "Line", systemDark ? "#2F3D36" : "#DFE6DE"),
                BorderThickness = new Thickness(1),
                Child = new TextBlock {
                    Text = String.IsNullOrWhiteSpace(detail)
                        ? (japaneseUi ? "パッケージ形式が正しくありません。" : "插件包格式无效。")
                        : detail,
                    FontSize = 13,
                    LineHeight = 19,
                    Foreground = PaletteBrush(chromePalette, "Soft", systemDark ? "#9FB2A7" : "#5B7066"),
                    TextWrapping = TextWrapping.Wrap
                }
            };
            root.Children.Add(detailBox);

            var closeBtn = CreateButton(japaneseUi ? "閉じる" : "关闭", primary: true);
            closeBtn.IsDefault = true;
            closeBtn.IsCancel = true;
            closeBtn.HorizontalAlignment = HorizontalAlignment.Right;
            closeBtn.Margin = new Thickness(0, 18, 0, 0);
            closeBtn.Background = PaletteBrush(chromePalette, "Accent", "#195F48");
            closeBtn.Foreground = PaletteBrush(chromePalette, "OnAccent", "#FFFFFF");
            closeBtn.Click += delegate { window.Close(); };
            root.Children.Add(closeBtn);

            window.Content = root;
            window.Background = PaletteBrush(chromePalette, "Canvas", systemDark ? "#121815" : "#F8F8F4");
            window.Foreground = PaletteBrush(chromePalette, "Ink", systemDark ? "#F0F4F1" : "#182D25");
            window.ShowDialog();
        }

        Window CreateBaseWindow(double width)
        {
            var w = new Window {
                Title = "Finput",
                Width = width,
                SizeToContent = SizeToContent.Height,
                ResizeMode = ResizeMode.NoResize,
                WindowStartupLocation = WindowStartupLocation.CenterScreen,
                UseLayoutRounding = true,
                SnapsToDevicePixels = true,
                FontFamily = new FontFamily("Noto Sans SC"),
                FontSize = 14
            };
            if (ownerWindow != null && ownerWindow.IsVisible)
            {
                w.Owner = ownerWindow;
                w.WindowStartupLocation = WindowStartupLocation.CenterOwner;
                w.ShowInTaskbar = false;
            }
            TextOptions.SetTextFormattingMode(w, TextFormattingMode.Ideal);
            var icon = LoadEmbeddedIcon();
            if (icon != null) w.Icon = icon;
            w.SourceInitialized += delegate {
                ApplyDwmAttributes(new WindowInteropHelper(w).Handle);
            };
            w.PreviewKeyDown += (s, e) => {
                if (e.Key == Key.Escape)
                {
                    e.Handled = true;
                    w.Close();
                }
            };
            w.MouseLeftButtonDown += (s, e) => {
                if (e.ButtonState == MouseButtonState.Pressed && !(e.OriginalSource is Button))
                {
                    try { w.DragMove(); } catch { }
                }
            };
            return w;
        }

        void ApplyChromeColors()
        {
            if (window == null) return;
            var canvas = PaletteBrush(chromePalette, "Canvas", systemDark ? "#121815" : "#F8F8F4");
            var ink = PaletteBrush(chromePalette, "Ink", systemDark ? "#F0F4F1" : "#182D25");
            var soft = PaletteBrush(chromePalette, "Soft", systemDark ? "#9FB2A7" : "#5B7066");
            var accent = PaletteBrush(chromePalette, "Accent", "#195F48");
            var onAccent = PaletteBrush(chromePalette, "OnAccent", "#FFFFFF");
            var line = PaletteBrush(chromePalette, "Line", systemDark ? "#2F3D36" : "#DFE6DE");
            var tint = PaletteBrush(chromePalette, "Tint", systemDark ? "#22342B" : "#E4EFE7");
            var danger = ParseBrush(systemDark ? "#FF8E8E" : "#C23B3B", Colors.Crimson);
            var dangerTint = ParseBrush(systemDark ? "#33E05252" : "#1AD93838", Colors.Crimson);

            window.Background = canvas;
            window.Foreground = ink;
            if (stageBorder != null) stageBorder.BorderBrush = line;
            if (titleText != null) titleText.Foreground = ink;
            if (descText != null) descText.Foreground = soft;
            if (metaText != null) metaText.Foreground = soft;
            if (kindPill != null) kindPill.Background = tint;
            if (kindText != null) kindText.Foreground = accent;
            if (errorBanner != null) errorBanner.Background = dangerTint;
            if (errorText != null) errorText.Foreground = danger;
            if (cancelBtn != null)
            {
                cancelBtn.Background = tint;
                cancelBtn.Foreground = accent;
            }
            if (primaryBtn != null)
            {
                primaryBtn.Background = accent;
                primaryBtn.Foreground = onAccent;
            }
            if (swatchDot != null && plugin != null)
                swatchDot.Fill = CreatePluginSwatchBrush(plugin, systemDark);

            var card = PaletteBrush(chromePalette, "Card", systemDark ? "#1C2420" : "#FFFFFF");
            window.Resources[typeof(ToolTip)] = CreateToolTipStyle(card, ink, line);
        }

        void RebuildPreviewStage()
        {
            if (stageGrid == null || plugin == null) return;
            StopAnimation();
            stageGrid.Children.Clear();
            previewSurface = null;
            windowOverlay = null;
            cardBgOverlay = null;
            fgOverlay = null;
            overhangOverlay = null;
            ambientOverlay = null;

            Dictionary<string, string> pal;
            ThemeChrome chrome;
            if (plugin.IsTheme)
            {
                pal = plugin.ResolvePalette(previewDark, previewVariant);
                chrome = plugin.Chrome;
            }
            else
            {
                pal = Preferences.PaletteInCatalog(activeScheme, previewDark, activeVariant, catalog);
                var activeThemePlugin = catalog != null ? catalog.FindTheme(activeScheme) : null;
                chrome = activeThemePlugin != null ? activeThemePlugin.Chrome : new ThemeChrome();
            }

            bool hasPrompt = chrome.Prompt.Length != 0;
            bool hasShader = previewRenderer != null && previewRenderer.HasSurface;

            // Stage background layer matches Settings' Candidate Window preview stage.
            var stageBg = new Border {
                Background = CreateDotGridBrush(
                    PaletteColor(pal, "Stage", PaletteColor(pal, "Canvas", previewDark ? "#141A17" : "#EAF1E7")),
                    PaletteColor(pal, "GridDot", PaletteColor(pal, "Line", previewDark ? "#26332C" : "#CEDBCD")))
            };
            stageGrid.Children.Add(stageBg);

            bool hasAmbient = previewRenderer != null && previewRenderer.HasOverlay("ambient");
            if (!hasAmbient && previewRenderer != null && previewRenderer.HasOverlay("window"))
            {
                var bgHost = new Grid { IsHitTestVisible = false };
                windowOverlay = new NativeOverlayElement(bgHost, "window", 11);
                bgHost.Children.Add(windowOverlay);
                stageGrid.Children.Add(bgHost);
            }

            // Miniature Finput candidate card rendered identically to CandidateWindow.
            var cardColor = PaletteColor(pal, "Card", previewDark ? "#1C2420" : "#FFFFFF");
            Brush cardFill;
            if (hasShader)
            {
                previewSurface = new NativeSurfaceBrush(144, 64, previewDark, 0.72f, false);
                previewSurface.Render(previewRenderer, 0f);
                cardFill = previewSurface.Brush;
            }
            else
            {
                cardFill = FreezeBrush(new SolidColorBrush(cardColor));
            }

            var edgeBrush = PaletteBrush(pal, "CandidateEdge",
                PaletteString(pal, "Line", previewDark ? "#33473C" : "#B8C9BE"));
            var inkBrush = PaletteBrush(pal, "Ink", previewDark ? "#EFF5F1" : "#182D25");
            var softBrush = PaletteBrush(pal, "Soft", previewDark ? "#9FB3A8" : "#5B7066");
            var accentColor = PaletteColor(pal, "Accent", "#195F48");
            var accentBrush = FreezeBrush(new SolidColorBrush(accentColor));
            var onAccentBrush = PaletteBrush(pal, "OnAccent", "#FFFFFF");
            var tintColor = PaletteColor(pal, "Tint", previewDark ? "#24392E" : "#E4EFE7");
            Brush tintBrush = hasShader
                ? FreezeBrush(new SolidColorBrush(Color.FromArgb(
                    (byte)Math.Round((previewDark ? 0.78 : 0.72) * 255.0),
                    tintColor.R, tintColor.G, tintColor.B)))
                : FreezeBrush(new SolidColorBrush(tintColor));

            double radius = Math.Max(0, Math.Min(20, chrome.CornerRadius));
            double borderThick = Math.Max(0, Math.Min(2.5, chrome.BorderThickness));

            string shadow = previewDark ? chrome.DarkShadow : chrome.LightShadow;
            Effect cardEffect;
            if (shadow == "glow" || shadow == "offset")
            {
                cardEffect = new DropShadowEffect {
                    Color = accentColor,
                    BlurRadius = shadow == "glow" ? 16 : 0,
                    ShadowDepth = shadow == "glow" ? 0 : 4,
                    Direction = 315,
                    Opacity = shadow == "glow" ? 0.32 : 0.85
                };
            }
            else
            {
                cardEffect = CreateCardShadow(previewDark);
            }

            cardBorder = new Border {
                HorizontalAlignment = HorizontalAlignment.Center,
                VerticalAlignment = VerticalAlignment.Center,
                CornerRadius = new CornerRadius(radius),
                Background = cardFill,
                BorderBrush = edgeBrush,
                BorderThickness = new Thickness(borderThick),
                Padding = new Thickness(13, 9, 13, 9),
                Effect = cardEffect
            };

            var cardStack = new StackPanel();

            // Reading header row
            var readingRow = new DockPanel { Margin = new Thickness(2, 0, 2, 6) };
            if (hasPrompt)
            {
                var statusTag = new TextBlock {
                    Text = japaneseUi ? "[JA]" : "[ZH]",
                    FontFamily = new FontFamily("Consolas"),
                    FontSize = 10.5,
                    Foreground = softBrush,
                    VerticalAlignment = VerticalAlignment.Center
                };
                DockPanel.SetDock(statusTag, Dock.Right);
                readingRow.Children.Add(statusTag);

                var promptLine = new TextBlock { FontSize = 12.5, VerticalAlignment = VerticalAlignment.Center };
                promptLine.Inlines.Add(new Run(chrome.Prompt + " ") {
                    FontFamily = new FontFamily("Consolas"),
                    Foreground = accentBrush,
                    FontWeight = FontWeights.SemiBold
                });
                promptLine.Inlines.Add(new Run(japaneseUi ? "nihongo" : "nihao") {
                    FontFamily = new FontFamily("Consolas"),
                    Foreground = inkBrush
                });
                promptLine.Inlines.Add(new Run(previewDark ? "\u2588" : "_") {
                    FontFamily = new FontFamily("Consolas"),
                    Foreground = accentBrush
                });
                readingRow.Children.Add(promptLine);
            }
            else
            {
                readingRow.Children.Add(new TextBlock {
                    Text = japaneseUi ? "にほんご" : "nihao",
                    FontSize = 12,
                    Foreground = softBrush
                });
            }
            cardStack.Children.Add(readingRow);

            // Sample candidates row
            string[] words = japaneseUi
                ? new[] { "日本語", "二本", "日本" }
                : new[] { "你好", "拟好", "你号" };
            var candRow = new StackPanel { Orientation = Orientation.Horizontal };
            for (int i = 0; i < words.Length; ++i)
            {
                bool active = i == 0;
                var tb = new TextBlock { FontSize = 13.5 };
                var numRun = new Run((i + 1).ToString()) {
                    FontSize = 10.5,
                    Foreground = active && chrome.AccentSelection ? onAccentBrush : softBrush
                };
                if (hasPrompt) numRun.FontFamily = new FontFamily("Consolas");
                tb.Inlines.Add(numRun);
                tb.Inlines.Add(new Run("  " + words[i]) {
                    Foreground = active && chrome.AccentSelection ? onAccentBrush : inkBrush
                });

                var pill = new Border {
                    CornerRadius = new CornerRadius(active && chrome.AccentSelection ? 2 : 6),
                    Padding = new Thickness(8, 3, 8, 3),
                    Margin = new Thickness(i == 0 ? 0 : 2, 0, 0, 0),
                    Background = active ? (chrome.AccentSelection ? accentBrush : tintBrush) : Brushes.Transparent,
                    Child = tb
                };
                candRow.Children.Add(pill);
            }
            cardStack.Children.Add(candRow);
            if (previewRenderer != null && previewRenderer.HasOverlay("background"))
            {
                var cardContent = new Grid();
                var bgHost = new Grid { Margin = new Thickness(-13, -9, -13, -9), IsHitTestVisible = false };
                cardBgOverlay = new NativeOverlayElement(bgHost, "background", Math.Max(0, radius - borderThick));
                bgHost.Children.Add(cardBgOverlay);
                cardContent.Children.Add(bgHost);
                cardContent.Children.Add(cardStack);
                cardBorder.Child = cardContent;
            }
            else
            {
                cardBorder.Child = cardStack;
            }
            // Keep the overhang outside the card's rounded clip. The card determines
            // the width of both rows, even when the sample text changes language.
            Grid cardHost = stageGrid;
            bool hasOverhang = plugin.OverhangHeight > 0 && previewRenderer != null && previewRenderer.HasOverlay("overhang");
            bool hasFg = previewRenderer != null && previewRenderer.HasOverlay("foreground");
            if (hasOverhang)
            {
                var group = new StackPanel {
                    HorizontalAlignment = HorizontalAlignment.Center,
                    VerticalAlignment = VerticalAlignment.Center,
                    Margin = new Thickness(0, 12, 0, 12)
                };
                var topHost = new Grid { Height = plugin.OverhangHeight, IsHitTestVisible = false };
                overhangOverlay = new NativeOverlayElement(topHost, "overhang", radius);
                topHost.Children.Add(overhangOverlay);
                group.Children.Add(topHost);
                cardHost = new Grid();
                group.Children.Add(cardHost);
                stageGrid.Children.Add(group);
            }
            else if (hasFg && hasAmbient)
            {
                cardHost = new Grid {
                    HorizontalAlignment = HorizontalAlignment.Center,
                    VerticalAlignment = VerticalAlignment.Center
                };
                stageGrid.Children.Add(cardHost);
            }
            cardHost.Children.Add(cardBorder);

            // Foreground Lua overlay (e.g. corner frost, card sparkles)
            if (hasFg)
            {
                var fgHost = new Grid { IsHitTestVisible = false };
                fgOverlay = new NativeOverlayElement(fgHost, "foreground", (hasOverhang || hasAmbient) ? radius : 11);
                fgHost.Children.Add(fgOverlay);
                cardHost.Children.Add(fgHost);
            }
            // Ambient Lua overlay (unclipped around the card, e.g. petals, fireflies, leaves, snowfall)
            if (hasAmbient)
            {
                var ambHost = new Grid { IsHitTestVisible = false };
                ambientOverlay = new NativeOverlayElement(ambHost, "ambient", radius, cardElement: cardBorder);
                ambHost.Children.Add(ambientOverlay);
                stageGrid.Children.Add(ambHost);
            }
            else if (plugin.IsEffect && !HasAnimatedOverlay)
            {
                // Graceful decorative accent when FinputTheme.dll is unavailable
                stageGrid.Children.Add(CreateFallbackEffectAccents(plugin, previewDark));
            }

            // Subtle floating Light/Dark preview toggle button in top-right corner
            modeToggleIcon = BuildModeIcon(previewDark, PaletteBrush(pal, "Ink", previewDark ? "#EFF5F1" : "#182D25"));
            var pillBgColor = PaletteColor(pal, "Card", previewDark ? "#1C2420" : "#FFFFFF");
            var pillBorderColor = PaletteColor(pal, "Line", previewDark ? "#2F3D36" : "#DFE6DE");
            modeToggleBtn = new Button {
                Width = 26,
                Height = 26,
                HorizontalAlignment = HorizontalAlignment.Right,
                VerticalAlignment = VerticalAlignment.Top,
                Margin = new Thickness(0, 8, 8, 0),
                Cursor = Cursors.Hand,
                FocusVisualStyle = null,
                Content = modeToggleIcon,
                Background = FreezeBrush(new SolidColorBrush(Color.FromArgb(204, pillBgColor.R, pillBgColor.G, pillBgColor.B))),
                BorderBrush = FreezeBrush(new SolidColorBrush(Color.FromArgb(140, pillBorderColor.R, pillBorderColor.G, pillBorderColor.B))),
                BorderThickness = new Thickness(1),
                ToolTip = previewDark
                    ? (japaneseUi ? "ライト表示をプレビュー" : "预览浅色效果")
                    : (japaneseUi ? "ダーク表示をプレビュー" : "预览深色效果"),
                Template = CreateRoundIconButtonTemplate()
            };
            modeToggleBtn.Click += delegate {
                previewDark = !previewDark;
                RebuildPreviewStage();
            };
            stageGrid.Children.Add(modeToggleBtn);

            if (previewSurface != null || HasAnimatedOverlay)
                StartAnimation();
        }

        void StartAnimation()
        {
            animClock.Restart();
            RenderPreviewFrame(0f);
            int fps = 30;
            if (previewRenderer != null)
            {
                int targetFps = 0;
                if (previewSurface != null) targetFps = Math.Max(targetFps, previewRenderer.SurfaceFps);
                if (HasAnimatedOverlay) targetFps = Math.Max(targetFps, previewRenderer.OverlayFps);
                if (targetFps > 0) fps = targetFps;
            }
            animTimer = new DispatcherTimer(DispatcherPriority.Render) {
                Interval = TimeSpan.FromMilliseconds(Math.Max(16, (int)Math.Round(1000.0 / fps)))
            };
            animTimer.Tick += delegate {
                float t = (float)(animClock.Elapsed.TotalSeconds % 3600.0);
                RenderPreviewFrame(t);
            };
            animTimer.Start();
        }

        void RenderPreviewFrame(float time)
        {
            if (previewRenderer == null) return;
            if (previewSurface != null)
                previewSurface.Render(previewRenderer, time);
            if (windowOverlay != null)
                windowOverlay.Update(previewRenderer, previewDark, time, lang);
            if (cardBgOverlay != null)
                cardBgOverlay.Update(previewRenderer, previewDark, time, lang);
            if (fgOverlay != null)
                fgOverlay.Update(previewRenderer, previewDark, time, lang);
            if (overhangOverlay != null)
                overhangOverlay.Update(previewRenderer, previewDark, time, lang);
            if (ambientOverlay != null)
                ambientOverlay.Update(previewRenderer, previewDark, time, lang);
        }

        void StopAnimation()
        {
            if (animTimer != null)
            {
                animTimer.Stop();
                animTimer = null;
            }
        }

        void DisposePreview()
        {
            StopAnimation();
            if (previewRenderer != null)
            {
                previewRenderer.Dispose();
                previewRenderer = null;
            }
        }

        string KindLabel(string kind)
        {
            if (String.Equals(kind, "effect", StringComparison.OrdinalIgnoreCase))
                return japaneseUi ? "エフェクト" : "特效";
            if (String.Equals(kind, "bundle", StringComparison.OrdinalIgnoreCase))
                return japaneseUi ? "バンドル" : "主题套装";
            return japaneseUi ? "テーマ" : "主题";
        }

        void ApplyDwmAttributes(IntPtr hwnd)
        {
            if (hwnd == IntPtr.Zero) return;
            try
            {
                int darkVal = systemDark ? 1 : 0;
                DwmSetWindowAttribute(hwnd, 20, ref darkVal, sizeof(int));
                int roundVal = 2; // DWMWCP_ROUND (Windows 11)
                DwmSetWindowAttribute(hwnd, 33, ref roundVal, sizeof(int));

                var canvasCol = PaletteColor(chromePalette, "Canvas", systemDark ? "#121815" : "#F8F8F4");
                int captionRef = canvasCol.R | (canvasCol.G << 8) | (canvasCol.B << 16);
                DwmSetWindowAttribute(hwnd, 35, ref captionRef, sizeof(int));

                var softCol = PaletteColor(chromePalette, "Soft", systemDark ? "#9FB2A7" : "#5B7066");
                int textRef = softCol.R | (softCol.G << 8) | (softCol.B << 16);
                DwmSetWindowAttribute(hwnd, 36, ref textRef, sizeof(int));
            }
            catch { }
        }

        static Button CreateButton(string text, bool primary)
        {
            var btn = new Button {
                Content = text,
                FontSize = 13.5,
                FontWeight = primary ? FontWeights.SemiBold : FontWeights.Normal,
                Padding = primary ? new Thickness(20, 8, 20, 8) : new Thickness(16, 8, 16, 8),
                MinWidth = primary ? 86 : 74,
                Cursor = Cursors.Hand,
                FocusVisualStyle = null,
                Template = CreateRoundedButtonTemplate(8)
            };
            return btn;
        }

        static ControlTemplate CreateRoundedButtonTemplate(double radius)
        {
            var template = new ControlTemplate(typeof(Button));
            var border = new FrameworkElementFactory(typeof(Border));
            border.Name = "Surface";
            border.SetValue(Border.CornerRadiusProperty, new CornerRadius(radius));
            border.SetValue(Border.PaddingProperty, new TemplateBindingExtension(Control.PaddingProperty));
            border.SetValue(Border.BackgroundProperty, new TemplateBindingExtension(Control.BackgroundProperty));

            var presenter = new FrameworkElementFactory(typeof(ContentPresenter));
            presenter.SetValue(FrameworkElement.HorizontalAlignmentProperty, HorizontalAlignment.Center);
            presenter.SetValue(FrameworkElement.VerticalAlignmentProperty, VerticalAlignment.Center);
            border.AppendChild(presenter);
            template.VisualTree = border;

            var hover = new Trigger { Property = UIElement.IsMouseOverProperty, Value = true };
            hover.Setters.Add(new Setter(UIElement.OpacityProperty, 0.86, "Surface"));
            template.Triggers.Add(hover);

            var pressed = new Trigger { Property = Button.IsPressedProperty, Value = true };
            pressed.Setters.Add(new Setter(UIElement.OpacityProperty, 0.72, "Surface"));
            template.Triggers.Add(pressed);

            var disabled = new Trigger { Property = UIElement.IsEnabledProperty, Value = false };
            disabled.Setters.Add(new Setter(UIElement.OpacityProperty, 0.5, "Surface"));
            template.Triggers.Add(disabled);

            return template;
        }

        static Style CreateToolTipStyle(Brush bg, Brush fg, Brush border)
        {
            var style = new Style(typeof(ToolTip));
            style.Setters.Add(new Setter(Control.BackgroundProperty, bg));
            style.Setters.Add(new Setter(Control.ForegroundProperty, fg));
            style.Setters.Add(new Setter(Control.BorderBrushProperty, border));
            style.Setters.Add(new Setter(Control.BorderThicknessProperty, new Thickness(1)));
            style.Setters.Add(new Setter(Control.PaddingProperty, new Thickness(8, 4, 8, 4)));
            style.Setters.Add(new Setter(Control.FontSizeProperty, 12.0));

            var tpl = new ControlTemplate(typeof(ToolTip));
            var frame = new FrameworkElementFactory(typeof(Border));
            frame.SetValue(Border.BackgroundProperty, new TemplateBindingExtension(Control.BackgroundProperty));
            frame.SetValue(Border.BorderBrushProperty, new TemplateBindingExtension(Control.BorderBrushProperty));
            frame.SetValue(Border.BorderThicknessProperty, new TemplateBindingExtension(Control.BorderThicknessProperty));
            frame.SetValue(Border.CornerRadiusProperty, new CornerRadius(6));
            frame.SetValue(Border.PaddingProperty, new TemplateBindingExtension(Control.PaddingProperty));
            frame.AppendChild(new FrameworkElementFactory(typeof(ContentPresenter)));
            tpl.VisualTree = frame;
            style.Setters.Add(new Setter(Control.TemplateProperty, tpl));
            return style;
        }

        static ControlTemplate CreateRoundIconButtonTemplate()
        {
            var template = new ControlTemplate(typeof(Button));
            var border = new FrameworkElementFactory(typeof(Border));
            border.Name = "Surface";
            border.SetValue(Border.CornerRadiusProperty, new CornerRadius(13));
            border.SetValue(Border.BackgroundProperty, new TemplateBindingExtension(Control.BackgroundProperty));
            border.SetValue(Border.BorderBrushProperty, new TemplateBindingExtension(Control.BorderBrushProperty));
            border.SetValue(Border.BorderThicknessProperty, new TemplateBindingExtension(Control.BorderThicknessProperty));

            var presenter = new FrameworkElementFactory(typeof(ContentPresenter));
            presenter.SetValue(FrameworkElement.HorizontalAlignmentProperty, HorizontalAlignment.Center);
            presenter.SetValue(FrameworkElement.VerticalAlignmentProperty, VerticalAlignment.Center);
            border.AppendChild(presenter);
            template.VisualTree = border;

            var hover = new Trigger { Property = UIElement.IsMouseOverProperty, Value = true };
            hover.Setters.Add(new Setter(UIElement.OpacityProperty, 1.0, "Surface"));
            template.Triggers.Add(hover);

            var normal = new Trigger { Property = UIElement.IsMouseOverProperty, Value = false };
            normal.Setters.Add(new Setter(UIElement.OpacityProperty, 0.78, "Surface"));
            template.Triggers.Add(normal);

            return template;
        }

        static Canvas BuildModeIcon(bool isCurrentlyDark, Brush stroke)
        {
            var c = new Canvas { Width = 14, Height = 14 };
            // Show sun icon when currently dark (click to preview light), moon when currently light.
            string geo = isCurrentlyDark
                ? "M7,4.7 A2.3,2.3 0 1 0 7,9.3 A2.3,2.3 0 1 0 7,4.7 Z M7,1.4 V2.8 M7,11.2 V12.6 M1.4,7 H2.8 M11.2,7 H12.6 M3.0,3.0 L4.0,4.0 M11.0,3.0 L10.0,4.0 M3.0,11.0 L4.0,10.0 M11.0,11.0 L10.0,10.0"
                : "M11.4,8.5 A4.7,4.7 0 1 1 5.5,2.6 A4.2,4.2 0 0 0 11.4,8.5 Z";
            c.Children.Add(new System.Windows.Shapes.Path {
                Data = Geometry.Parse(geo),
                Stroke = stroke,
                StrokeThickness = 1.25,
                StrokeStartLineCap = PenLineCap.Round,
                StrokeEndLineCap = PenLineCap.Round,
                StrokeLineJoin = PenLineJoin.Round
            });
            return c;
        }

        static Effect CreateCardShadow(bool isDark)
        {
            return new DropShadowEffect {
                Color = Colors.Black,
                BlurRadius = 16,
                ShadowDepth = 4,
                Direction = 270,
                Opacity = isDark ? 0.36 : 0.09
            };
        }

        static Brush CreateDotGridBrush(Color bg, Color dot)
        {
            var group = new DrawingGroup();
            group.Children.Add(new GeometryDrawing(
                FreezeBrush(new SolidColorBrush(bg)), null, new RectangleGeometry(new Rect(0, 0, 14, 14))));
            group.Children.Add(new GeometryDrawing(
                FreezeBrush(new SolidColorBrush(Color.FromArgb(140, dot.R, dot.G, dot.B))),
                null, new EllipseGeometry(new Point(7, 7), 0.9, 0.9)));
            group.Freeze();
            var brush = new DrawingBrush(group) {
                TileMode = TileMode.Tile,
                Viewport = new Rect(0, 0, 14, 14),
                ViewportUnits = BrushMappingMode.Absolute,
                Viewbox = new Rect(0, 0, 14, 14),
                ViewboxUnits = BrushMappingMode.Absolute
            };
            brush.Freeze();
            return brush;
        }

        static UIElement CreateFallbackEffectAccents(ThemePlugin effectPlugin, bool isDark)
        {
            var canvas = new Canvas { IsHitTestVisible = false };
            var brush = CreatePluginSwatchBrush(effectPlugin, isDark);
            double[,] pts = { { 36, 22, 6 }, { 318, 28, 8 }, { 64, 104, 5 }, { 334, 96, 6 }, { 296, 18, 4 } };
            for (int i = 0; i < pts.GetLength(0); ++i)
            {
                var dot = new Ellipse { Width = pts[i, 2], Height = pts[i, 2], Fill = brush, Opacity = 0.55 };
                Canvas.SetLeft(dot, pts[i, 0]);
                Canvas.SetTop(dot, pts[i, 1]);
                canvas.Children.Add(dot);
            }
            return canvas;
        }

        static Brush CreatePluginSwatchBrush(ThemePlugin p, bool isDark)
        {
            string[] stops = isDark ? (p.SwatchDark ?? p.SwatchLight) : (p.SwatchLight ?? p.SwatchDark);
            if (stops != null && stops.Length >= 2)
            {
                var grad = new LinearGradientBrush { StartPoint = new Point(0, 0), EndPoint = new Point(1, 1) };
                for (int i = 0; i < stops.Length; ++i)
                    grad.GradientStops.Add(new GradientStop(ParseColor(stops[i], Color.FromRgb(0x19, 0x5F, 0x48)),
                        (double)i / (stops.Length - 1)));
                grad.Freeze();
                return grad;
            }
            if (stops != null && stops.Length == 1)
                return ParseBrush(stops[0], Color.FromRgb(0x19, 0x5F, 0x48));
            var pal = p.ResolvePalette(isDark);
            return PaletteBrush(pal, "Accent", "#195F48");
        }

        static ImageSource LoadEmbeddedIcon()
        {
            try
            {
                var asm = Assembly.GetExecutingAssembly();
                var rm = new ResourceManager(asm.GetName().Name + ".g", asm);
                using (var stream = rm.GetStream("finput.ico"))
                {
                    if (stream == null) return null;
                    var frame = BitmapFrame.Create(stream, BitmapCreateOptions.None, BitmapCacheOption.OnLoad);
                    frame.Freeze();
                    return frame;
                }
            }
            catch { return null; }
        }

        static string PaletteString(Dictionary<string, string> pal, string key, string fallback)
        {
            string v;
            return pal != null && pal.TryGetValue(key, out v) && !String.IsNullOrWhiteSpace(v) ? v : fallback;
        }

        static Color PaletteColor(Dictionary<string, string> pal, string key, string fallbackHex)
        {
            return ParseColor(PaletteString(pal, key, fallbackHex), ParseColor(fallbackHex, Colors.Gray));
        }

        static Color PaletteColor(Dictionary<string, string> pal, string key, Color fallback)
        {
            string v;
            if (pal != null && pal.TryGetValue(key, out v) && !String.IsNullOrWhiteSpace(v))
                return ParseColor(v, fallback);
            return fallback;
        }

        static Brush PaletteBrush(Dictionary<string, string> pal, string key, string fallbackHex)
        {
            return FreezeBrush(new SolidColorBrush(PaletteColor(pal, key, fallbackHex)));
        }

        static Brush ParseBrush(string hex, Color fallback)
        {
            return FreezeBrush(new SolidColorBrush(ParseColor(hex, fallback)));
        }

        static Color ParseColor(string hex, Color fallback)
        {
            try { return (Color)ColorConverter.ConvertFromString(hex); }
            catch { return fallback; }
        }

        static SolidColorBrush FreezeBrush(SolidColorBrush b)
        {
            b.Freeze();
            return b;
        }
    }
}
