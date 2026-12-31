using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Diagnostics;
using System.Linq;
using System.Runtime.InteropServices;
using System.Threading;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Interop;
using System.Windows.Markup;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace Finput
{
    internal sealed class UpdateDialog
    {
        [DllImport("dwmapi.dll")]
        static extern int DwmSetWindowAttribute(IntPtr hwnd, int attribute, ref int value, int size);

        readonly Window owner;
        readonly string installDir;
        readonly bool dark;
        readonly bool japanese;
        readonly Dictionary<string, string> palette;
        readonly Action<UpdateCheckResult> onCheckUpdated;

        UpdateCheckResult currentResult;
        CancellationTokenSource cts;
        bool busy;
        PreparedUpdate resultPlan;

        Window window;
        TextBlock headingText;
        TextBlock versionLineText;
        Border metaPill;
        TextBlock metaPillText;
        TextBlock elevationHintText;
        Border notesCard;
        TextBox notesBox;
        StackPanel progressPanel;
        TextBlock progressStatusText;
        ProgressBar progressBar;
        TextBlock errorText;
        Button secondaryBtn;
        Button primaryBtn;

        UpdateDialog(Window owner, string installDir, UpdateCheckResult initialResult,
            bool dark, bool japanese, Dictionary<string, string> palette,
            Action<UpdateCheckResult> onCheckUpdated)
        {
            this.owner = owner;
            this.installDir = installDir;
            this.currentResult = initialResult;
            this.dark = dark;
            this.japanese = japanese;
            this.palette = palette;
            this.onCheckUpdated = onCheckUpdated;
        }

        internal static PreparedUpdate Show(Window owner, string installDir, UpdateCheckResult initialResult,
            bool dark, bool japanese, string activeScheme, int activeVariant, ThemeCatalog catalog,
            Action<UpdateCheckResult> onCheckUpdated)
        {
            var palette = Preferences.PaletteInCatalog(activeScheme, dark, activeVariant, catalog);
            var dialog = new UpdateDialog(owner, installDir, initialResult, dark, japanese, palette,
                onCheckUpdated);
            return dialog.Run();
        }

        string T(string zh, string ja) { return japanese ? ja : zh; }

        static SolidColorBrush Brush(string hex)
        {
            return (SolidColorBrush)new BrushConverter().ConvertFromString(hex);
        }

        SolidColorBrush PaletteBrush(string key, string fallback)
        {
            string hex;
            return palette != null && palette.TryGetValue(key, out hex) && !String.IsNullOrEmpty(hex)
                ? Brush(hex)
                : Brush(fallback);
        }

        Button CreateStyledButton(bool primary)
        {
            var bg = primary ? PaletteBrush("Accent", "#195F48") : PaletteBrush("Tint", "#E4EFE7");
            var fg = primary ? PaletteBrush("OnAccent", "#FFFFFF") : PaletteBrush("Accent", "#195F48");
            var btn = new Button {
                Padding = new Thickness(16, 8, 16, 8),
                FontSize = 13.5,
                FontWeight = primary ? FontWeights.Medium : FontWeights.Normal,
                Foreground = fg,
                Background = bg,
                BorderThickness = new Thickness(0),
                Cursor = System.Windows.Input.Cursors.Hand
            };
            var borderFactory = new FrameworkElementFactory(typeof(Border));
            borderFactory.Name = "Surface";
            borderFactory.SetValue(Border.CornerRadiusProperty, new CornerRadius(8));
            borderFactory.SetBinding(Border.PaddingProperty, new System.Windows.Data.Binding("Padding") {
                RelativeSource = new System.Windows.Data.RelativeSource(System.Windows.Data.RelativeSourceMode.TemplatedParent)
            });
            borderFactory.SetBinding(Border.BackgroundProperty, new System.Windows.Data.Binding("Background") {
                RelativeSource = new System.Windows.Data.RelativeSource(System.Windows.Data.RelativeSourceMode.TemplatedParent)
            });
            var contentFactory = new FrameworkElementFactory(typeof(ContentPresenter));
            contentFactory.SetValue(ContentPresenter.HorizontalAlignmentProperty, HorizontalAlignment.Center);
            contentFactory.SetValue(ContentPresenter.VerticalAlignmentProperty, VerticalAlignment.Center);
            borderFactory.AppendChild(contentFactory);

            var tpl = new ControlTemplate(typeof(Button)) { VisualTree = borderFactory };
            var hover = new Trigger { Property = UIElement.IsMouseOverProperty, Value = true };
            hover.Setters.Add(new Setter(UIElement.OpacityProperty, 0.85, "Surface"));
            tpl.Triggers.Add(hover);
            var disabled = new Trigger { Property = UIElement.IsEnabledProperty, Value = false };
            disabled.Setters.Add(new Setter(UIElement.OpacityProperty, 0.45, "Surface"));
            tpl.Triggers.Add(disabled);
            btn.Template = tpl;
            return btn;
        }

        PreparedUpdate Run()
        {
            var canvas = PaletteBrush("Canvas", dark ? "#141D1A" : "#F8F8F4");
            var card = PaletteBrush("Card", dark ? "#1C2824" : "#FFFFFF");
            var ink = PaletteBrush("Ink", dark ? "#ECF3EE" : "#182D25");
            var soft = PaletteBrush("Soft", dark ? "#9AB1A5" : "#5B7066");
            var line = PaletteBrush("Line", dark ? "#2C3D36" : "#DFE6DE");
            var tint = PaletteBrush("Tint", dark ? "#23362F" : "#E4EFE7");
            var accent = PaletteBrush("Accent", "#195F48");
            var danger = Brush(dark ? "#FF8E8E" : "#C23B3B");

            window = new Window {
                Title = T("检查更新", "アップデート"),
                Width = 468,
                SizeToContent = SizeToContent.Height,
                ResizeMode = ResizeMode.NoResize,
                WindowStartupLocation = owner != null ? WindowStartupLocation.CenterOwner : WindowStartupLocation.CenterScreen,
                Owner = owner,
                ShowInTaskbar = false,
                Background = canvas,
                Foreground = ink,
                FontFamily = new FontFamily("Noto Sans SC"),
                FontSize = 13.5,
                UseLayoutRounding = true,
                Language = XmlLanguage.GetLanguage(japanese ? "ja-JP" : "zh-CN")
            };
            try
            {
                window.Icon = BitmapFrame.Create(new Uri("pack://application:,,,/Finput.Settings;component/finput.ico", UriKind.Absolute));
            }
            catch { }

            window.SourceInitialized += delegate {
                try
                {
                    var handle = new WindowInteropHelper(window).Handle;
                    int darkValue = dark ? 1 : 0;
                    DwmSetWindowAttribute(handle, 20, ref darkValue, sizeof(int));
                }
                catch { }
            };

            var root = new StackPanel { Margin = new Thickness(24, 20, 24, 20) };

            headingText = new TextBlock {
                FontSize = 20,
                FontWeight = FontWeights.SemiBold,
                Foreground = ink,
                TextWrapping = TextWrapping.Wrap
            };
            root.Children.Add(headingText);

            versionLineText = new TextBlock {
                FontSize = 13,
                Foreground = soft,
                Margin = new Thickness(0, 4, 0, 0),
                TextWrapping = TextWrapping.Wrap
            };
            root.Children.Add(versionLineText);

            metaPill = new Border {
                Background = tint,
                CornerRadius = new CornerRadius(6),
                Padding = new Thickness(10, 5, 10, 5),
                Margin = new Thickness(0, 12, 0, 0),
                HorizontalAlignment = HorizontalAlignment.Left,
                Visibility = Visibility.Collapsed
            };
            metaPillText = new TextBlock {
                FontSize = 12,
                Foreground = accent,
                FontWeight = FontWeights.Medium,
                TextWrapping = TextWrapping.Wrap
            };
            metaPill.Child = metaPillText;
            root.Children.Add(metaPill);

            elevationHintText = new TextBlock {
                FontSize = 12,
                Foreground = soft,
                Margin = new Thickness(0, 8, 0, 0),
                TextWrapping = TextWrapping.Wrap,
                Visibility = Visibility.Collapsed
            };
            root.Children.Add(elevationHintText);

            notesCard = new Border {
                Background = card,
                BorderBrush = line,
                BorderThickness = new Thickness(1),
                CornerRadius = new CornerRadius(10),
                Padding = new Thickness(12, 10, 12, 10),
                Margin = new Thickness(0, 12, 0, 0),
                Visibility = Visibility.Collapsed
            };
            notesBox = new TextBox {
                IsReadOnly = true,
                BorderThickness = new Thickness(0),
                Background = Brushes.Transparent,
                Foreground = ink,
                FontSize = 12.5,
                TextWrapping = TextWrapping.Wrap,
                VerticalScrollBarVisibility = ScrollBarVisibility.Auto,
                MaxHeight = 190
            };
            notesCard.Child = notesBox;
            root.Children.Add(notesCard);

            progressPanel = new StackPanel {
                Margin = new Thickness(0, 14, 0, 0),
                Visibility = Visibility.Collapsed
            };
            progressStatusText = new TextBlock {
                FontSize = 12.5,
                Foreground = soft,
                TextWrapping = TextWrapping.Wrap,
                Margin = new Thickness(0, 0, 0, 6)
            };
            progressBar = new ProgressBar {
                Height = 6,
                Minimum = 0,
                Maximum = 100,
                Foreground = accent,
                Background = tint,
                BorderThickness = new Thickness(0)
            };
            progressPanel.Children.Add(progressStatusText);
            progressPanel.Children.Add(progressBar);
            root.Children.Add(progressPanel);

            errorText = new TextBlock {
                FontSize = 12.5,
                Foreground = danger,
                TextWrapping = TextWrapping.Wrap,
                Margin = new Thickness(0, 10, 0, 0),
                Visibility = Visibility.Collapsed
            };
            root.Children.Add(errorText);

            var actions = new StackPanel {
                Orientation = Orientation.Horizontal,
                HorizontalAlignment = HorizontalAlignment.Right,
                Margin = new Thickness(0, 18, 0, 0)
            };
            secondaryBtn = CreateStyledButton(false);
            secondaryBtn.Margin = new Thickness(0, 0, 8, 0);
            primaryBtn = CreateStyledButton(true);
            primaryBtn.IsDefault = true;
            actions.Children.Add(secondaryBtn);
            actions.Children.Add(primaryBtn);
            root.Children.Add(actions);

            window.Content = root;

            window.Closing += delegate(object sender, CancelEventArgs e) {
                if (busy && cts != null)
                {
                    cts.Cancel();
                }
            };

            secondaryBtn.Click += delegate {
                if (busy && cts != null)
                {
                    cts.Cancel();
                    secondaryBtn.IsEnabled = false;
                    return;
                }
                window.Close();
            };

            primaryBtn.Click += async delegate {
                if (busy) return;
                if (currentResult == null || !currentResult.HasUpdate)
                {
                    await CheckNowAsync();
                    return;
                }
                if (currentResult.RequiresFullInstaller)
                {
                    string targetUrl = !String.IsNullOrWhiteSpace(currentResult.FullInstallerUrl)
                        ? currentResult.FullInstallerUrl
                        : currentResult.ReleasePageUrl;
                    if (!String.IsNullOrWhiteSpace(targetUrl))
                    {
                        try { Process.Start(new ProcessStartInfo(targetUrl) { UseShellExecute = true }); }
                        catch { }
                    }
                    window.Close();
                    return;
                }
                await DownloadAndLaunchAsync();
            };

            window.ContentRendered += async delegate {
                if (currentResult != null)
                    RenderResult(currentResult);
                else
                    await CheckNowAsync();
            };

            window.ShowDialog();
            return resultPlan;
        }

        void RenderChecking()
        {
            headingText.Text = T("正在检查更新…", "アップデートを確認しています…");
            versionLineText.Text = T("当前版本：v" + UpdateService.CurrentVersion, "現在のバージョン：v" + UpdateService.CurrentVersion);
            metaPill.Visibility = Visibility.Collapsed;
            elevationHintText.Visibility = Visibility.Collapsed;
            notesCard.Visibility = Visibility.Collapsed;
            errorText.Visibility = Visibility.Collapsed;
            progressPanel.Visibility = Visibility.Visible;
            progressBar.IsIndeterminate = true;
            progressStatusText.Text = T("正在连接内网 GitLab 获取版本信息…", "社内 GitLab から最新バージョン情報を取得しています…");
            primaryBtn.Visibility = Visibility.Collapsed;
            secondaryBtn.Content = T("取消", "キャンセル");
            secondaryBtn.IsEnabled = true;
        }

        void RenderResult(UpdateCheckResult result)
        {
            errorText.Visibility = Visibility.Collapsed;
            progressPanel.Visibility = Visibility.Collapsed;
            progressBar.IsIndeterminate = false;

            if (result == null || !result.HasUpdate)
            {
                headingText.Text = T("已是最新版本", "最新のバージョンです");
                versionLineText.Text = T("当前版本：v" + UpdateService.CurrentVersion, "現在のバージョン：v" + UpdateService.CurrentVersion);
                metaPill.Visibility = Visibility.Collapsed;
                elevationHintText.Visibility = Visibility.Collapsed;
                notesCard.Visibility = Visibility.Collapsed;
                secondaryBtn.Content = T("关闭", "閉じる");
                secondaryBtn.IsEnabled = true;
                primaryBtn.Content = T("重新检查", "再確認");
                primaryBtn.Visibility = Visibility.Visible;
                primaryBtn.IsEnabled = true;
                return;
            }

            headingText.Text = T("发现新版本 v" + result.LatestVersion, "新しいバージョン v" + result.LatestVersion + " が利用可能です");
            versionLineText.Text = "v" + result.CurrentVersion + "  →  v" + result.LatestVersion;

            if (result.RequiresFullInstaller)
            {
                metaPill.Visibility = Visibility.Visible;
                metaPillText.Text = T("此版本需要通过完整安装包升级", "このバージョンは完全インストーラーでの更新が必要です");
                elevationHintText.Visibility = Visibility.Collapsed;
                primaryBtn.Content = T("打开下载页面", "ダウンロードページを開く");
            }
            else
            {
                int count = result.ModulesToDownload == null ? 0 : result.ModulesToDownload.Length;
                string sizeText = UpdateService.FormatBytes(result.TotalDownloadBytes);
                metaPill.Visibility = Visibility.Visible;
                metaPillText.Text = count > 0
                    ? T(String.Format("增量更新 · {0} 个模块 · 约 {1}", count, sizeText),
                        String.Format("差分更新 · {0} モジュール · 約 {1}", count, sizeText))
                    : T("本地文件已接近最新，仅需刷新版本信息", "変更されたモジュールは少なく、すぐに適用できます");
                elevationHintText.Visibility = Visibility.Visible;
                elevationHintText.Text = result.RequiresElevation
                    ? T("包含输入法核心组件变更，应用更新时需确认一次 Windows 管理员提示，无需重启应用。",
                        "入力コンポーネントの変更を含むため、適用時に Windows の管理者確認が1回必要です（アプリの再起動は不要）。")
                    : T("本次无需管理员权限，点击后将自动在后台完成并重新打开设置。",
                        "管理者権限は不要です。クリックすると自動で適用され、設定画面が再起動します。");
                primaryBtn.Content = T("立即更新", "今すぐ更新");
            }

            if (!String.IsNullOrWhiteSpace(result.ReleaseNotes))
            {
                notesBox.Text = result.ReleaseNotes.Trim();
                notesCard.Visibility = Visibility.Visible;
            }
            else
            {
                notesCard.Visibility = Visibility.Collapsed;
            }

            secondaryBtn.Content = T("稍后再说", "あとで");
            secondaryBtn.IsEnabled = true;
            primaryBtn.Visibility = Visibility.Visible;
            primaryBtn.IsEnabled = true;
        }

        void RenderError(string message, bool retryCheck)
        {
            progressPanel.Visibility = Visibility.Collapsed;
            progressBar.IsIndeterminate = false;
            errorText.Text = message;
            errorText.Visibility = Visibility.Visible;
            secondaryBtn.Content = T("关闭", "閉じる");
            secondaryBtn.IsEnabled = true;
            primaryBtn.Content = retryCheck ? T("重试", "再試行") : T("重试更新", "もう一度更新");
            primaryBtn.Visibility = Visibility.Visible;
            primaryBtn.IsEnabled = true;
        }

        async Task CheckNowAsync()
        {
            busy = true;
            cts = new CancellationTokenSource();
            RenderChecking();
            try
            {
                var token = cts.Token;
                var result = await Task.Run(() =>
                    UpdateService.CheckForUpdate(installDir, UpdateService.CurrentVersion, token), token);
                currentResult = result;
                if (onCheckUpdated != null) onCheckUpdated(result);
                RenderResult(result);
            }
            catch (OperationCanceledException)
            {
                RenderError(T("已取消检查。", "確認をキャンセルしました。"), true);
            }
            catch (Exception ex)
            {
                RenderError(T("检查更新失败：" + ex.Message, "アップデートの確認に失敗しました：" + ex.Message), true);
            }
            finally
            {
                busy = false;
                if (cts != null) { cts.Dispose(); cts = null; }
            }
        }

        async Task DownloadAndLaunchAsync()
        {
            busy = true;
            cts = new CancellationTokenSource();
            errorText.Visibility = Visibility.Collapsed;
            progressPanel.Visibility = Visibility.Visible;
            progressBar.IsIndeterminate = false;
            progressBar.Value = 0;
            progressStatusText.Text = T("正在准备下载增量更新…", "差分アップデートのダウンロードを準備しています…");
            primaryBtn.Visibility = Visibility.Collapsed;
            secondaryBtn.Content = T("取消", "キャンセル");
            secondaryBtn.IsEnabled = true;

            try
            {
                var token = cts.Token;
                var progress = new Progress<UpdateProgress>(p => {
                    progressBar.Value = p.Percentage;
                    if (p.Phase == "downloading")
                    {
                        progressStatusText.Text = T(
                            String.Format("正在下载 {0}… {1} / {2}", p.CurrentModuleId,
                                UpdateService.FormatBytes(p.CompletedBytes), UpdateService.FormatBytes(p.TotalBytes)),
                            String.Format("{0} をダウンロード中… {1} / {2}", p.CurrentModuleId,
                                UpdateService.FormatBytes(p.CompletedBytes), UpdateService.FormatBytes(p.TotalBytes)));
                    }
                    else if (p.Phase == "verifying")
                    {
                        progressStatusText.Text = T("正在校验模块完整性（" + p.CurrentModuleId + "）…",
                            "モジュールの整合性を検証しています（" + p.CurrentModuleId + "）…");
                    }
                    else if (p.Phase == "extracting")
                    {
                        progressStatusText.Text = T("正在解包模块（" + p.CurrentModuleId + "）…",
                            "モジュールを展開しています（" + p.CurrentModuleId + "）…");
                    }
                    else
                    {
                        progressStatusText.Text = T("正在启动更新程序…", "アップデータを起動しています…");
                    }
                });

                var prepared = await Task.Run(() =>
                    UpdateService.DownloadAndStageUpdate(installDir, currentResult, progress, token), token);

                if (token.IsCancellationRequested || !window.IsVisible)
                {
                    UpdateService.TryDeleteDirectory(prepared.PlanDir);
                    token.ThrowIfCancellationRequested();
                    return;
                }
                busy = false;
                resultPlan = prepared;
                window.Close();
            }
            catch (OperationCanceledException)
            {
                RenderResult(currentResult);
                errorText.Text = T("已取消下载。", "ダウンロードをキャンセルしました。");
                errorText.Visibility = Visibility.Visible;
            }
            catch (Exception ex)
            {
                RenderResult(currentResult);
                RenderError(T("下载或校验失败：" + ex.Message, "ダウンロードまたは検証に失敗しました：" + ex.Message), false);
            }
            finally
            {
                busy = false;
                if (cts != null) { cts.Dispose(); cts = null; }
            }
        }
    }
}
