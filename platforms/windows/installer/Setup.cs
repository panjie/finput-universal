using System;
using System.ComponentModel;
using System.IO;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Interop;
using System.Windows.Markup;
using System.Windows.Media;
using System.Windows.Media.Imaging;

internal static class Setup
{
    [ComImport, Guid("DC1C5A9C-E88A-4dde-A5A1-60F82A20AEF7")]
    class FileOpenDialogClass { }

    [ComImport, Guid("42f85136-db7e-439c-85f1-e4075d135fc8"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IFileDialog
    {
        [PreserveSig] int Show(IntPtr parent);
        void SetFileTypes(uint cFileTypes, IntPtr rgFilterSpec);
        void SetFileTypeIndex(uint iFileType);
        void GetFileTypeIndex(out uint piFileType);
        void Advise(IntPtr pfde, out uint pdwCookie);
        void Unadvise(uint dwCookie);
        void SetOptions(uint fos);
        void GetOptions(out uint pfos);
        void SetDefaultFolder(IShellItem psi);
        void SetFolder(IShellItem psi);
        void GetFolder(out IShellItem ppsi);
        void GetCurrentSelection(out IShellItem ppsi);
        void SetFileName([MarshalAs(UnmanagedType.LPWStr)] string pszName);
        void GetFileName([MarshalAs(UnmanagedType.LPWStr)] out string pszName);
        void SetTitle([MarshalAs(UnmanagedType.LPWStr)] string pszTitle);
        void SetOkButtonLabel([MarshalAs(UnmanagedType.LPWStr)] string pszText);
        void SetFileNameLabel([MarshalAs(UnmanagedType.LPWStr)] string pszLabel);
        void GetResult(out IShellItem ppsi);
        void AddPlace(IShellItem psi, int alignment);
        void SetDefaultExtension([MarshalAs(UnmanagedType.LPWStr)] string pszDefaultExtension);
        void Close(int hr);
        void SetClientGuid(ref Guid guid);
        void ClearClientData();
        void SetFilter(IntPtr pFilter);
    }

    [ComImport, Guid("43826d1e-e718-42ee-bc55-a1e261c37bfe"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IShellItem
    {
        void BindToHandler(IntPtr pbc, ref Guid bhid, ref Guid riid, out IntPtr ppv);
        void GetParent(out IShellItem ppsi);
        void GetDisplayName(uint sigdnName, [MarshalAs(UnmanagedType.LPWStr)] out string ppszName);
        void GetAttributes(uint sfgaoMask, out uint psfgaoAttribs);
        void Compare(IShellItem psi, uint hint, out int piOrder);
    }

    [DllImport("shell32.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
    static extern int SHCreateItemFromParsingName(string pszPath, IntPtr pbc,
        [MarshalAs(UnmanagedType.LPStruct)] Guid riid, out IShellItem ppv);

    internal static string PickFolder(Window owner, string title, string initialDirectory)
    {
        const uint FosPickFolders = 0x00000020u;
        const uint FosForceFileSystem = 0x00000040u;
        const uint FosPathMustExist = 0x00000800u;
        const uint SigdnFileSysPath = 0x80058000u;
        const int ErrorCancelled = unchecked((int)0x800704C7);

        IFileDialog dialog = null;
        IShellItem initialItem = null;
        IShellItem resultItem = null;
        try {
            dialog = (IFileDialog)new FileOpenDialogClass();
            uint options;
            dialog.GetOptions(out options);
            dialog.SetOptions(options | FosPickFolders | FosForceFileSystem | FosPathMustExist);
            if (!String.IsNullOrEmpty(title)) dialog.SetTitle(title);
            if (!String.IsNullOrEmpty(initialDirectory) && Directory.Exists(initialDirectory)) {
                if (SHCreateItemFromParsingName(initialDirectory, IntPtr.Zero, typeof(IShellItem).GUID, out initialItem) == 0 &&
                    initialItem != null)
                    dialog.SetFolder(initialItem);
            }
            IntPtr hwnd = owner == null ? IntPtr.Zero : new WindowInteropHelper(owner).Handle;
            int hr = dialog.Show(hwnd);
            if (hr == ErrorCancelled) return null;
            if (hr < 0) Marshal.ThrowExceptionForHR(hr);
            dialog.GetResult(out resultItem);
            if (resultItem == null) return null;
            string path;
            resultItem.GetDisplayName(SigdnFileSysPath, out path);
            return path;
        } finally {
            if (resultItem != null) Marshal.ReleaseComObject(resultItem);
            if (initialItem != null) Marshal.ReleaseComObject(initialItem);
            if (dialog != null) Marshal.ReleaseComObject(dialog);
        }
    }

    internal static bool TryParseArguments(string[] args, out bool unattended, out string destination, out string error)
    {
        unattended = false;
        destination = null;
        error = null;
        for (int i = 0; i < args.Length; i++) {
            string arg = args[i];
            if (arg == "--install") {
                unattended = true;
            } else if (arg == "--dir") {
                if (i + 1 >= args.Length || String.IsNullOrWhiteSpace(args[i + 1])) {
                    error = "Missing path after --dir.";
                    return false;
                }
                destination = args[++i];
            } else if (arg.StartsWith("--dir=", StringComparison.Ordinal)) {
                destination = arg.Substring("--dir=".Length);
                if (String.IsNullOrWhiteSpace(destination)) {
                    error = "Missing path after --dir=.";
                    return false;
                }
            } else {
                error = "Unknown argument: " + arg;
                return false;
            }
        }
        return true;
    }

    [STAThread]
    static int Main(string[] args)
    {
        if (args.Length == 1 && args[0] == "--register-components") {
            try { InstallEngine.Register(); return 0; }
            catch (Exception ex) {
                try {
                    File.WriteAllText(Path.Combine(Path.GetTempPath(), "finput-register-error.txt"),
                        ex.Message, Encoding.UTF8);
                } catch { }
                return 1;
            }
        }
        bool unattended;
        string destination, argError;
        if (!TryParseArguments(args, out unattended, out destination, out argError)) {
            try {
                using (var error = new StreamWriter(Console.OpenStandardError(), new UTF8Encoding(false)) { AutoFlush = true })
                    error.WriteLine(argError);
            } catch { }
            return 1;
        }
        bool owner;
        using (var mutex = new Mutex(true, @"Local\Finput.Setup", out owner)) {
            if (!owner) {
                if (!unattended) MessageBox.Show(SetupText.System.Pick("Finput 安装程序已打开。", "Finput セットアップは既に起動しています。"), "Finput");
                return 1;
            }
            try {
                if (!unattended) return Show(destination);
                try {
                    // A GUI subsystem process often has no console; setting
                    // Console.OutputEncoding throws, and the default code page
                    // turns localized progress into '?'. Replace the writers
                    // with explicit UTF-8 streams for Install.ps1.
                    using (var output = new StreamWriter(Console.OpenStandardOutput(), new UTF8Encoding(false)) { AutoFlush = true })
                    using (var error = new StreamWriter(Console.OpenStandardError(), new UTF8Encoding(false)) { AutoFlush = true }) {
                        Console.SetOut(output);
                        Console.SetError(error);
                        try {
                            string target = String.IsNullOrWhiteSpace(destination) ? InstallLocation.InitialDestination : destination;
                            InstallEngine.Install(target, (value, message) => Console.WriteLine(message), SetupText.System);
                            return 0;
                        }
                        catch (Exception ex) { Console.Error.WriteLine(ex.Message); return 1; }
                    }
                }
                catch (Exception ex) { Console.Error.WriteLine(ex.Message); return 1; }
            } finally { mutex.ReleaseMutex(); }
        }
    }

    static int Show(string destinationOverride)
    {
        string existing = InstallLocation.FindExisting();
        bool upgrade = existing != null;
        string initial = String.IsNullOrWhiteSpace(destinationOverride) ? InstallLocation.InitialDestination : destinationOverride;
        var setup = new SetupWindow(SetupText.System, upgrade, initial, existing, null);
        setup.Window.ShowDialog();
        return setup.Result;
    }
}

internal sealed class SetupWindow
{
    internal readonly Window Window;
    internal int Result;

    internal SetupWindow(SetupText text, bool upgrade)
        : this(text, upgrade, InstallEngine.Destination, upgrade ? InstallEngine.Destination : null, null)
    {
    }

    internal SetupWindow(SetupText text, bool upgrade, string initialDestination,
        string existingInstall, Func<Window, string, string, string> pickFolder)
    {
        var assembly = Assembly.GetExecutingAssembly();
        Window window;
        using (var xaml = assembly.GetManifestResourceStream("Setup.xaml")) window = (Window)XamlReader.Load(xaml);
        Window = window;
        window.Language = text.Language;
        window.Title = text.Pick("Finput 安装程序", "Finput セットアップ");
        ((TextBlock)window.FindName("Subtitle")).Text = text.Pick("中文拼音  /  日本語ローマ字", "中国語ピンイン  /  日本語ローマ字");
        using (var icon = assembly.GetManifestResourceStream("finput.ico")) {
            window.Icon = BitmapFrame.Create(icon, BitmapCreateOptions.None, BitmapCacheOption.OnLoad);
            ((Image)window.FindName("Mark")).Source = window.Icon;
        }
        var heading = (TextBlock)window.FindName("Heading");
        var description = (TextBlock)window.FindName("Description");
        var label = (TextBlock)window.FindName("DetailLabel");
        var detail = (TextBlock)window.FindName("Detail");
        var locationPanel = (Grid)window.FindName("LocationPanel");
        var locationInput = (TextBox)window.FindName("LocationInput");
        var browse = (Button)window.FindName("BrowseButton");
        var locationHint = (TextBlock)window.FindName("LocationHint");
        var progress = (ProgressBar)window.FindName("Progress");
        var action = (Button)window.FindName("ActionButton");
        var close = (Button)window.FindName("CloseButton");
        var hintBrush = new SolidColorBrush(Color.FromRgb(0x52, 0x67, 0x5D));
        var errorBrush = new SolidColorBrush(Color.FromRgb(0xB4, 0x23, 0x18));
        var folderPicker = pickFolder ?? new Func<Window, string, string, string>(Setup.PickFolder);

        heading.Text = upgrade ? text.Pick("更新 Finput", "Finput の更新") : text.Pick("安装 Finput", "Finput のインストール");
        description.Text = upgrade ? text.Pick("更新输入引擎与词库，沿用已有设置和学习记录。", "既存の設定と学習履歴を引き継ぎ、入力エンジンと辞書を更新します。") : text.Pick("为当前 Windows 用户安装中日双语输入法和离线词库。", "現在の Windows ユーザーに、中国語・日本語の入力機能とオフライン辞書をインストールします。");
        label.Text = text.Pick("安装位置", "インストール先");
        locationInput.Text = initialDestination ?? "";
        detail.Text = locationInput.Text;
        browse.Content = text.Pick("浏览…", "参照…");
        action.Content = upgrade ? text.Pick("开始更新", "更新を開始") : text.Pick("开始安装", "インストールを開始");
        close.Content = text.Pick("取消", "キャンセル");

        bool busy = false, complete = false;
        Action updateRelocationHint = delegate {
            if (upgrade && !String.IsNullOrEmpty(existingInstall) &&
                !String.IsNullOrWhiteSpace(locationInput.Text) &&
                !InstallLocation.SamePathOrNormalized(existingInstall, locationInput.Text)) {
                locationHint.Foreground = hintBrush;
                locationHint.Text = text.Pick(
                    "将把现有设置、词库、语音模型和学习记录迁移到新目录。",
                    "既存の設定・辞書・音声モデル・学習履歴を新しいフォルダーへ移行します。");
                locationHint.Visibility = Visibility.Visible;
            } else {
                locationHint.Text = "";
                locationHint.Visibility = Visibility.Collapsed;
            }
        };
        updateRelocationHint();

        locationInput.TextChanged += delegate {
            if (!busy && !complete) updateRelocationHint();
        };

        browse.Click += delegate {
            if (busy || complete) return;
            try {
                string startDir = InstallLocation.NearestExistingDirectory(locationInput.Text);
                string picked = folderPicker(window, text.Pick("选择安装目录", "インストール先フォルダーを選択"), startDir);
                if (!String.IsNullOrWhiteSpace(picked)) {
                    locationInput.Text = InstallLocation.ResolvePickedFolder(picked);
                    locationInput.CaretIndex = locationInput.Text.Length;
                    updateRelocationHint();
                }
            } catch (Exception ex) {
                locationHint.Foreground = errorBrush;
                locationHint.Text = ex.Message;
                locationHint.Visibility = Visibility.Visible;
            }
        };

        window.Closing += delegate(object sender, CancelEventArgs e) { e.Cancel = busy; };
        close.Click += delegate { window.Close(); };
        action.Click += async delegate {
            if (complete) { window.Close(); return; }
            if (busy) return;
            string target;
            try {
                target = InstallLocation.ValidateDestination(locationInput.Text, text, existingInstall);
            } catch (Exception ex) {
                locationHint.Foreground = errorBrush;
                locationHint.Text = ex.Message;
                locationHint.Visibility = Visibility.Visible;
                locationInput.Focus();
                return;
            }
            locationInput.Text = target;
            busy = true;
            action.Visibility = close.Visibility = Visibility.Collapsed;
            locationPanel.Visibility = locationHint.Visibility = Visibility.Collapsed;
            detail.Visibility = Visibility.Visible;
            detail.Text = "";
            progress.Value = 0;
            progress.Visibility = Visibility.Visible;
            heading.Text = upgrade ? text.Pick("正在更新 Finput", "Finput を更新しています") : text.Pick("正在安装 Finput", "Finput をインストールしています");
            description.Text = text.Pick("安装或更新输入法注册信息时，请确认 Windows 的管理员提示。", "入力機能の登録や更新時に Windows の管理者権限の確認画面が表示されたら、許可してください。");
            label.Text = text.Pick("安装进度", "インストールの進行状況");
            try {
                await Task.Run(() => InstallEngine.Install(target, (value, message) =>
                    window.Dispatcher.Invoke(new Action(() => { progress.Value = value; detail.Text = message; })), text));
                complete = true;
                Result = 0;
                heading.Text = text.Pick("Finput 已就绪", "Finput の準備ができました");
                description.Text = text.Pick("按 Win + 空格，在简体中文或日语下选择 Finput。", "Win + Space を押し、中国語（簡体字）または日本語の Finput を選択してください。");
                label.Text = text.Pick("输入提示", "入力のヒント");
                detail.Text = text.Pick("轻按 Caps Lock 切换中文和日文，轻按 Shift 切换英文。", "Caps Lock を短く押すと中国語と日本語が切り替わり、Shift を短く押すと英語に切り替わります。");
                action.Content = text.Pick("完成", "完了");
            } catch (Exception ex) {
                Result = 1;
                heading.Text = text.Pick("安装未完成", "インストールが完了しませんでした");
                description.Text = text.Pick("处理以下问题后，可以重新尝试安装。", "以下の問題を解決してから、もう一度インストールをお試しください。");
                label.Text = text.Pick("详细信息", "詳細情報");
                detail.Text = ex.Message;
                detail.Visibility = Visibility.Visible;
                locationPanel.Visibility = Visibility.Visible;
                updateRelocationHint();
                action.Content = text.Pick("重试", "再試行");
                close.Visibility = Visibility.Visible;
            } finally {
                busy = false;
                progress.Visibility = Visibility.Collapsed;
                action.Visibility = Visibility.Visible;
                action.Focus();
            }
        };
    }
}
