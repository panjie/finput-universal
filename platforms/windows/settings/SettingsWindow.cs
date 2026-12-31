using System;
using System.Collections.Generic;
using System.Collections.ObjectModel;
using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Documents;
using System.Windows.Interop;
using System.Windows.Input;
using System.Windows.Markup;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Shell;
using System.Windows.Threading;
using Microsoft.Win32;

namespace Finput
{
    internal sealed class SettingsWindow
    {
        internal readonly Window Window;
        readonly string directory;
        readonly Preferences initialSettings;
        ComboBox font, fontSize;
        ComboBox immersiveFont, immersiveFontSize;
        const string MediumCandidateFont = "Noto Sans SC Medium";
        ListBox language, count, lines, theme, colorScheme;
        ListBox effects;
        string activeEffect;
        bool effectChanged;
        readonly Random picker = new Random();
        readonly DispatcherTimer hourlyTimer = new DispatcherTimer { Interval = TimeSpan.FromSeconds(1) };
        int colorSeed, effectSeed, currentHour;
        string activeColor;
        DispatcherTimer animationTimer;
        bool windowActive = true;
        bool HasNativeSurface { get { return nativeRenderer != null && nativeRenderer.HasSurface; } }
        bool HasNativeOverlay
        {
            get
            {
                return nativeRenderer != null && (
                    nativeRenderer.HasOverlay("window") ||
                    nativeRenderer.HasOverlay("foreground") ||
                    nativeRenderer.HasOverlay("background") ||
                    nativeRenderer.HasOverlay("ambient") ||
                    (nativeRenderer.HasOverlay("overhang") && nativeRenderer.OverhangHeight > 0.1f));
            }
        }
        bool HasOverlay { get { return HasNativeOverlay; } }
        NativeThemeRenderer nativeRenderer;
        NativeSurfaceBrush nativeWindowSurface, nativeCandidateSurface;
        readonly List<NativeOverlayElement> nativeOverlays = new List<NativeOverlayElement>();
        readonly List<NativeOverlayElement> previewNativeOverlays = new List<NativeOverlayElement>();
        readonly Stopwatch animationClock = new Stopwatch();
        static string[] cachedSystemFonts;
        static string[] GetSystemFonts()
        {
            if (cachedSystemFonts != null) return cachedSystemFonts;
            var list = new List<string>();
            using (var installed = new System.Drawing.Text.InstalledFontCollection())
                foreach (var family in installed.Families)
                    using (family) list.Add(family.GetName(1033));
            cachedSystemFonts = list.ToArray();
            return cachedSystemFonts;
        }
        UIElement previewFrame;
        int hiddenCandidateTick;
        int hoveredCaptionButton;
        readonly TextBlock status;
        readonly Dictionary<string, StackPanel> sections = new Dictionary<string, StackPanel>();
        readonly ObservableCollection<AppInputRule> appInputRules = new ObservableCollection<AppInputRule>();
        readonly ObservableCollection<VoiceModelItem> voiceModels = new ObservableCollection<VoiceModelItem>();
        bool saving, importing, allowClose, dark, voiceDownloading, voiceImporting;
        readonly HashSet<string> assembledWords = new HashSet<string>(StringComparer.Ordinal);
        readonly HashSet<string> assembledOnly = new HashSet<string>(StringComparer.Ordinal);
        bool pagedWordManagement;
        bool colorEdited;
        ThemePlugin CurrentPlugin { get { return themeCatalog.FindTheme(activeColor); } }
        int CurrentVariant
        {
            get
            {
                Dictionary<string, string> saved;
                themeOptions.TryGetValue(activeColor, out saved);
                return CurrentPlugin == null ? 0 : CurrentPlugin.Selection("variant", saved);
            }
        }
        DateTime settingsStamp;
        CancellationTokenSource voiceDownloadCts;
        CancellationTokenSource updateCheckCts;
        UpdateCheckResult latestUpdateCheck;
        string voiceBusyModelId;
        ThemeCatalog themeCatalog;
        Dictionary<string, Dictionary<string, string>> themeOptions =
            new Dictionary<string, Dictionary<string, string>>(StringComparer.OrdinalIgnoreCase);
        FileSystemWatcher themeWatcher;
        DispatcherTimer themeReloadTimer;
        string lastPluginRuntimeError = "";
        bool rebuildingPluginChoices;
        sealed class AppInputRule
        {
            public string Name { get; private set; }
            public string Mode { get; set; }
            internal AppInputRule(string name, string mode) { Name = name; Mode = mode; }
        }
        sealed class VoiceModelItem : INotifyPropertyChanged
        {
            public event PropertyChangedEventHandler PropertyChanged;
            public VoiceModelInfo Info { get; private set; }
            public string Id { get { return Info.Id; } }
            public string Name { get { return Info.Name; } }
            public string SpecTag { get { return Info.SpecTag; } }
            public Visibility DividerVisibility { get; private set; }
            public bool IsInstalled { get; private set; }
            public bool IsActive { get; private set; }
            public bool HasLegacy { get; private set; }
            public bool CanSelect { get; private set; }
            public bool ActionsEnabled { get; private set; }
            public string Summary { get; private set; }
            public string StatusBadgeText { get; private set; }
            public Visibility StatusBadgeVisibility { get; private set; }
            public Visibility StatusDotVisibility { get; private set; }
            public Visibility ActiveDotVisibility { get; private set; }
            public Visibility SelectVisibility { get; private set; }
            public Visibility DownloadVisibility { get; private set; }
            public Visibility CancelVisibility { get; private set; }
            public Visibility RedownloadVisibility { get; private set; }
            public Visibility DeleteVisibility { get; private set; }
            public Visibility ProgressVisibility { get; private set; }
            public bool ProgressIndeterminate { get; private set; }
            public double ProgressValue { get; private set; }
            public string ProgressText { get; private set; }

            internal VoiceModelItem(VoiceModelInfo info, int index)
            {
                Info = info;
                DividerVisibility = index > 0 ? Visibility.Visible : Visibility.Collapsed;
                Summary = "";
                StatusBadgeText = "";
                ProgressText = "";
                StatusBadgeVisibility = Visibility.Collapsed;
                StatusDotVisibility = Visibility.Collapsed;
                ActiveDotVisibility = Visibility.Collapsed;
                SelectVisibility = Visibility.Collapsed;
                DownloadVisibility = Visibility.Visible;
                CancelVisibility = Visibility.Collapsed;
                RedownloadVisibility = Visibility.Collapsed;
                DeleteVisibility = Visibility.Collapsed;
                ProgressVisibility = Visibility.Collapsed;
                ActionsEnabled = true;
            }

            internal void UpdateState(VoiceModelStatus status, bool hasLegacy, bool anyBusy,
                bool isDownloadingThis, bool isImportingThis, int installedCount,
                string summary, string badgeText)
            {
                bool isBusyThis = isDownloadingThis || isImportingThis;
                IsInstalled = status.Installed;
                IsActive = status.Installed && status.Active;
                HasLegacy = !status.Installed && hasLegacy;
                CanSelect = IsInstalled && !IsActive && !anyBusy;
                ActionsEnabled = !anyBusy;
                Summary = summary;
                StatusBadgeText = badgeText;
                StatusBadgeVisibility = String.IsNullOrEmpty(badgeText) ? Visibility.Collapsed : Visibility.Visible;
                StatusDotVisibility = IsActive ? Visibility.Visible : Visibility.Collapsed;
                ActiveDotVisibility = IsActive ? Visibility.Visible : Visibility.Collapsed;
                SelectVisibility = IsInstalled && !IsActive && !isBusyThis ? Visibility.Visible : Visibility.Collapsed;
                DownloadVisibility = !IsInstalled && !isBusyThis ? Visibility.Visible : Visibility.Collapsed;
                CancelVisibility = isDownloadingThis ? Visibility.Visible : Visibility.Collapsed;
                RedownloadVisibility = IsInstalled && !isBusyThis ? Visibility.Visible : Visibility.Collapsed;
                DeleteVisibility = (IsInstalled || HasLegacy) && !isBusyThis ? Visibility.Visible : Visibility.Collapsed;
                ProgressVisibility = isBusyThis ? Visibility.Visible : Visibility.Collapsed;
                if (!isBusyThis)
                {
                    ProgressIndeterminate = false;
                    ProgressValue = 0;
                    ProgressText = "";
                }
                NotifyAll();
            }

            internal void UpdateProgress(bool indeterminate, double value, string text)
            {
                ProgressVisibility = Visibility.Visible;
                ProgressIndeterminate = indeterminate;
                ProgressValue = value;
                ProgressText = text ?? "";
                Notify("ProgressVisibility");
                Notify("ProgressIndeterminate");
                Notify("ProgressValue");
                Notify("ProgressText");
            }

            void Notify(string property)
            {
                var handler = PropertyChanged;
                if (handler != null) handler(this, new PropertyChangedEventArgs(property));
            }

            void NotifyAll()
            {
                Notify("");
            }
        }
        static readonly string[,] Strings = {
            { "Paging", "候选翻页", "候補のページ送り" },
            { "InputMode", "输入模式", "入力モード" },
            { "PrevPage", "候选上一页", "候補の前のページ" },
            { "NextPage", "候选下一页", "候補の次のページ" },
            { "Words", "自定义词", "単語登録" },
            { "WordsDescription", "添加常用词、人名或专有名词，输入读音时即可选用。", "よく使う言葉や人名、固有名詞を登録し、読みから変換できます。" },
            { "WordHint", "每行填写语言、读音和词，用空格分隔。例如 zh xinghe 星河 或 ja hoshizora 星空。", "1行に言語・読み（ローマ字）・単語をスペース区切りで入力します。例：ja hoshizora 星空" },
            { "AssembledUnavailable", "未能读取输入时自造的词。仍可编辑手动注册的词；重新打开设置可重试。", "入力中に作成した単語を読み込めませんでした。手動で登録した単語は編集できます。再度設定を開くと読み込み直します。" },
            { "InvalidWords", "请检查自定义词的格式：每行依次填写语言、读音和词。", "単語の書式を確認してください。1行に言語・読み・単語を順に入力します。" },
            { "ImportWords", "从文件导入…", "ファイルから読み込む…" },
            { "WordFileFilter", "文本文件 (*.txt, *.tsv)|*.txt;*.tsv|所有文件 (*.*)|*.*", "テキストファイル (*.txt, *.tsv)|*.txt;*.tsv|すべてのファイル (*.*)|*.*" },
            { "WordImportHint", "输入时自造的词也在这里。可直接增删、修改每一行，或导入同格式的 UTF-8 文件。关闭设置时保存。", "入力中に作成した単語もここに表示されます。行を追加・編集・削除するか、同じ形式の UTF-8 ファイルを読み込んでください。設定を閉じると保存されます。" },
            { "WordsImported", "已添加 {0} 条词，重复词已跳过。", "{0} 件の単語を追加しました。重複する単語は追加されません。" },
            { "NoNewWords", "文件中没有可添加的新词。", "追加できる新しい単語はありません。" },
            { "InvalidWordFileLine", "第 {0} 行格式不正确，未导入任何词。", "{0} 行目の書式が正しくないため、単語は追加されませんでした。" },
            { "InvalidWordFileEncoding", "文件不是有效的 UTF-8 文本，未导入任何词。", "有効な UTF-8 テキストではないため、単語は追加されませんでした。" },
            { "WordFileUnreadable", "无法读取文件，未导入任何词。", "ファイルを読み込めなかったため、単語は追加されませんでした。" },
            { "WordFileTooLarge", "文件过大或自定义词总数超过 10000 条上限，未导入任何词。", "ファイルが大きすぎるか、単語の総数が上限（10000 件）を超えるため、単語は追加されませんでした。" },
            { "InvalidPageKeys", "请为上页和下页指定有效且不同的键。", "前後のページには有効な別々のキーを指定してください。" },
            { "Appearance", "外观与语言", "外観と表示言語" },
            { "AppearanceDescription", "明暗模式、主题和特效同时应用于设置窗口和候选窗。每次只能开启一种特效。", "外観モード・テーマ・エフェクトは設定画面と候補ウィンドウの両方に適用されます。エフェクトは一度に一つだけ選べます。" },
            { "SeasonEffect", "四季特效", "四季のエフェクト" },
            { "NoneEffect", "无效果", "なし" },
            { "RandomColor", "随机主题", "ランダムテーマ" },
            { "RandomColorHint", "每个整点随机更换内置主题，点击可立即切换。", "毎正時に標準テーマがランダムに変わります。クリックすると今すぐ変更できます。" },
            { "RandomEffect", "随机效果", "ランダム" },
            { "RandomEffectHint", "每个整点更换四季特效，点击可立即切换。", "毎正時に四季の演出が変わります。クリックすると今すぐ変更できます。" },
            { "Input", "输入与切换", "入力と切り替え" },
            { "InputDescription", "设置默认输入语言、切换快捷键和各应用的默认输入模式。", "既定の入力言語、入力の切り替えキー、アプリごとの既定入力モードを設定します。" },
            { "Fuzzy", "模糊音", "あいまい変換" },
            { "FuzzyDescription", "分别选择中文拼音和日语读音的匹配规则。", "中国語のピンインと日本語の読みについて、あいまい変換のルールを選びます。" },
            { "FuzzyChinese", "中文", "中国語" },
            { "FuzzyJapanese", "日语", "日本語" },
            { "Categories", "设置分类", "設定カテゴリー" },
            { "Discard", "放弃更改并关闭", "変更を破棄して閉じる" },
            { "Preview", "候选窗预览", "候補ウィンドウのプレビュー" },
            { "Candidates", "候选与变换", "候補と変換" },
            { "CandidatesDescription", "选择显示哪些候选、如何排序，以及转换和翻页的方式。", "表示する候補やその順序、変換方法、ページ送りのキーを設定します。" },
            { "CandidateContent", "候选内容", "表示する候補" },
            { "CandidateRanking", "排序与学习", "並び順と学習" },
            { "CandidateWindow", "候选窗", "候補ウィンドウ" },
            { "CandidateWindowDescription", "调整中日文候选窗的字体、字号和排版，下方可实时预览。", "中国語・日本語の候補ウィンドウのフォント、文字サイズ、配置をプレビューで確認しながら調整できます。" },
            { "CandidateLayout", "字体与排版", "フォントと配置" },
            { "Font", "候选窗字体", "候補のフォント" },
            { "CandidateFontSize", "候选窗字号（pt）", "候補の文字サイズ（pt）" },
            { "Count", "每页候选数", "1ページの候補数" },
            { "CountRows", "每行候选数", "1行あたりの候補数" },
            { "CountColumns", "每列候选数", "1列あたりの候補数" },
            { "LinesRows", "每页行数", "1ページの行数" },
            { "LinesColumns", "每页列数", "1ページの列数" },
            { "Emoji", "显示 Emoji 候选", "絵文字を候補に表示" },
            { "Association", "显示联想候选", "連想候補を表示" },
            { "AssociationHint", "输入「今天」「明天」「时间」「一」「三角」等词时联想日期、时间、带圈数字与中文常用符号。", "「今日」「明日」「今」から日付・時刻、「一」などから丸数字（①など）、中国語では「三角」などから記号を連想します。" },
            { "NumericAssociation", "数字联想", "数字の連想候補" },
            { "NumericAssociationHint", "数字暂不上屏；输入 12/1 等可选计算结果和日期。", "数字はすぐに確定せず、12/1 などから計算結果や日付を選べます。" },
            { "PersonalLearning", "个性化学习", "個人学習" },
            { "PersonalLearningHint", "在本机记住选词、造词和符号偏好。关闭后保留已有记录。", "単語や記号の選択、組み合わせた語をこの端末で学習します。オフにしても学習履歴は残ります。" },
            { "CandidateRerank", "候选智能排序", "候補のスマート並び替え" },
            { "CandidateRerankHint",
                "结合正在输入的整句和已上屏文字，优先显示符合文意的中日文候选。仅当智能排序改变首选时，才给新首选加上闪电标记（⚡）。",
                "入力中の文や確定済みの文字をもとに、文脈に合う中国語・日本語の候補を優先します。並び替えで第1候補が変わった場合に限り、新しい第1候補に稲妻マーク（⚡）を付けます。" },
            { "HorizontalName", "横向排列候选词", "候補を横に並べる" },
            { "DefaultInputLanguage", "默认输入语言", "既定の入力言語" },
            { "Switch", "中日切换键", "中日切り替えキー" },
            { "English", "临时英文", "一時的な英数入力" },
            { "EnglishHint", "轻按 Shift 进入英文，再轻按 Shift 或切换键返回。", "Shift を押すと英数入力になり、Shift または切り替えキーで元に戻ります。" },
            { "AppInputModes", "应用默认输入模式", "アプリ別の既定入力モード" },
            { "AppInputHint", "应用获得焦点时使用这里的输入模式，仍可用快捷键临时切换。", "アプリにフォーカスが移ると指定の入力モードになります。キー操作で一時的に切り替えられます。" },
            { "AppExecutable", "程序文件名（如 notepad.exe）", "実行ファイル名（例：notepad.exe）" },
            { "AppInputBrowse", "浏览…", "参照…" },
            { "AppInputAdd", "添加", "追加" },
            { "AppInputRemove", "删除", "削除" },
            { "AppInputChinese", "中文", "中国語" },
            { "AppInputJapanese", "日文", "日本語" },
            { "AppInputEnglish", "英文", "英数" },
            { "AppInputInvalid", "请输入以 .exe 结尾的程序文件名。", "拡張子が .exe の実行ファイル名を入力してください。" },
            { "AppInputDuplicate", "此程序已有规则，可在列表中修改。", "このアプリは登録済みです。一覧で変更できます。" },
            { "AppInputLimit", "最多可添加 64 条应用规则。", "アプリの設定は 64 件まで追加できます。" },
            { "ChineseConversion", "中文变换", "中国語変換" },
            { "Conversion", "日文变换", "日本語変換" },
            { "JapaneseDirectSelect", "空格上屏与数字选词", "スペース確定・数字選択" },
            { "JapaneseDirectSelectHint", "与中文输入一致：按空格直接确认当前候选，按数字键直接选词；空闲时按数字键直接输入数字。", "中国語入力と同じ操作にします。スペースで選択中の候補を確定し、数字キーで候補を直接選べます。未入力時の数字キーはそのまま数字を入力します。" },
            { "VvRawMode", "按 vv 进入行内非转换", "vv で無変換入力" },
            { "VvRawModeHint", "中日文输入时，按 vv 原样输入字母、数字和符号，再按 vv 或 Tab 恢复转换。", "中国語・日本語の入力中に vv を押すと、英数字や記号をそのまま入力できます。もう一度 vv または Tab を押すと変換に戻ります。" },
            { "ContinuousPunctuation", "含标点连续转换", "句読点を含めてまとめて変換" },
            { "ContinuousPunctuationHint", "适用于中文和日文。输入标点时不提前上屏，可以输完整段后再确认。", "中国語と日本語に適用します。句読点を入力しても確定せず、続けて入力してからまとめて確定できます。" },
            { "DirectSymbols", "直接输入首选符号", "記号の第1候補を直接入力" },
            { "ChineseDirectSymbols", "中文直接输入首选符号", "中国語で記号の第1候補を直接入力" },
            { "JapaneseDirectSymbols", "日文直接输入首选符号", "日本語で記号の第1候補を直接入力" },
            { "DirectSymbolsHint", "按符号键时直接上屏首选符号，不弹出符号候选窗。", "記号キーを押すと、候補を表示せずに第1候補を確定します。" },
            { "AutoPairSymbols", "自动补全成对符号", "括弧・引用符を自動で閉じる" },
            { "AutoPairSymbolsHint", "自动补全配对符号，并将光标放在中间。终端应用（如 Windows Terminal）中自动关闭，避免光标无法居中。", "閉じ記号を自動で補い、カーソルを間に置きます。ターミナルアプリ（Windows Terminal など）ではカーソルを戻せないため無効になります。" },
            { "CommonConversion", "通用转换", "共通の変換設定" },
            { "Space", "空格", "スペース" },
            { "Cycle", "变换与轮选", "変換・次の候補" },
            { "Commit", "确认上屏", "確定" },
            { "DigitSelect", "数字选词", "数字で選択" },
            { "Retroflex", "平翘舌", "そり舌音の区別" },
            { "NL", "鼻边音", "n と l の区別" },
            { "Nasal", "前后鼻音", "鼻音語尾の区別" },
            { "JapaneseFuzzyVoicing", "清音／浊音", "清音と濁音" },
            { "JapaneseFuzzyLongVowel", "短音／长音", "短音と長音" },
            { "JapaneseFuzzyGeminate", "有无促音", "促音の有無" },
            { "JapaneseFuzzyYoon", "拗音与两拍", "拗音と直音二拍" },
            { "Language", "界面语言", "表示言語" },
            { "Title", "Finput · 设置", "Finput · 設定" },
            { "Theme", "明暗模式", "外観モード" },
            { "ColorScheme", "主题", "テーマ" },
            { "ThemePlugins", "主题插件", "テーマプラグイン" },
            { "ImportTheme", "导入", "インポート" },
            { "ImportThemeHint", "导入 .finput-theme 文件", ".finput-theme ファイルをインポート" },
            { "OpenThemesFolder", "打开插件目录", "テーマフォルダを開く" },
            { "NoUserPlugins", "拖放 .finput-theme 到此处安装", ".finput-theme をドロップして追加" },
            { "ThemePluginOptions", "主题选项", "テーマオプション" },
            { "ThemeExport", "导出", "書き出し" },
            { "ThemeRemove", "删除", "削除" },
            { "ThemeKindTheme", "主题", "テーマ" },
            { "ThemeKindEffect", "特效", "エフェクト" },
            { "ThemeExported", "已导出主题包：", "テーマパッケージを書き出しました：" },
            { "ThemeInstallFailed", "导入主题插件失败：", "テーマプラグインの読み込みに失敗しました：" },
            { "Green", "绿色", "緑" },
            { "Indigo", "靛蓝", "藍" },
            { "Wisteria", "藤紫", "藤" },
            { "Sakura", "樱粉", "桜" },
            { "Amber", "琥珀", "琥珀" },
            { "Ink", "墨色", "墨" },
            { "System", "跟随系统", "システムに従う" },
            { "Light", "浅色", "ライト" },
            { "Dark", "深色", "ダーク" },
            { "Missing", "请先安装 Finput。", "先に Finputをインストールしてください。" },
            { "Saving", "正在保存设置…", "設定を保存しています…" },
            { "Working", "正在准备词库并部署，首次使用可能需要几分钟…", "辞書と設定を準備しています。初回は数分かかる場合があります…" },
            { "IndexIncomplete", "Finput 索引文件不完整。", "Finput のインデックスファイルが不完全です。" },
            { "DeploymentBusy", "请先确认或取消其他应用中尚未上屏的文字，再保存设置。", "他のアプリの未確定文字を確定または取り消してから、設定を保存してください。" },
            { "Failed", "未能保存并应用设置", "設定を保存・適用できませんでした" },
            { "Voice", "语音输入", "音声入力" },
            { "VoiceDescription", "本地离线语音识别，无需联网。可按设备性能选用模型，按住说话或快捷键开关。", "ローカル処理のオフライン音声入力。端末性能に合わせてモデルを選び、長押しまたはショートカットで入力できます。" },
            { "VoiceModel", "离线语音模型", "オフライン音声モデル" },
            { "VoiceTrigger", "触发与语言", "操作と認識言語" },
            { "VoiceOverlay", "悬浮窗与内存", "オーバーレイとメモリ" },
            { "VoiceEnabled", "启用本地语音输入", "オフライン音声入力を有効にする" },
            { "VoiceEnabledHint", "开启后可在任意应用中按快捷键说话，识别结果在本地直接上屏。", "オンにすると任意のアプリで音声入力でき、認識結果はローカル処理でそのまま確定されます。" },
            { "VoiceHoldKey", "按住说话键", "長押しで録音するキー" },
            { "VoiceHoldKeyHint", "按住说话，松开结束听写。", "押している間録音し、離すと音声入力を終了します。" },
            { "VoiceToggleKey", "开关听写快捷键", "連続入力の切り替えキー" },
            { "VoiceToggleKeyHint", "按一次开始连续听写，再按一次结束。按 Esc 可取消。", "1回押すと音声入力を開始し、もう1回で終了します。Esc で取り消せます。" },
            { "VoiceOutputMode", "上屏方式", "入力方式" },
            { "VoiceLive", "实时上屏", "リアルタイム入力" },
            { "VoiceSegment", "分段上屏", "区切りごとに入力" },
            { "VoiceFinal", "结束后一次性上屏", "終了時にまとめて入力" },
            { "VoiceLanguage", "识别语言", "認識言語" },
            { "VoiceLangAuto", "自动识别（中/日/英混说）", "自動判定（日・中・英混在）" },
            { "VoiceLangFollow", "跟随 Finput 当前语言", "Finput の現在の言語に合わせる" },
            { "VoiceLangZh", "仅中文", "中国語のみ" },
            { "VoiceLangJa", "仅日语", "日本語のみ" },
            { "VoiceLangEn", "仅英文", "英語のみ" },
            { "VoicePosition", "悬浮窗位置", "オーバーレイ位置" },
            { "VoicePosBottom", "屏幕底部居中", "画面下部に中央表示" },
            { "VoicePosTop", "屏幕顶部居中", "画面上部に中央表示" },
            { "VoicePreview", "上屏后短暂显示识别结果", "確定後に認識結果を一時表示" },
            { "VoiceSoundCue", "可以说话时播放提示音", "録音開始時に効果音を鳴らす" },
            { "VoicePostProcess", "智能整理听写文本", "音声入力テキストを整える" },
            { "VoicePostProcessHint", "自动去除口语填充词、规范中文日期与百分比，并结合自定义词与 IT 词库纠正同音错别字。", "「えーと」「あのー」等のフィラー除去、中国語の日付・割合表記の正規化、辞書による同音異義語補正を行います。" },
            { "VoiceCommands", "语音微指令", "音声コマンド" },
            { "VoiceCommandsHint", "单独说出「换行」「撤回上一句」「清空本次」（日文「改行」「取り消し」「やり直し」）可执行对应编辑操作。", "単独で「改行」「取り消し」「やり直し」（中国語「换行」「撤回上一句」「清空本次」）と話すと編集操作を実行します。" },
            { "VoiceIdleUnload", "空闲后自动释放模型内存", "待機時のモデル自動解放" },
            { "VoiceIdle5", "5 分钟", "5 分" },
            { "VoiceIdle10", "10 分钟", "10 分" },
            { "VoiceIdle30", "30 分钟", "30 分" },
            { "VoiceIdleNever", "不自动释放", "解放しない" },
            { "VoiceStatusReady", "离线模型已就绪（SenseVoice-Small int8 + Silero VAD，约 {0} MB）", "オフラインモデル準備完了（SenseVoice-Small int8 + Silero VAD、約 {0} MB）" },
            { "VoiceStatusMissing", "尚未安装离线语音模型（约需下载 164 MB，完全在本地 CPU 运行）", "オフライン音声モデルが未インストールです（約 164 MB、ローカル CPU で動作します）" },
            { "VoiceStatusLegacy", "请下载更新，校验通过的旧模型将自动复用。", "更新してください。検証済みの旧モデルは再利用されます。" },
            { "VoiceChooseImport", "选择要导入的模型", "読み込むモデルを選択" },
            { "VoiceSwitchFailed", "模型切换失败，请检查文件是否被占用。", "モデルの切り替えに失敗しました。ファイルの使用状況を確認してください。" },
            { "VoiceBadgeReady", "已就绪", "準備完了" },
            { "VoiceBadgeActive", "使用中", "使用中" },
            { "VoiceBadgeInstalled", "已安装", "導入済み" },
            { "VoiceBadgeLegacy", "需更新", "要更新" },
            { "VoiceTierLight", "纯 CPU 轻量", "CPU 軽量" },
            { "VoiceTierAccurate", "高精度多语", "高精度・多言語" },
            { "VoiceLangsSenseVoice", "中 / 日 / 英 / 粤 / 韩", "日・中・英・韓・広東語" },
            { "VoiceLangsQwen3Asr", "中 / 日 / 英 / 多方言 · 支持热词", "日・中・英・多言語・ホットワード" },
            { "VoiceModelSummaryInstalled", "{0} · {1} · 约 {2} MB", "{0} · {1} · 約 {2} MB" },
            { "VoiceModelSummaryMissing", "{0} · {1} · 下载约 {2} MB", "{0} · {1} · 約 {2} MB" },
            { "VoiceDownload", "一键下载离线模型", "モデルをダウンロード" },
            { "VoiceDownloadShort", "下载", "ダウンロード" },
            { "VoiceRedownload", "重新下载模型", "モデルを再ダウンロード" },
            { "VoiceCancel", "取消下载", "ダウンロード中止" },
            { "VoiceCancelShort", "取消", "中止" },
            { "VoiceSelectModel", "切换使用此模型", "このモデルを使用" },
            { "VoiceSelectShort", "选用", "使用" },
            { "VoiceImport", "本地导入…", "ローカルから読み込む…" },
            { "VoiceImportHint", "从本地目录导入模型与运行库文件", "ローカルフォルダーからモデルとランタイムを読み込みます" },
            { "VoiceDelete", "删除模型", "モデルを削除" },
            { "VoiceDeleteShort", "删除", "削除" },
            { "VoiceDownloadingRuntime", "正在下载语音推理运行库（sherpa-onnx）… {0}%", "音声ランタイムをダウンロードしています（sherpa-onnx）… {0}%" },
            { "VoiceDownloadingModel", "正在下载 {0} 模型… {1}%", "{0} モデルをダウンロードしています… {1}%" },
            { "VoiceDownloadingVad", "正在下载 Silero VAD 模型… {0}%", "Silero VAD モデルをダウンロードしています… {0}%" },
            { "VoiceExtracting", "正在解压并安装离线语音模型…", "音声モデルを展開してインストールしています…" },
            { "VoiceDownloadDone", "离线语音模型安装完成，已自动开启语音输入。", "オフライン音声モデルのインストールが完了し、音声入力を有効にしました。" },
            { "VoiceDownloadFailed", "下载或安装失败：{0}", "ダウンロードまたはインストールに失敗しました：{0}" },
            { "VoiceDownloadCancelled", "已取消下载。", "ダウンロードを中止しました。" },
            { "VoiceImportDone", "已成功导入本地语音模型，已自动开启语音输入。", "ローカルの音声モデルを読み込み、音声入力を有効にしました。" },
            { "VoiceImportFailed", "导入失败，请确认目录内包含完整的模型与运行库文件：{0}", "読み込みに失敗しました。必要なモデルとランタイムファイルを確認してください：{0}" },
            { "VoiceDeleteDone", "已删除离线语音模型。", "オフライン音声モデルを削除しました。" },
            { "VoiceDeletePending", "模型已停用，文件将在解除占用后清理。", "モデルを無効にしました。使用中のファイルは解放後に削除されます。" },
            { "VoiceDeleteFailed", "无法删除正在使用中的模型文件，请先关闭语音输入或稍后重试。", "使用中のモデルを削除できませんでした。音声入力をオフにしてから再試行してください。" },
            { "Immersive", "沉浸编辑", "没入編集" },
            { "ImmersiveDescription", "在输入时按住 Caps Lock 超过 1 秒，进入全屏深色 A4 信纸写作，享受安静专注的写信体验。", "入力中に Caps Lock を 1 秒以上長押しすると、全画面のダーク A4 便箋モードに入り、静かに集中して文章を書けます。" },
            { "ImmersiveTrigger", "触发与快捷操作", "起動とショートカット" },
            { "ImmersiveEnabled", "启用沉浸式编辑模式", "没入編集モードを有効にする" },
            { "ImmersiveEnabledHint", "长按 Caps Lock ≥ 1 秒进入全屏 A4 信纸；轻按仍保持中日文切换。", "Caps Lock を 1 秒以上長押しで全画面の A4 便箋を開きます。短押しはそのまま言語切り替えに使えます。" },
            { "ImmersiveHotkeyNote", "当前中日切换键为 {0}，Caps Lock 已归还系统，长按触发暂不生效。", "現在の切り替えキーは {0} のため、Caps Lock はシステムに戻されており長押し起動は無効です。" },
            { "ImmersiveKeyCommit", "完成并自动回填到原输入框", "完了して元の入力欄へ自動挿入" },
            { "ImmersiveKeyCancel", "放弃退出", "破棄して閉じる" },
            { "ImmersiveTypography", "信纸字体与字号", "便箋のフォントとサイズ" },
            { "ImmersiveFont", "信纸字体", "便箋のフォント" },
            { "ImmersiveFontSize", "信纸字号（pt）", "便箋の文字サイズ（pt）" },
            { "ImmersivePreview", "信纸预览", "便箋のプレビュー" },
            { "ImmersiveTry", "立即体验", "今すぐ試す" },
            { "ImmersiveStamp", "信 笺", "便 箋" },
            { "ImmersivePreviewSample", "见字如晤：\n夜色沉静，展开一方深色信纸，落笔从容，心无旁骛。", "拝啓\n静かな夜、深い色合いの便箋を広げて、落ち着いて言葉を綴ります。" },
            { "CheckForUpdates", "检查更新", "アップデートを確認" },
            { "UpdateAvailableShort", "有新版本", "更新あり" },
            { "UpdateAvailableTooltip", "发现新版本 v{0}，点击查看并更新", "新しいバージョン v{0} があります（クリックして更新）" },
            { "UpdatedNotice", "已更新至 v{0}", "v{0} に更新しました" },
        };
        static readonly string[] BrushKeys = Preferences.BrushKeys;
        static readonly string[] Samples = {
            "紙", "神", "髪", "加味", "上", "かみ", "カミ", "噛み", "香美",
            "下", "紙面", "神話", "髪型", "加盟", "上紙", "噛む", "香り", "加味料",
            "紙袋", "神前", "髪留め", "上噛み", "香美町", "紙粘土", "神楽", "上加味", "上香美"
        };

        T Find<T>(string name) where T : FrameworkElement { return (T)Window.FindName(name); }
        string Label(string name) { return (string)Window.Resources["Ui" + name]; }
        bool Checked(string name) { return Find<CheckBox>(name).IsChecked == true; }
        [DllImport("kernel32.dll")]
        static extern ushort GetUserDefaultUILanguage();
        [DllImport("dwmapi.dll")]
        static extern int DwmSetWindowAttribute(IntPtr hwnd, int attribute, ref int value, int size);

        [StructLayout(LayoutKind.Sequential)]
        struct CaptionBounds { public int Left, Top, Right, Bottom; }

        [StructLayout(LayoutKind.Sequential)]
        struct MouseTracking { public int Size, Flags; public IntPtr Window; public int HoverTime; }

        [DllImport("dwmapi.dll")]
        static extern int DwmGetWindowAttribute(IntPtr hwnd, int attribute, out CaptionBounds bounds, int size);

        [DllImport("user32.dll")]
        static extern bool GetWindowRect(IntPtr hwnd, out CaptionBounds bounds);

        [DllImport("user32.dll")]
        static extern bool TrackMouseEvent(ref MouseTracking tracking);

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

        static string PickFolder(Window owner, string title, string initialDirectory)
        {
            const uint FosPickFolders = 0x00000020u;
            const uint FosForceFileSystem = 0x00000040u;
            const uint FosPathMustExist = 0x00000800u;
            const uint SigdnFileSysPath = 0x80058000u;
            const int ErrorCancelled = unchecked((int)0x800704C7);

            IFileDialog dialog = null;
            IShellItem initialItem = null;
            IShellItem resultItem = null;
            try
            {
                dialog = (IFileDialog)new FileOpenDialogClass();
                uint options;
                dialog.GetOptions(out options);
                dialog.SetOptions(options | FosPickFolders | FosForceFileSystem | FosPathMustExist);
                if (!String.IsNullOrEmpty(title)) dialog.SetTitle(title);
                if (!String.IsNullOrEmpty(initialDirectory) && Directory.Exists(initialDirectory))
                {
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
            }
            finally
            {
                if (resultItem != null) Marshal.ReleaseComObject(resultItem);
                if (initialItem != null) Marshal.ReleaseComObject(initialItem);
                if (dialog != null) Marshal.ReleaseComObject(dialog);
            }
        }
        static string SelectedTag(ListBox box) { return (string)((ListBoxItem)box.SelectedItem).Tag; }
        string SelectedLanguage { get { return language == null ? initialSettings.UiLanguage : SelectedTag(language); } }
        bool JapaneseUI { get { return SelectedLanguage == "ja" ||
            (SelectedLanguage == "System" && (GetUserDefaultUILanguage() & 0x3ff) == 0x11); } }

        string SelectedTheme { get { return theme == null ? initialSettings.Theme : SelectedTag(theme); } }
        int NewSeed(string[] choices, string previous)
        {
            if (choices == null || choices.Length <= 1) return 1;
            int seed;
            do { seed = picker.Next(1, Int32.MaxValue); }
            while (choices[Preferences.HourlyIndex(seed, Preferences.LocalHour, choices.Length)] == previous);
            return seed;
        }

        string[] RandomEffectChoices()
        {
            if (themeCatalog == null) return new string[0];
            return themeCatalog.RandomEffects().Select(e => e.Id).ToArray();
        }

        int CurrentColorSlot()
        {
            return Array.IndexOf(Preferences.ColorSchemes, activeColor);
        }

        int NewColorSeed(int previousSlot)
        {
            int hour = Preferences.LocalHour;
            int seed;
            do { seed = picker.Next(1, Int32.MaxValue); }
            while (Preferences.HourlyIndex(seed, hour, Preferences.ColorSchemes.Length) == previousSlot);
            return seed;
        }

        void RefreshHourly(int hour)
        {
            currentHour = hour;
            if (colorSeed > 0)
                activeColor = Preferences.ColorSchemes[Preferences.HourlyIndex(colorSeed, hour, Preferences.ColorSchemes.Length)];
            if (effectSeed > 0)
            {
                var pool = RandomEffectChoices();
                activeEffect = pool.Length > 0 ? pool[Preferences.HourlyIndex(effectSeed, hour, pool.Length)] : "None";
            }
            hourlyTimer.IsEnabled = colorSeed > 0 || effectSeed > 0 || (CurrentPlugin != null && CurrentPlugin.Options.Count > 0);
            if (effects != null) UpdateEffectLabel();
            UpdateTheme();
        }

        void SelectRandomizable(ListBox box)
        {
            if (rebuildingPluginChoices || box.SelectedItem == null) return;
            string choice = SelectedTag(box);
            if (box == effects) {
                var pool = RandomEffectChoices();
                effectSeed = choice == "Random" && pool.Length > 0 ? NewSeed(pool, activeEffect) : 0;
                if (effectSeed == 0) activeEffect = choice;
                effectChanged = true;
            } else {
                colorSeed = choice == "Random" ? NewColorSeed(CurrentColorSlot()) : 0;
                if (colorSeed == 0) activeColor = choice;
                colorEdited = true;
            }
            RefreshHourly(Preferences.LocalHour);
            RebuildThemeOptionsPanel();
            RebuildUserPluginsList();
            ApplyAppearance();
        }

        void BindRandomChoice(ListBox box)
        {
            KeepSelection(box, () => SelectRandomizable(box));
            foreach (ListBoxItem item in box.Items) {
                item.PreviewMouseLeftButtonDown += (sender, e) => {
                    if (!item.IsSelected) return;
                    SelectRandomizable(box);
                    e.Handled = true;
                };
            }
            box.PreviewKeyDown += (sender, e) => {
                if ((e.Key == Key.Space || e.Key == Key.Enter) && !e.IsRepeat) {
                    SelectRandomizable(box);
                    e.Handled = true;
                }
            };
        }

        void UpdateEffectLabel()
        {
            var colorLabel = Find<TextBlock>("CurrentColor");
            if (colorLabel != null)
            {
                var plugin = CurrentPlugin;
                colorLabel.Text = plugin == null || Preferences.ColorSchemes.Contains(activeColor)
                    ? Label(activeColor) : plugin.GetName(UiLangCode);
                if (plugin != null)
                    foreach (var opt in plugin.Options.Where(o => o.Binding != ""))
                    {
                        var choice = opt.Choices.FirstOrDefault(c => c.Value == GetPluginOptionValue(plugin, opt));
                        if (choice != null)
                        {
                            var name = ThemePlugin.PickLocalized(choice.Label, UiLangCode, choice.Value);
                            if (name != colorLabel.Text) colorLabel.Text += " · " + name;
                        }
                    }
            }
            var effLabel = Find<TextBlock>("CurrentEffect");
            if (effLabel != null)
            {
                var effPlugin = themeCatalog != null ? themeCatalog.FindEffect(activeEffect) : null;
                if (effPlugin != null && activeEffect != "None")
                    effLabel.Text = effPlugin.GetName(UiLangCode);
                else
                    effLabel.SetResourceReference(TextBlock.TextProperty, "UiNoneEffect");
            }
        }

        static void KeepSelection(ListBox box, Action onSelected = null)
        {
            object last = box.SelectedItem;
            box.SelectionChanged += delegate {
                if (box.SelectedItem == null) {
                    if (last != null) box.SelectedItem = last;
                    return;
                }
                last = box.SelectedItem;
                if (onSelected != null) onSelected();
            };
        }

        internal SettingsWindow(string dir, string initialSection = "Input")
            : this(dir, initialSection, null)
        {
        }

        internal SettingsWindow(string dir, string initialSection, string updatedVersion)
        {
            directory = dir;
            settingsStamp = Profile.SettingsStamp(dir);
            // Profile parsing does not require the UI thread. Overlap it with WPF startup.
            var profile = Task.Run(() => LoadOptions(dir));
            Window = (Window)Application.LoadComponent(new Uri("/Finput.Settings;component/Settings.xaml", UriKind.Relative));
            var version = typeof(SettingsWindow).Assembly.GetCustomAttribute<AssemblyInformationalVersionAttribute>();
            Find<TextBlock>("VersionLabel").Text = "v" + version.InformationalVersion;
            if (String.IsNullOrEmpty(UpdateService.EffectiveBaseUrl()))
                Find<Button>("UpdateButton").Visibility = Visibility.Collapsed;
            Find<Button>("UpdateButton").Click += delegate { OpenUpdateDialog(); };
            initialSettings = profile.GetAwaiter().GetResult();
            themeCatalog = ThemeManager.LoadCatalog(dir);
            if (initialSettings.ThemeOptions != null)
            {
                foreach (var kv in initialSettings.ThemeOptions)
                    themeOptions[kv.Key] = new Dictionary<string, string>(kv.Value ?? new Dictionary<string, string>(), StringComparer.OrdinalIgnoreCase);
            }
            colorSeed = initialSettings.ColorSeed;
            effectSeed = initialSettings.EffectSeed;
            activeColor = initialSettings.ColorScheme;
            activeEffect = ThemeManager.ResolveEffectiveEffectId(initialSettings, themeCatalog, Preferences.LocalHour, DateTime.Now);
            status = Find<TextBlock>("Status");
            Window.PreviewMouseDown += OnThemeMouseDown;
            AttachNativeOverlay("PluginWindowOverlayLayer", "window", 0);
            var nav = Find<ListBox>("Navigation");
            sections.Add("Input", Find<StackPanel>("InputPage"));
            InitInput(initialSettings);
            UpdateLanguage();
            hourlyTimer.Tick += delegate {
                if (!saving) RefreshThemePreferences();
                int hour = Preferences.LocalHour;
                if (hour != currentHour) RefreshHourly(hour);
            };
            RefreshHourly(Preferences.LocalHour);
            string startSection = String.IsNullOrEmpty(initialSection) ? "Input" : initialSection;
            nav.SelectedValue = startSection;
            ShowSection(startSection);
            KeepSelection(nav, () => ShowSection(SelectedTag(nav)));
            Window.SourceInitialized += delegate {
                var source = (HwndSource)PresentationSource.FromVisual(Window);
                source.AddHook(OnWindowMessage);
                UpdateCaption(source.Handle);
                QueueCaptionButtonLayout();
            };
            Window.IsVisibleChanged += delegate { UpdateBackgroundMotion(); };
            Window.Activated += delegate { windowActive = true; if (!saving) RefreshThemePreferences(); UpdateBackgroundMotion(); };
            Window.Deactivated += delegate { windowActive = false; UpdateBackgroundMotion(); };
            Window.StateChanged += delegate { UpdateBackgroundMotion(); QueueCaptionButtonLayout(); };
            Window.SizeChanged += delegate { UpdateCaptionButtonLayout(); };
            Window.AllowDrop = true;
            Window.PreviewDragOver += OnWindowDragOver;
            Window.Drop += OnWindowDrop;
            StartThemeWatcher();
            Task.Run(() => UpdateService.CleanupStaleTempUpdates());
            if (!String.IsNullOrWhiteSpace(updatedVersion))
                ShowUpdatedBanner(updatedVersion);
            Window.Loaded += delegate { StartAutoUpdateCheck(); };
            Window.Closed += delegate {
                hourlyTimer.Stop();
                StopBackgroundMotion();
                StopThemeWatcher();
                DisposeNativeRenderer();
                if (updateCheckCts != null) { try { updateCheckCts.Cancel(); updateCheckCts.Dispose(); } catch { } updateCheckCts = null; }
            };
            Find<Button>("Discard").Click += delegate {
                if (voiceDownloading || voiceImporting) return;
                RefreshThemePreferences();
                if (appearanceEdited && !WriteLiveAppearance(initialSettings.Copy())) return;
                allowClose = true;
                Window.Close();
            };
            Window.Closing += OnClosing;
        }

        static Preferences LoadOptions(string dir)
        {
            var options = Profile.Load(dir);
            if (options.UiLanguage != "ja" && options.UiLanguage != "zh") options.UiLanguage = "System";
            if (options.Theme != "Dark" && options.Theme != "Light") options.Theme = "System";
            if (!IsCandidateFontName(options.CandidateFont)) options.CandidateFont = Preferences.DefaultCandidateFont;
            if (!Preferences.Counts.Contains(options.PageSize)) options.PageSize = 5;
            if (!Preferences.LineCounts.Contains(options.CandidateLines)) options.CandidateLines = 1;
            options.PrevPage = options.PrevPage.Trim();
            options.NextPage = options.NextPage.Trim();
            return options;
        }

        void InitAppearance(Preferences options)
        {
            theme = Find<ListBox>("Theme");
            theme.SelectedValuePath = "Tag";
            theme.SelectedValue = options.Theme;
            colorScheme = Find<ListBox>("ColorScheme");
            colorScheme.SelectedValuePath = "Tag";
            effects = Find<ListBox>("SeasonEffect");
            effects.SelectedValuePath = "Tag";
            RebuildPluginSwatches();
            colorScheme.SelectedValue = colorSeed > 0 ? "Random" : activeColor;
            effects.SelectedValue = effectSeed > 0 ? "Random" : activeEffect;
            UpdateEffectLabel();
            BindRandomChoice(effects);
            BindRandomChoice(colorScheme);
            language = Find<ListBox>("UiLanguage");
            language.SelectedValuePath = "Tag";
            language.SelectedValue = options.UiLanguage;
            KeepSelection(language, () => { UpdateLanguage(); RebuildPluginSwatches(); RebuildUserPluginsList(); RebuildThemeOptionsPanel(); ApplyAppearance(); });
            KeepSelection(theme, () => { UpdateTheme(); ApplyAppearance(); });
            var importBtn = Find<Button>("ImportThemeButton");
            if (importBtn != null) importBtn.Click += delegate { ImportThemeFromDialog(); };
            var openDirBtn = Find<Button>("OpenThemesFolderButton");
            if (openDirBtn != null) openDirBtn.Click += delegate { OpenThemesFolder(); };
            var emptyDropBtn = Find<Button>("NoUserPluginsHint");
            if (emptyDropBtn != null) emptyDropBtn.Click += delegate { ImportThemeFromDialog(); };
            RebuildUserPluginsList();
            RebuildThemeOptionsPanel();
            UpdateThemeDiagnostics();
            AttachNativeOverlay("PluginAppearanceOverlayLayer", "foreground", 12, fallbackLayer: "ambient", forceClip: true);
            AttachNativeOverlay("PluginAppearanceOverhangLayer", "overhang", 12, offsetAbove: true);
            UpdateOverlays();
        }

        void InitCandidateWindow(Preferences options)
        {
            font = Find<ComboBox>("CandidateFont");
            var names = new List<string> { Preferences.DefaultCandidateFont, MediumCandidateFont, options.CandidateFont };
            names.AddRange(GetSystemFonts());
            font.ItemsSource = names.Where(IsCandidateFontName).Distinct().OrderBy(s => s).ToArray();
            font.SelectedItem = options.CandidateFont;
            fontSize = Find<ComboBox>("CandidateFontSize");
            fontSize.ItemsSource = Enumerable.Range(Preferences.MinCandidateFontSize,
                Preferences.MaxCandidateFontSize - Preferences.MinCandidateFontSize + 1);
            fontSize.SelectedItem = options.CandidateFontSize;
            count = Find<ListBox>("PageSize");
            count.ItemsSource = Preferences.Counts;
            count.SelectedItem = options.PageSize;
            lines = Find<ListBox>("CandidateLines");
            lines.ItemsSource = Preferences.LineCounts;
            lines.SelectedItem = options.CandidateLines;
            Find<CheckBox>("Horizontal").IsChecked = options.Horizontal;
            Action layoutChanged = () => { Preview(); ApplyAppearance(); };
            font.SelectionChanged += delegate { layoutChanged(); };
            fontSize.SelectionChanged += delegate { layoutChanged(); };
            KeepSelection(count, layoutChanged);
            KeepSelection(lines, layoutChanged);
            Find<CheckBox>("Horizontal").Checked += delegate { layoutChanged(); };
            Find<CheckBox>("Horizontal").Unchecked += delegate { layoutChanged(); };
            previewFrame = Find<Viewbox>("PreviewFrame");
            previewFrame.PreviewMouseDown += OnThemeMouseDown;
            AttachNativeOverlay("PluginPreviewAmbientLayer", "ambient", 14, cardElement: previewFrame as FrameworkElement, trackPreviewRadius: true);
            AttachNativeOverlay("PluginPreviewBackgroundLayer", "background", 14, trackPreviewRadius: true);
            AttachNativeOverlay("PluginPreviewOverlayLayer", "foreground", 14, trackPreviewRadius: true);
            AttachNativeOverlay("PluginPreviewOverhangLayer", "overhang", 14, offsetAbove: true, trackPreviewRadius: true);
            UpdateOverlays();
            Preview();
            UpdatePreviewFrameStyle();
        }

        void InitCandidates(Preferences options)
        {
            foreach (string key in new[] { "PrevPage", "NextPage" })
            {
                var combo = Find<ComboBox>(key);
                combo.ItemsSource = Preferences.PageKeys;
                combo.Text = key == "PrevPage" ? options.PrevPage : options.NextPage;
            }
            Find<CheckBox>("Emoji").IsChecked = options.Emoji;
            WatchAppearance(Find<CheckBox>("Emoji"));
            Find<CheckBox>("Association").IsChecked = options.Association;
            Find<CheckBox>("NumericAssociation").IsChecked = options.NumericAssociation;
            Find<CheckBox>("PersonalLearning").IsChecked = options.PersonalLearning;
            var japaneseDirectSelect = Find<CheckBox>("JapaneseDirectSelect");
            japaneseDirectSelect.IsChecked = options.JapaneseDirectSelect;
            RoutedEventHandler updateJapaneseKeys = delegate { UpdateJapaneseKeycaps(); };
            japaneseDirectSelect.Checked += updateJapaneseKeys;
            japaneseDirectSelect.Unchecked += updateJapaneseKeys;
            UpdateJapaneseKeycaps();
            Find<CheckBox>("VvRawMode").IsChecked = options.VvRawMode;
            Find<CheckBox>("ContinuousPunctuation").IsChecked = options.ContinuousPunctuation;
            Find<CheckBox>("ChineseDirectSymbols").IsChecked = options.ChineseDirectSymbols;
            Find<CheckBox>("JapaneseDirectSymbols").IsChecked = options.JapaneseDirectSymbols;
            Find<CheckBox>("AutoPairSymbols").IsChecked = options.AutoPairSymbols;
            Find<CheckBox>("CandidateRerank").IsChecked = options.CandidateRerank;
        }

        static string[] PresetItemsWithCustom(string[] presets, string current)
        {
            if (String.IsNullOrEmpty(current) || presets.Contains(current))
                return presets;
            return presets.Concat(new[] { current }).ToArray();
        }

        void InitInput(Preferences options)
        {
            var hotkey = Find<ComboBox>("Hotkey");
            string activeHotkey = options.EffectiveSwitchKeyDisplay;
            hotkey.ItemsSource = PresetItemsWithCustom(Preferences.SwitchKeys, activeHotkey);
            hotkey.SelectedItem = activeHotkey;
            hotkey.SelectionChanged += delegate { UpdateImmersiveHotkeyNote(); };
            var defaultLanguage = Find<ListBox>("DefaultInputLanguage");
            defaultLanguage.SelectedValue = options.DefaultInputLanguage;
            KeepSelection(defaultLanguage);
            foreach (var rule in options.AppInputModes)
                appInputRules.Add(new AppInputRule(rule.Key, rule.Value));
            var appList = Find<ItemsControl>("AppInputList");
            appList.ItemsSource = appInputRules;
            var appName = Find<TextBox>("AppInputName");
            appName.TextChanged += delegate { Find<TextBlock>("AppInputError").Visibility = Visibility.Collapsed; };
            appName.KeyDown += (sender, e) => {
                if (e.Key != Key.Enter) return;
                AddAppInputRule(appName.Text);
                e.Handled = true;
            };
            Find<Button>("AddAppInput").Click += delegate { AddAppInputRule(appName.Text); };
            Find<Button>("BrowseAppInput").Click += delegate {
                var dialog = new OpenFileDialog { Filter = Label("AppExecutable") + "|*.exe", CheckFileExists = true };
                if (dialog.ShowDialog(Window) == true) AddAppInputRule(Path.GetFileName(dialog.FileName));
            };
            appList.AddHandler(Button.ClickEvent, new RoutedEventHandler((sender, e) => {
                var remove = e.OriginalSource as Button;
                var rule = remove == null ? null : remove.DataContext as AppInputRule;
                if (rule != null) {
                    appInputRules.Remove(rule);
                    Find<TextBlock>("AppInputError").Visibility = Visibility.Collapsed;
                }
            }));
        }

        async void InitWords(Preferences options)
        {
            var words = Find<TextBox>("CustomWords");
            words.Text = options.CustomWords;
            words.TextChanged += delegate { Find<TextBlock>("WordImportStatus").Text = ""; };
            Find<Button>("ImportWords").Click += async delegate {
                var dialog = new OpenFileDialog {
                    Title = Label("ImportWords"), Filter = Label("WordFileFilter"), CheckFileExists = true
                };
                if (dialog.ShowDialog(Window) == true) await ImportCustomWordsAsync(dialog.FileName);
            };
            var feedback = Find<TextBlock>("WordImportStatus");
            if (!File.Exists(Path.Combine(InstallDirectory, "FinputEngine.exe")) ||
                !File.Exists(Path.Combine(InstallDirectory, "rime.dll"))) {
                feedback.Text = Label("AssembledUnavailable");
                return;
            }
            var import = Find<Button>("ImportWords");
            words.IsReadOnly = true;
            import.IsEnabled = false;
            var rows = new List<string>();
            bool loaded = false;
            try
            {
                await Task.Run(() => WithWordEngine(manage => {
                    bool paged = true;
                    foreach (var lang in new[] { "zh", "ja" }) {
                        string cursor = "";
                        do {
                            string reply;
                            try { reply = manage(lang, paged ? "list\t" + cursor : "list"); }
                            catch (Exception ex) {
                                // Older engines reject paged requests.
                                if (!paged || lang != "zh" || cursor.Length != 0 ||
                                    !(ex.GetBaseException() is COMException)) throw;
                                paged = false;
                                reply = manage(lang, "list");
                            }
                            string[] lines = reply.Split('\n');
                            if (paged) {
                                if (lines[0].Length != 0 && lines[0] == cursor) throw new InvalidDataException();
                                cursor = lines[0];
                            }
                            for (int i = paged ? 1 : 0; i < lines.Length; ++i)
                                if (lines[i].Length != 0) rows.Add(lang + "\t" + lines[i]);
                        } while (cursor.Length != 0);
                    }
                    pagedWordManagement = paged;
                })).ConfigureAwait(false);
                loaded = true;
            } catch (Exception) { /* The registered engine may be missing or from an older installation. */ }
            await Window.Dispatcher.InvokeAsync(() => {
                if (loaded) MergeAssembledWords(rows);
                else feedback.Text = Label("AssembledUnavailable");
                words.IsReadOnly = false;
                import.IsEnabled = true;
            });
        }

        void WithWordEngine(Action<Func<string, string, string>> action)
        {
            var type = Type.GetTypeFromCLSID(new Guid("14ef425a-bccd-4140-a304-1569ab7d28e1"), true);
            var broker = Activator.CreateInstance(type);
            try {
                action((lang, request) => (string)type.InvokeMember("[DispID=17]", BindingFlags.InvokeMethod,
                    null, broker, new object[] { directory, lang, request }));
            } finally { Marshal.FinalReleaseComObject(broker); }
        }

        static string EditorWordKey(string line)
        {
            var parts = line.Trim().Split((char[])null, 3, StringSplitOptions.RemoveEmptyEntries);
            return parts.Length == 3 ? String.Join("\t", parts) : null;
        }

        void MergeAssembledWords(List<string> rows)
        {
            var editor = Find<TextBox>("CustomWords");
            var configured = new HashSet<string>(Preferences.WordLine.Split(editor.Text).Select(EditorWordKey));
            var additions = new List<string>();
            foreach (var key in rows) {
                if (assembledWords.Add(key) && !configured.Contains(key)) {
                    assembledOnly.Add(key);
                    additions.Add(key.Replace('\t', ' '));
                }
            }
            if (additions.Count != 0)
                editor.AppendText((editor.Text.Length == 0 ? "" : Environment.NewLine) + String.Join(Environment.NewLine, additions));
        }

        string ReadWordDraft(out string[] removed)
        {
            var draft = Find<TextBox>("CustomWords").Text;
            var lines = Preferences.WordLine.Split(draft);
            var kept = new HashSet<string>(lines.Select(EditorWordKey));
            removed = assembledWords.Where(key => !kept.Contains(key)).ToArray();
            // Unchanged engine entries stay in the learning database. Edited
            // rows become registrations and only their original keys are erased.
            return assembledOnly.Count == 0 ? draft :
                String.Join(Environment.NewLine, lines.Where(line => !assembledOnly.Contains(EditorWordKey(line))));
        }

        string InstallDirectory { get { return Path.GetDirectoryName(directory); } }

        void ShowVoiceFeedback(string message)
        {
            var bar = Find<Border>("VoiceFeedbackBar");
            var note = Find<TextBlock>("VoiceDownloadStatus");
            if (bar == null || note == null) return;
            if (String.IsNullOrEmpty(message))
            {
                note.Text = "";
                bar.Visibility = Visibility.Collapsed;
            }
            else
            {
                note.Text = message;
                bar.Visibility = Visibility.Visible;
            }
        }

        void RefreshVoiceStatus()
        {
            var importBtn = Find<Button>("VoiceImport");
            var modelList = Find<ItemsControl>("VoiceModelList");
            if (importBtn == null || modelList == null) return;
            bool anyBusy = voiceDownloading || voiceImporting;
            bool hasLegacy = VoiceAssets.HasLegacyAssets(InstallDirectory);
            var statuses = new VoiceModelStatus[voiceModels.Count];
            int installedCount = 0;
            for (int i = 0; i < voiceModels.Count; ++i)
            {
                statuses[i] = VoiceAssets.GetModelStatus(InstallDirectory, voiceModels[i].Id);
                if (statuses[i].Installed) installedCount++;
            }
            bool anyInstalled = installedCount > 0;
            Find<Border>("VoiceTriggerPanel").IsEnabled = anyInstalled;
            Find<Border>("VoiceOverlayPanel").IsEnabled = anyInstalled;
            importBtn.IsEnabled = !anyBusy;
            for (int i = 0; i < voiceModels.Count; ++i)
            {
                var item = voiceModels[i];
                var status = statuses[i];
                bool modelLegacy = !status.Installed && hasLegacy &&
                    String.Equals(item.Id, VoiceAssets.DefaultModelId, StringComparison.OrdinalIgnoreCase);
                bool isDownloadingThis = voiceDownloading &&
                    String.Equals(voiceBusyModelId, item.Id, StringComparison.OrdinalIgnoreCase);
                bool isImportingThis = voiceImporting &&
                    String.Equals(voiceBusyModelId, item.Id, StringComparison.OrdinalIgnoreCase);
                string summary;
                string badgeText = "";
                if (status.Installed)
                {
                    summary = String.Format(Label("VoiceModelSummaryInstalled"),
                        Label(item.Info.LanguagesKey), Label(item.Info.TierKey), status.SizeMb.ToString("0.0"));
                    badgeText = status.Active
                        ? Label(installedCount > 1 ? "VoiceBadgeActive" : "VoiceBadgeReady")
                        : Label("VoiceBadgeInstalled");
                }
                else if (modelLegacy)
                {
                    summary = Label("VoiceStatusLegacy");
                    badgeText = Label("VoiceBadgeLegacy");
                }
                else
                {
                    summary = String.Format(Label("VoiceModelSummaryMissing"),
                        Label(item.Info.LanguagesKey), Label(item.Info.TierKey), item.Info.DownloadSizeMb);
                }
                item.UpdateState(status, modelLegacy, anyBusy, isDownloadingThis, isImportingThis,
                    installedCount, summary, badgeText);
            }
        }

        void InitVoice(Preferences options)
        {
            Find<CheckBox>("VoiceEnabled").IsChecked = options.VoiceEnabled;
            var holdCombo = Find<ComboBox>("VoiceHoldKey");
            holdCombo.ItemsSource = PresetItemsWithCustom(Preferences.VoiceHoldKeys, options.VoiceHoldKey);
            holdCombo.SelectedItem = options.VoiceHoldKey;
            var toggleCombo = Find<ComboBox>("VoiceToggleKey");
            toggleCombo.ItemsSource = PresetItemsWithCustom(Preferences.VoiceToggleKeys, options.VoiceToggleKey);
            toggleCombo.SelectedItem = options.VoiceToggleKey;
            Find<ComboBox>("VoiceOutputMode").SelectedValue = options.VoiceOutputMode;
            Find<ComboBox>("VoiceLanguage").SelectedValue = options.VoiceLanguage;
            Find<ComboBox>("VoiceOverlayPosition").SelectedValue = options.VoiceOverlayPosition;
            Find<CheckBox>("VoiceShowPreview").IsChecked = options.VoiceShowPreview;
            WatchAppearance(Find<CheckBox>("VoiceShowPreview"));
            Find<ComboBox>("VoiceOverlayPosition").SelectionChanged += delegate { ApplyAppearance(); };
            Find<CheckBox>("VoiceSoundCue").IsChecked = options.VoiceSoundCue;
            Find<CheckBox>("VoicePostProcess").IsChecked = options.VoicePostProcess;
            Find<CheckBox>("VoiceCommands").IsChecked = options.VoiceCommands;
            Find<ComboBox>("VoiceIdleUnloadMinutes").SelectedValue = options.VoiceIdleUnloadMinutes.ToString();

            holdCombo.SelectionChanged += delegate {
                var h = holdCombo.SelectedItem as string;
                var t = toggleCombo.SelectedItem as string;
                if (h != null && h != "None" && h == t) toggleCombo.SelectedItem = "None";
            };
            toggleCombo.SelectionChanged += delegate {
                var h = holdCombo.SelectedItem as string;
                var t = toggleCombo.SelectedItem as string;
                if (t != null && t != "None" && h == t) holdCombo.SelectedItem = "None";
            };

            voiceModels.Clear();
            var catalog = VoiceAssets.GetCatalog();
            for (int i = 0; i < catalog.Length; ++i)
                voiceModels.Add(new VoiceModelItem(catalog[i], i));
            var modelList = Find<ItemsControl>("VoiceModelList");
            modelList.ItemsSource = voiceModels;
            modelList.AddHandler(Button.ClickEvent, new RoutedEventHandler(OnVoiceModelAction));

            Find<Button>("VoiceImport").Click += async delegate {
                await ImportVoiceModelAsync();
            };

            RefreshVoiceStatus();
            if (!VoiceAssets.GetStatus(InstallDirectory).Installed && VoiceAssets.HasLegacyAssets(InstallDirectory))
            {
                string installDir = InstallDirectory;
                Task.Run(() => {
                    if (VoiceAssets.TryMigrateLegacy(installDir) && !Window.Dispatcher.HasShutdownStarted)
                        Window.Dispatcher.BeginInvoke(new Action(RefreshVoiceStatus));
                });
            }
        }

        async void OnVoiceModelAction(object sender, RoutedEventArgs e)
        {
            var button = e.OriginalSource as Button;
            var item = button == null ? null : button.DataContext as VoiceModelItem;
            if (item == null) return;
            if (button.Name == "ModelDownload" || button.Name == "ModelRedownload")
            {
                if (voiceDownloading || voiceImporting) return;
                await DownloadVoiceModelAsync(item);
            }
            else if (button.Name == "ModelCancel")
            {
                if (voiceDownloading && voiceDownloadCts != null) voiceDownloadCts.Cancel();
            }
            else if (button.Name == "ModelSelect" || button.Name == "ModelSelectRadio")
            {
                if (voiceDownloading || voiceImporting || !item.IsInstalled || item.IsActive) return;
                try
                {
                    ShowVoiceFeedback(VoiceAssets.SelectModel(InstallDirectory, item.Id)
                        ? "" : Label("VoiceSwitchFailed"));
                }
                catch (Exception) { ShowVoiceFeedback(Label("VoiceSwitchFailed")); }
                finally { RefreshVoiceStatus(); }
            }
            else if (button.Name == "ModelDelete")
            {
                if (voiceDownloading || voiceImporting) return;
                try
                {
                    bool pending = VoiceAssets.Remove(InstallDirectory, item.Id);
                    if (!VoiceAssets.GetStatus(InstallDirectory).Installed)
                        Find<CheckBox>("VoiceEnabled").IsChecked = false;
                    ShowVoiceFeedback(Label(pending ? "VoiceDeletePending" : "VoiceDeleteDone"));
                }
                catch (Exception)
                {
                    ShowVoiceFeedback(Label("VoiceDeleteFailed"));
                }
                RefreshVoiceStatus();
            }
        }

        async Task ImportVoiceModelAsync()
        {
            if (voiceDownloading || voiceImporting) return;
            string legacyVoice = Path.Combine(InstallDirectory, "voice");
            string initialDir = VoiceAssets.HasLegacyAssets(InstallDirectory) && Directory.Exists(legacyVoice)
                ? legacyVoice : null;
            string folder = PickFolder(Window, Label("VoiceImport"), initialDir);
            if (String.IsNullOrEmpty(folder)) return;
            voiceImporting = true;
            ShowVoiceFeedback("");
            RefreshVoiceStatus();
            try
            {
                string[] ids = await Task.Run(() => VoiceAssets.GetImportModelIds(folder));
                string selected = ids[0];
                if (ids.Length > 1)
                {
                    var panel = new StackPanel { Margin = new Thickness(16) };
                    var picker = new Window {
                        Owner = Window, Title = Label("VoiceChooseImport"), Content = panel,
                        WindowStartupLocation = WindowStartupLocation.CenterOwner,
                        ResizeMode = ResizeMode.NoResize, SizeToContent = SizeToContent.WidthAndHeight,
                        ShowInTaskbar = false, MinWidth = 300
                    };
                    foreach (var model in voiceModels.Where(m => ids.Contains(m.Id)))
                    {
                        var choice = new Button { Content = model.Name, Margin = new Thickness(4),
                            Padding = new Thickness(12, 6, 12, 6) };
                        choice.Click += delegate { selected = model.Id; picker.DialogResult = true; };
                        panel.Children.Add(choice);
                    }
                    if (picker.ShowDialog() != true) return;
                }
                voiceBusyModelId = selected;
                RefreshVoiceStatus();
                voiceModels.First(m => m.Id == selected).UpdateProgress(true, 0, Label("VoiceExtracting"));
                await Task.Run(() => VoiceAssets.ImportFromFolder(folder, InstallDirectory, selected));
                Find<CheckBox>("VoiceEnabled").IsChecked = true;
                ShowVoiceFeedback(Label("VoiceImportDone"));
            }
            catch (Exception ex)
            {
                ShowVoiceFeedback(String.Format(Label("VoiceImportFailed"), ex.GetBaseException().Message));
            }
            finally
            {
                voiceImporting = false;
                voiceBusyModelId = null;
                RefreshVoiceStatus();
            }
        }

        async Task DownloadVoiceModelAsync(VoiceModelItem item)
        {
            voiceDownloading = true;
            voiceBusyModelId = item.Id;
            voiceDownloadCts = new CancellationTokenSource();
            ShowVoiceFeedback("");
            RefreshVoiceStatus();
            item.UpdateProgress(false, 0, String.Format(Label("VoiceDownloadingRuntime"), 0));
            try
            {
                await VoiceAssets.DownloadAndInstallAsync(InstallDirectory, item.Id, (pct, stage) => {
                    Window.Dispatcher.BeginInvoke(new Action(() => {
                        if (!voiceDownloading || !String.Equals(voiceBusyModelId, item.Id, StringComparison.OrdinalIgnoreCase))
                            return;
                        if (stage == "extract")
                        {
                            item.UpdateProgress(true, 0, Label("VoiceExtracting"));
                        }
                        else
                        {
                            string text = stage == "runtime"
                                ? String.Format(Label("VoiceDownloadingRuntime"), pct)
                                : stage == "model"
                                ? String.Format(Label("VoiceDownloadingModel"), item.Name, pct)
                                : String.Format(Label("VoiceDownloadingVad"), pct);
                            item.UpdateProgress(false, pct, text);
                        }
                    }));
                }, voiceDownloadCts.Token);
                Find<CheckBox>("VoiceEnabled").IsChecked = true;
                ShowVoiceFeedback(Label("VoiceDownloadDone"));
            }
            catch (OperationCanceledException)
            {
                ShowVoiceFeedback(Label("VoiceDownloadCancelled"));
            }
            catch (Exception ex)
            {
                ShowVoiceFeedback(String.Format(Label("VoiceDownloadFailed"), ex.GetBaseException().Message));
            }
            finally
            {
                if (voiceDownloadCts != null)
                {
                    voiceDownloadCts.Dispose();
                    voiceDownloadCts = null;
                }
                voiceDownloading = false;
                voiceBusyModelId = null;
                RefreshVoiceStatus();
            }
        }

        void ReadVoiceOptions(Preferences options)
        {
            options.VoiceEnabled = Checked("VoiceEnabled");
            options.VoiceHoldKey = (string)Find<ComboBox>("VoiceHoldKey").SelectedItem ?? "Right Alt";
            options.VoiceToggleKey = (string)Find<ComboBox>("VoiceToggleKey").SelectedItem ?? "Ctrl+Alt+Space";
            options.VoiceOutputMode = (string)Find<ComboBox>("VoiceOutputMode").SelectedValue ?? "segment";
            options.VoiceLanguage = (string)Find<ComboBox>("VoiceLanguage").SelectedValue ?? "auto";
            options.VoiceSoundCue = Checked("VoiceSoundCue");
            options.VoicePostProcess = Checked("VoicePostProcess");
            options.VoiceCommands = Checked("VoiceCommands");
            int idleMinutes;
            if (Int32.TryParse((string)Find<ComboBox>("VoiceIdleUnloadMinutes").SelectedValue, out idleMinutes))
                options.VoiceIdleUnloadMinutes = idleMinutes;
            options.NormalizeVoiceSettings();
        }

        static bool IsCandidateFontName(string name)
        {
            return !String.IsNullOrEmpty(name) && name.Length < 32 && !name.StartsWith("@");
        }

        static bool IsImmersiveFontName(string name)
        {
            return !String.IsNullOrWhiteSpace(name) && name.Length < 64 && !name.StartsWith("@") && !name.Any(Char.IsControl);
        }

        void InitImmersive(Preferences options)
        {
            var enabled = Find<CheckBox>("ImmersiveEnabled");
            enabled.IsChecked = options.ImmersiveEnabled;
            WatchAppearance(enabled);

            immersiveFont = Find<ComboBox>("ImmersiveFont");
            var names = new List<string> { Preferences.DefaultImmersiveFont, options.ImmersiveFont };
            names.AddRange(GetSystemFonts());
            immersiveFont.ItemsSource = names.Where(IsImmersiveFontName).Distinct().OrderBy(s => s).ToArray();
            immersiveFont.SelectedItem = Preferences.NormalizeImmersiveFont(options.ImmersiveFont);

            immersiveFontSize = Find<ComboBox>("ImmersiveFontSize");
            immersiveFontSize.ItemsSource = Enumerable.Range(Preferences.MinImmersiveFontSize,
                Preferences.MaxImmersiveFontSize - Preferences.MinImmersiveFontSize + 1);
            immersiveFontSize.SelectedItem = Preferences.NormalizeImmersiveFontSize(options.ImmersiveFontSize);

            Action changed = () => { UpdateImmersivePreview(); ApplyAppearance(); };
            immersiveFont.SelectionChanged += delegate { changed(); };
            immersiveFontSize.SelectionChanged += delegate { changed(); };

            Find<Button>("TryImmersive").Click += delegate {
                string selectedFont = (string)immersiveFont.SelectedItem ?? Preferences.DefaultImmersiveFont;
                int selectedSize = (int)(immersiveFontSize.SelectedItem ?? Preferences.DefaultImmersiveFontSize);
                StopBackgroundMotion();
                try {
                    var previewEditor = new ImmersiveEditorWindow(directory, IntPtr.Zero, IntPtr.Zero, selectedFont, selectedSize);
                    previewEditor.Window.ShowDialog();
                } finally {
                    UpdateBackgroundMotion();
                }
            };

            UpdateImmersiveHotkeyNote();
            if (ImmersiveEditorWindow.SupportsEnhancedEffects())
            {
                var previewShadow = Find<Border>("ImmersivePreviewShadow");
                previewShadow.Visibility = Visibility.Visible;
                previewShadow.Effect = new System.Windows.Media.Effects.DropShadowEffect {
                    Color = Colors.Black,
                    BlurRadius = 22,
                    ShadowDepth = 8,
                    Direction = 270,
                    Opacity = 0.6
                };
            }
            UpdateImmersivePreview();
        }

        void UpdateJapaneseKeycaps()
        {
            if (!sections.ContainsKey("Candidates")) return;
            bool direct = Checked("JapaneseDirectSelect");
            Find<Grid>("JapaneseStandardKeys").Visibility = direct ? Visibility.Collapsed : Visibility.Visible;
            Find<Grid>("JapaneseDirectKeys").Visibility = direct ? Visibility.Visible : Visibility.Collapsed;
        }

        void UpdateImmersiveHotkeyNote()
        {
            if (!sections.ContainsKey("Immersive")) return;
            string currentKey = sections.ContainsKey("Input")
                ? (string)(Find<ComboBox>("Hotkey").SelectedItem ?? Preferences.DefaultSwitchKey)
                : initialSettings.EffectiveSwitchKeyDisplay;
            var note = Find<TextBlock>("ImmersiveHotkeyNote");
            note.Text = String.Format(Label("ImmersiveHotkeyNote"), currentKey);
            note.Visibility =
                currentKey == Preferences.DefaultSwitchKey ? Visibility.Collapsed : Visibility.Visible;
        }

        void UpdateImmersivePreview()
        {
            if (!sections.ContainsKey("Immersive")) return;
            string selectedFont = (string)immersiveFont.SelectedItem ?? Preferences.DefaultImmersiveFont;
            int selectedPt = (int)(immersiveFontSize.SelectedItem ?? Preferences.DefaultImmersiveFontSize);
            var sample = Find<TextBlock>("ImmersivePreviewText");
            sample.FontFamily = ImmersiveEditorWindow.ResolveFontFamily(selectedFont);
            // Scale smoothly in the compact settings preview card while preserving relative size feedback.
            double previewDip = Math.Max(14.0, Math.Min(34.0, selectedPt * (96.0 / 72.0) * 0.72));
            sample.FontSize = previewDip;
            sample.LineHeight = Math.Round(previewDip * 1.8);
            sample.LineStackingStrategy = LineStackingStrategy.BlockLineHeight;
            Find<TextBlock>("ImmersivePreviewMeta").Text = selectedFont + " · " + selectedPt + " pt";
        }

        void RegisterSectionNames(FrameworkElement element)
        {
            // DataTemplates use independent namescopes; expose their settings controls
            // to Find<T> when the page is first added to the window.
            if (element.Name.Length != 0) Window.RegisterName(element.Name, element);
            foreach (var child in LogicalTreeHelper.GetChildren(element).OfType<FrameworkElement>())
                RegisterSectionNames(child);
        }

        StackPanel LoadSection(string section, StackPanel fields)
        {
            var page = (StackPanel)((DataTemplate)fields.Resources[section + "Page"]).LoadContent();
            RegisterSectionNames(page);
            sections.Add(section, page);
            fields.Children.Add(page);
            switch (section) {
            case "Appearance": InitAppearance(initialSettings); break;
            case "Voice": InitVoice(initialSettings); break;
            case "Immersive": InitImmersive(initialSettings); break;
            case "Candidates": InitCandidates(initialSettings); break;
            case "CandidateWindow": InitCandidateWindow(initialSettings); break;
            case "Words": InitWords(initialSettings); break;
            case "Fuzzy":
                Find<CheckBox>("Retroflex").IsChecked = initialSettings.Retroflex;
                Find<CheckBox>("InitialNL").IsChecked = initialSettings.InitialNL;
                Find<CheckBox>("Nasal").IsChecked = initialSettings.Nasal;
                Find<CheckBox>("JapaneseFuzzyVoicing").IsChecked = initialSettings.JapaneseFuzzyVoicing;
                Find<CheckBox>("JapaneseFuzzyLongVowel").IsChecked = initialSettings.JapaneseFuzzyLongVowel;
                Find<CheckBox>("JapaneseFuzzyGeminate").IsChecked = initialSettings.JapaneseFuzzyGeminate;
                Find<CheckBox>("JapaneseFuzzyYoon").IsChecked = initialSettings.JapaneseFuzzyYoon;
                break;
            }
            return page;
        }

        void ShowSection(string section)
        {
            var fields = Find<StackPanel>("Fields");
            StackPanel selected;
            if (!sections.TryGetValue(section, out selected)) selected = LoadSection(section, fields);
            foreach (UIElement page in fields.Children)
                page.Visibility = page == selected ? Visibility.Visible : Visibility.Collapsed;
            Find<TextBlock>("SectionTitle").SetResourceReference(TextBlock.TextProperty, "Ui" + section);
            Find<TextBlock>("SectionDescription").SetResourceReference(TextBlock.TextProperty, "Ui" + section + "Description");
            Find<ScrollViewer>("Scroller").ScrollToTop();
        }

        void AddAppInputRule(string name)
        {
            name = name.Trim();
            string error = !Preferences.IsAppExecutable(name) ? "Invalid" :
                appInputRules.Any(rule => String.Equals(rule.Name, name, StringComparison.OrdinalIgnoreCase)) ? "Duplicate" :
                appInputRules.Count >= Preferences.MaxAppInputModes ? "Limit" : null;
            if (error != null) {
                var text = Find<TextBlock>("AppInputError");
                text.SetResourceReference(TextBlock.TextProperty, "UiAppInput" + error);
                text.Visibility = Visibility.Visible;
                return;
            }
            appInputRules.Add(new AppInputRule(name, "en"));
            Find<TextBox>("AppInputName").Clear();
            Find<TextBlock>("AppInputError").Visibility = Visibility.Collapsed;
        }

        void ApplyCustomWordImport(TextBox editor, TextBlock feedback, System.Collections.Generic.List<string> additions)
        {
            if (additions.Count == 0) {
                feedback.Text = Label("NoNewWords");
                return;
            }
            string separator = editor.Text.Length == 0 || editor.Text.EndsWith("\n", StringComparison.Ordinal)
                ? "" : Environment.NewLine;
            editor.AppendText(separator + String.Join(Environment.NewLine, additions));
            feedback.Text = String.Format(Label("WordsImported"), additions.Count);
        }

        void ShowCustomWordImportError(TextBlock feedback, Exception ex)
        {
            var format = ex as CustomWordFormatException;
            if (format != null) {
                feedback.Text = String.Format(Label("InvalidWordFileLine"), format.LineNumber);
            }
            else if (ex is CustomWordLimitException) feedback.Text = Label("WordFileTooLarge");
            else if (ex is DecoderFallbackException) feedback.Text = Label("InvalidWordFileEncoding");
            else if (ex is IOException || ex is UnauthorizedAccessException) feedback.Text = Label("WordFileUnreadable");
            else throw ex;
        }

        void ImportCustomWords(string path)
        {
            var editor = Find<TextBox>("CustomWords");
            var feedback = Find<TextBlock>("WordImportStatus");
            try {
                ApplyCustomWordImport(editor, feedback, Profile.ReadCustomWordImport(path, editor.Text));
            } catch (Exception ex) { ShowCustomWordImportError(feedback, ex); }
        }

        async Task ImportCustomWordsAsync(string path)
        {
            if (importing || saving) return;
            importing = true;
            var editor = Find<TextBox>("CustomWords");
            var button = Find<Button>("ImportWords");
            var feedback = Find<TextBlock>("WordImportStatus");
            string draft = editor.Text;
            button.IsEnabled = false;
            editor.IsEnabled = false;
            System.Collections.Generic.List<string> additions = null;
            Exception error = null;
            await Task.Run(() => {
                try { additions = Profile.ReadCustomWordImport(path, draft); }
                catch (Exception ex) { error = ex; }
            }).ConfigureAwait(false);
            await Window.Dispatcher.InvokeAsync(() => {
                try {
                    if (error != null) ShowCustomWordImportError(feedback, error);
                    else ApplyCustomWordImport(editor, feedback, additions);
                } finally {
                    importing = false;
                    editor.IsEnabled = true;
                    button.IsEnabled = true;
                }
            });
        }

        void UpdateLanguage()
        {
            bool japanese = JapaneseUI;
            var labels = new ResourceDictionary();
            for (int i = 0; i < Strings.GetLength(0); ++i)
                labels["Ui" + Strings[i, 0]] = Strings[i, japanese ? 2 : 1];
            // Replace the labels together so WPF only invalidates resource references once.
            var dictionaries = Window.Resources.MergedDictionaries;
            if (dictionaries.Count == 0) dictionaries.Add(labels);
            else dictionaries[0] = labels;
            var importStatus = Find<TextBlock>("WordImportStatus");
            if (importStatus != null) importStatus.Text = "";
            if (effects != null) UpdateEffectLabel();
            if (sections.ContainsKey("Voice"))
            {
                if (!voiceDownloading && !voiceImporting) ShowVoiceFeedback("");
                RefreshVoiceStatus();
            }
            UpdateImmersiveHotkeyNote();
            ApplyUpdateIndicator(latestUpdateCheck);
            Window.Language = XmlLanguage.GetLanguage(japanese ? "ja-JP" : "zh-CN");
        }

        void ShowUpdatedBanner(string version)
        {
            var bar = Find<DockPanel>("SaveStatus");
            var progress = Find<ProgressBar>("SaveProgress");
            var discard = Find<Button>("Discard");
            bar.Visibility = Visibility.Visible;
            progress.Visibility = Visibility.Collapsed;
            discard.Visibility = Visibility.Collapsed;
            status.Text = String.Format(Label("UpdatedNotice"), UpdateService.NormalizeVersion(version));
            var hideTimer = new DispatcherTimer { Interval = TimeSpan.FromSeconds(6) };
            hideTimer.Tick += delegate {
                hideTimer.Stop();
                if (!saving) bar.Visibility = Visibility.Collapsed;
            };
            hideTimer.Start();
        }

        void ApplyUpdateIndicator(UpdateCheckResult result)
        {
            var dot = Find<System.Windows.Shapes.Ellipse>("UpdateDot");
            var badge = Find<TextBlock>("UpdateBadgeText");
            var button = Find<Button>("UpdateButton");
            if (dot == null || badge == null || button == null) return;
            bool hasUpdate = result != null && result.HasUpdate;
            dot.Visibility = hasUpdate ? Visibility.Visible : Visibility.Collapsed;
            badge.Visibility = hasUpdate ? Visibility.Visible : Visibility.Collapsed;
            if (hasUpdate)
                button.ToolTip = String.Format(Label("UpdateAvailableTooltip"), result.LatestVersion);
            else
                button.SetResourceReference(FrameworkElement.ToolTipProperty, "UiCheckForUpdates");
        }

        async void StartAutoUpdateCheck()
        {
            if (UpdateService.IsAutoCheckDisabled()) return;
            updateCheckCts = new CancellationTokenSource();
            var token = updateCheckCts.Token;
            try
            {
                await Task.Delay(500, token);
                string installDir = InstallDirectory;
                var result = await Task.Run(() =>
                    UpdateService.CheckForUpdate(installDir, UpdateService.CurrentVersion, token), token);
                if (token.IsCancellationRequested) return;
                latestUpdateCheck = result;
                ApplyUpdateIndicator(result);
            }
            catch { }
        }

        async void OpenUpdateDialog()
        {
            if (saving || importing || voiceDownloading || voiceImporting) return;
            if (updateCheckCts != null) {
                try { updateCheckCts.Cancel(); updateCheckCts.Dispose(); } catch { }
                updateCheckCts = null;
            }
            var pending = UpdateDialog.Show(Window, InstallDirectory, latestUpdateCheck, dark, JapaneseUI,
                activeColor, CurrentVariant, themeCatalog,
                result => {
                    latestUpdateCheck = result;
                    ApplyUpdateIndicator(result);
                });
            if (pending == null) return;
            bool handedOff = false;
            try {
                handedOff = await LaunchPreparedUpdate(pending);
            } finally {
                if (!handedOff) UpdateService.TryDeleteDirectory(pending.PlanDir);
            }
        }

        async Task<bool> LaunchPreparedUpdate(PreparedUpdate prepared)
        {
            if (prepared == null || String.IsNullOrWhiteSpace(prepared.UpdaterExePath) || !File.Exists(prepared.UpdaterExePath))
                return false;
            if (!await SavePendingChanges()) return false;
            try
            {
                Process.Start(new ProcessStartInfo(prepared.UpdaterExePath, "--apply \"" + prepared.PlanDir + "\"") {
                    WorkingDirectory = prepared.PlanDir,
                    UseShellExecute = false
                });
            }
            catch (Exception ex)
            {
                MessageBox.Show(Window, Label("Failed") + " (" + ex.Message + ")");
                return false;
            }
            allowClose = true;
            Window.Close();
            return true;
        }

        IntPtr OnWindowMessage(IntPtr hwnd, int message, IntPtr wParam, IntPtr lParam, ref bool handled)
        {
            const int WM_SETTINGCHANGE = 0x001A;
            const int WM_NCMOUSEMOVE = 0x00A0, WM_MOUSEMOVE = 0x0200, WM_NCMOUSELEAVE = 0x02A2;
            const int WM_DPICHANGED = 0x02E0;
            if (message == WM_SETTINGCHANGE && SelectedLanguage == "System") UpdateLanguage();
            if (message == WM_SETTINGCHANGE && SelectedTheme == "System") UpdateTheme();
            if (WindowChrome.GetWindowChrome(Window) != null)
            {
                if (message == WM_NCMOUSEMOVE) CaptionButtonHover(hwnd, wParam.ToInt32());
                else if (message == WM_NCMOUSELEAVE || message == WM_MOUSEMOVE) CaptionButtonHover(hwnd, 0);
                else if (message == WM_DPICHANGED) QueueCaptionButtonLayout();
            }
            return IntPtr.Zero;
        }

        // Candidate-window double clicks are saved by a separate process.
        void RefreshThemePreferences()
        {
            var stamp = Profile.SettingsStamp(directory);
            if (stamp == settingsStamp) return;
            var latest = Profile.Read(directory);
            settingsStamp = stamp;
            bool changed = false;
            foreach (var entry in latest.ThemeOptions)
            {
                if (entry.Value == null) continue;
                Dictionary<string, string> old, local;
                initialSettings.ThemeOptions.TryGetValue(entry.Key, out old);
                if (!themeOptions.TryGetValue(entry.Key, out local))
                    themeOptions[entry.Key] = local = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
                foreach (var pair in entry.Value)
                {
                    string previous;
                    if (old != null && old.TryGetValue(pair.Key, out previous) && previous == pair.Value) continue;
                    if (local.TryGetValue(pair.Key, out previous) && previous == pair.Value) continue;
                    local[pair.Key] = pair.Value;
                    changed = true;
                }
            }
            initialSettings.ThemeOptions = latest.ThemeOptions;
            if (changed) {
                RebuildThemeOptionsPanel();
                UpdateEffectLabel();
                UpdateTheme();
            }
        }

        void OnThemeMouseDown(object sender, MouseButtonEventArgs e)
        {
            if (e.ClickCount != 2 || colorSeed > 0 || CurrentPlugin == null) return;
            string button = e.ChangedButton == MouseButton.Left ? "left" :
                            e.ChangedButton == MouseButton.Right ? "right" : null;
            var opt = CurrentPlugin.Gesture(button);
            if (opt == null || opt.WindowScope != (sender == Window)) return;
            RefreshThemePreferences();
            SetPluginOptionValue(CurrentPlugin, opt, opt.Next(GetPluginOptionValue(CurrentPlugin, opt)));
            RebuildThemeOptionsPanel();
            e.Handled = true;
        }


        void UpdateTheme()
        {
            string mode = SelectedTheme;
            dark = mode == "Dark" || (mode == "System" && Equals(Registry.GetValue(
                @"HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize", "AppsUseLightTheme", 1), 0));
            string selected = activeColor;
            var activePlugin = themeCatalog != null ? themeCatalog.FindTheme(selected) : null;
            int paletteIndex = CurrentVariant;
            var colors = Preferences.PaletteInCatalog(selected, dark, paletteIndex, themeCatalog);
            var converter = new BrushConverter();
            StopBackgroundMotion();
            for (int i = 0; i < BrushKeys.Length; ++i)
                Window.Resources[BrushKeys[i]] = converter.ConvertFromString(colors[BrushKeys[i]]);
            Window.Resources["WindowSurface"] = Window.Resources["Canvas"];
            Window.Resources["CandidateSurface"] = Window.Resources["Card"];
            Window.Resources["PanelSurface"] = Window.Resources["Card"];
            Window.Resources["PillTrack"] = Window.Resources[dark ? "Canvas" : "Stage"];
            Window.Resources["PillActive"] = Window.Resources[dark ? "Tint" : "Card"];
            Window.Resources["PillHover"] = Window.Resources[dark ? "Card" : "Canvas"];
            var edgeColor = ((SolidColorBrush)Window.Resources["CandidateEdge"]).Color;
            var ink = ((SolidColorBrush)Window.Resources["Ink"]).Color;
            Window.Resources["CaptionHover"] = new SolidColorBrush(Color.FromArgb(28, ink.R, ink.G, ink.B));
            Window.Resources["PillActiveBorder"] = new SolidColorBrush(
                Color.FromArgb((byte)(dark ? 115 : 90), edgeColor.R, edgeColor.G, edgeColor.B));
            Window.Resources["Danger"] = converter.ConvertFromString(dark ? "#FF8E8E" : "#C23B3B");
            Window.Resources["DangerTint"] = converter.ConvertFromString(dark ? "#33E05252" : "#1AD93838");
            var chrome = activePlugin == null ? new ThemeChrome() : activePlugin.Chrome;
            Window.Resources["PanelOutlineThickness"] = new Thickness(chrome.PanelBorderThickness);
            Window.Resources["CandidateOutlineThickness"] = new Thickness(chrome.BorderThickness);
            if (chrome.FrostedPanelAlpha > 0.01)
            {
                var tint = ((SolidColorBrush)Window.Resources["Rail"]).Color;
                var veil = new LinearGradientBrush(tint, Color.FromArgb(0, tint.R, tint.G, tint.B), 0);
                if (dark) veil.GradientStops.Insert(1, new GradientStop(tint, .58));
                veil.Freeze();
                Window.Resources["Rail"] = veil;
            }
            foreach (string scheme in Preferences.ColorSchemes)
                Window.Resources["Swatch" + scheme] =
                    converter.ConvertFromString(Preferences.PaletteInCatalog(scheme, dark, 0, themeCatalog)["Accent"]);
            RefreshCustomSwatchBrushes();
            RebuildNativeRenderer();
            if (activePlugin != null && activePlugin.Chrome.FrostedPanelAlpha > 0.01 && HasNativeSurface)
            {
                var cardColor = ((SolidColorBrush)Window.Resources["Card"]).Color;
                byte a = (byte)Math.Round(Math.Max(0.1, Math.Min(1.0, activePlugin.Chrome.FrostedPanelAlpha)) * 255.0);
                var frosted = new SolidColorBrush(Color.FromArgb(a, cardColor.R, cardColor.G, cardColor.B));
                frosted.Freeze();
                Window.Resources["PanelSurface"] = frosted;
            }
            UpdatePreviewFrameStyle();
            if (sections.ContainsKey("CandidateWindow")) Preview();
            UpdateCaptionFrame();
            UpdateCaption(new WindowInteropHelper(Window).Handle);
            QueueCaptionButtonLayout();
            UpdateOverlays();
        }

        void UpdateOverlays()
        {
            double t = animationClock.Elapsed.TotalSeconds % 3600.0;
            bool useNativeOverlay = HasNativeOverlay;
            for (int i = 0; i < nativeOverlays.Count; ++i)
            {
                if (useNativeOverlay)
                    nativeOverlays[i].Update(nativeRenderer, dark, (float)t, UiLangCode);
                else
                    nativeOverlays[i].Update(null, dark, (float)t, UiLangCode);
            }
            UpdateBackgroundMotion();
        }

        void AttachNativeOverlay(string hostName, string layer, double cornerRadius,
            FrameworkElement cardElement = null, bool offsetAbove = false,
            string fallbackLayer = null, bool forceClip = false, bool trackPreviewRadius = false)
        {
            var host = Find<Grid>(hostName);
            if (host == null) return;
            var el = new NativeOverlayElement(host, layer, cornerRadius, cardElement, offsetAbove, fallbackLayer, forceClip);
            host.Children.Add(el);
            nativeOverlays.Add(el);
            if (trackPreviewRadius) previewNativeOverlays.Add(el);
        }

        void DisposeNativeRenderer()
        {
            if (nativeRenderer != null)
            {
                nativeRenderer.Dispose();
                nativeRenderer = null;
            }
            nativeWindowSurface = null;
            nativeCandidateSurface = null;
        }

        void RebuildNativeRenderer()
        {
            DisposeNativeRenderer();
            if (!NativeThemeRenderer.IsAvailable || themeCatalog == null) return;
            var prefs = ReadAppearance();
            byte[] pack;
            try { pack = ThemeManager.BuildActivePack(prefs, themeCatalog); }
            catch (InvalidDataException ex) {
                lastPluginRuntimeError = ex.Message;
                UpdateThemeDiagnostics();
                return;
            }
            if (pack == null || pack.Length == 0) return;
            nativeRenderer = new NativeThemeRenderer(pack);
            if (!String.IsNullOrEmpty(nativeRenderer.LastError))
                lastPluginRuntimeError = nativeRenderer.LastError;
            else if (lastPluginRuntimeError != null && !lastPluginRuntimeError.StartsWith(Label("ThemeInstallFailed"), StringComparison.Ordinal))
                lastPluginRuntimeError = "";
            UpdateThemeDiagnostics();
        }

        void StopBackgroundMotion()
        {
            if (animationTimer != null) animationTimer.Stop();
            animationClock.Stop();
            nativeWindowSurface = null;
            nativeCandidateSurface = null;
        }

        int TargetAnimationFps()
        {
            int fps = 0;
            if (HasNativeSurface)
                fps = Math.Max(fps, nativeRenderer.SurfaceFps);
            if (HasNativeOverlay)
                fps = Math.Max(fps, nativeRenderer.OverlayFps);
            return Math.Max(1, Math.Min(60, fps > 0 ? fps : 30));
        }

        void UpdateBackgroundMotion()
        {
            bool hasNativeSurface = HasNativeSurface;
            bool hasOverlay = HasOverlay;
            if (!hasNativeSurface)
            {
                nativeWindowSurface = null;
                nativeCandidateSurface = null;
            }
            if (!hasNativeSurface && !hasOverlay)
            {
                if (animationTimer != null) animationTimer.Stop();
                animationClock.Stop();
                return;
            }

            bool animate = Window.IsVisible && Window.WindowState != WindowState.Minimized && windowActive;
            if (hasNativeSurface && (nativeWindowSurface == null || nativeCandidateSurface == null))
            {
                nativeWindowSurface = new NativeSurfaceBrush(192, 120, dark, 1.0f, true);
                nativeCandidateSurface = new NativeSurfaceBrush(144, 64, dark, 0.72f, false);
                float t = (float)(animationClock.Elapsed.TotalSeconds % 3600.0);
                if (nativeWindowSurface.Render(nativeRenderer, t) && nativeCandidateSurface.Render(nativeRenderer, t))
                {
                    Window.Resources["WindowSurface"] = nativeWindowSurface.Brush;
                    Window.Resources["CandidateSurface"] = nativeCandidateSurface.Brush;
                }
            }

            TimeSpan interval = TimeSpan.FromMilliseconds(Math.Max(16, (int)Math.Round(1000.0 / TargetAnimationFps())));
            if (animationTimer == null)
            {
                animationTimer = new DispatcherTimer(DispatcherPriority.Background, Window.Dispatcher)
                {
                    Interval = interval
                };
                animationTimer.Tick += OnAnimationTick;
            }
            else if (animationTimer.Interval != interval)
            {
                animationTimer.Interval = interval;
            }
            if (animate)
            {
                if (!animationClock.IsRunning) animationClock.Start();
                if (!animationTimer.IsEnabled) animationTimer.Start();
            }
            else
            {
                animationTimer.Stop();
                animationClock.Stop();
            }
        }

        void OnAnimationTick(object sender, EventArgs e)
        {
            bool hasNativeSurface = HasNativeSurface;
            bool hasOverlay = HasOverlay;
            if ((!hasNativeSurface && !hasOverlay) ||
                !Window.IsVisible || Window.WindowState == WindowState.Minimized || !windowActive)
            {
                if (animationTimer != null) animationTimer.Stop();
                animationClock.Stop();
                return;
            }
            double elapsed = animationClock.Elapsed.TotalSeconds % 3600.0;
            float tf = (float)elapsed;
            if (hasNativeSurface && nativeWindowSurface != null && nativeCandidateSurface != null)
            {
                nativeWindowSurface.Render(nativeRenderer, tf);
                if ((previewFrame != null && previewFrame.IsVisible) || (++hiddenCandidateTick % 6) == 0)
                    nativeCandidateSurface.Render(nativeRenderer, tf);
            }
            if (hasOverlay)
            {
                for (int i = 0; i < nativeOverlays.Count; ++i)
                    nativeOverlays[i].Update(nativeRenderer, dark, tf, UiLangCode);
            }
        }

        static LinearGradientBrush CreateGradient(Point end, params string[] colors)
        {
            return CreateGradient(new Point(0, 0), end, colors);
        }

        static LinearGradientBrush CreateGradient(Point start, Point end, string[] colors)
        {
            var brush = new LinearGradientBrush { StartPoint = start, EndPoint = end };
            for (int i = 0; i < colors.Length; ++i)
                brush.GradientStops.Add(new GradientStop((Color)ColorConverter.ConvertFromString(colors[i]),
                    (double)i / (colors.Length - 1)));
            brush.Freeze();
            return brush;
        }

        void UpdatePreviewFrameStyle()
        {
            if (previewFrame == null) return;
            var border = ((Viewbox)previewFrame).Child as Border;
            if (border == null) return;
            var activePlugin = themeCatalog != null ? themeCatalog.FindTheme(activeColor) : null;
            double radius = activePlugin != null ? activePlugin.Chrome.CornerRadius : 14;
            border.CornerRadius = new CornerRadius(radius);
            for (int i = 0; i < previewNativeOverlays.Count; ++i)
                previewNativeOverlays[i].CornerRadius = radius;
            string shadow = activePlugin == null ? "" : dark ? activePlugin.Chrome.DarkShadow : activePlugin.Chrome.LightShadow;
            border.Effect = shadow == "" ? null : new System.Windows.Media.Effects.DropShadowEffect {
                Color = ((SolidColorBrush)Window.Resources["Accent"]).Color,
                BlurRadius = shadow == "glow" ? 16 : 0,
                ShadowDepth = shadow == "glow" ? 0 : 4,
                Direction = 315,
                Opacity = shadow == "glow" ? 0.32 : 0.85
            };
        }

        void UpdateCaptionFrame()
        {
            var buttons = Find<UniformGrid>("CaptionButtons");
            var navigation = Find<Border>("NavigationSurface");
            var content = Find<DockPanel>("ContentSurface");
            var chrome = WindowChrome.GetWindowChrome(Window);
            if (SystemParameters.IsGlassEnabled)
            {
                if (chrome != null) return;
                chrome = new WindowChrome();
                double captionHeight = Math.Ceiling(Math.Max(32, chrome.GlassFrameThickness.Top));
                chrome.CaptionHeight = captionHeight - chrome.ResizeBorderThickness.Top;
                buttons.Height = captionHeight;
                buttons.Width = 3 * SystemParameters.WindowCaptionButtonWidth;
                buttons.Visibility = Visibility.Visible;
                navigation.Padding = new Thickness(15, captionHeight + 8, 15, 18);
                content.Margin = new Thickness(29, 4, 29, 19);
                chrome.GlassFrameThickness = new Thickness(0, captionHeight, 0, 0);
                WindowChrome.SetWindowChrome(Window, chrome);
            }
            else if (chrome != null)
            {
                buttons.Visibility = Visibility.Collapsed;
                navigation.Padding = new Thickness(15, 29, 15, 18);
                content.Margin = new Thickness(29, 23, 29, 19);
                CaptionButtonHover(IntPtr.Zero, 0);
                WindowChrome.SetWindowChrome(Window, null);
            }
        }

        void QueueCaptionButtonLayout()
        {
            if (WindowChrome.GetWindowChrome(Window) != null)
                Window.Dispatcher.BeginInvoke(DispatcherPriority.Loaded, new Action(UpdateCaptionButtonLayout));
        }

        void UpdateCaptionButtonLayout()
        {
            if (WindowChrome.GetWindowChrome(Window) == null || Window.WindowState == WindowState.Minimized) return;
            var hwnd = new WindowInteropHelper(Window).Handle;
            CaptionBounds frame, bounds;
            const int DWMWA_CAPTION_BUTTON_BOUNDS = 5;
            if (hwnd == IntPtr.Zero || !GetWindowRect(hwnd, out frame) ||
                DwmGetWindowAttribute(hwnd, DWMWA_CAPTION_BUTTON_BOUNDS, out bounds, Marshal.SizeOf(typeof(CaptionBounds))) != 0 ||
                bounds.Right <= bounds.Left || bounds.Bottom <= bounds.Top) return;

            // The wave brush covers the glass glyphs. Paint their faces over the system hit areas.
            var surface = (FrameworkElement)Window.Content;
            if (PresentationSource.FromVisual(surface) == null) return;
            var start = surface.PointFromScreen(new Point(frame.Left + bounds.Left, frame.Top + bounds.Top));
            var end = surface.PointFromScreen(new Point(frame.Left + bounds.Right, frame.Top + bounds.Bottom));
            var buttons = Find<UniformGrid>("CaptionButtons");
            buttons.Width = end.X - start.X;
            buttons.Height = end.Y - start.Y;
            buttons.Margin = new Thickness(0, Math.Max(0, start.Y), Math.Max(0, surface.ActualWidth - end.X), 0);
        }

        static readonly int[] CaptionButtonHits = { 8, 9, 20 }; // HTMINBUTTON, HTMAXBUTTON, HTCLOSE

        void CaptionButtonHover(IntPtr hwnd, int hit)
        {
            int button = Array.IndexOf(CaptionButtonHits, hit);
            int previous = Array.IndexOf(CaptionButtonHits, hoveredCaptionButton);
            if (button == previous) return;
            hoveredCaptionButton = button < 0 ? 0 : hit;
            var buttons = Find<UniformGrid>("CaptionButtons");
            if (previous >= 0)
            {
                var face = (Border)buttons.Children[previous];
                face.ClearValue(Border.BackgroundProperty);
                ((TextBlock)face.Child).ClearValue(TextBlock.ForegroundProperty);
            }
            if (button < 0) return;
            var hover = (Border)buttons.Children[button];
            if (hit == CaptionButtonHits[2])
            {
                hover.Background = Brushes.Firebrick;
                ((TextBlock)hover.Child).Foreground = Brushes.White;
            }
            else hover.SetResourceReference(Border.BackgroundProperty, "CaptionHover");
            const int TME_LEAVE = 2, TME_NONCLIENT = 16;
            var tracking = new MouseTracking { Size = Marshal.SizeOf(typeof(MouseTracking)), Flags = TME_LEAVE | TME_NONCLIENT, Window = hwnd };
            TrackMouseEvent(ref tracking);
        }

        void UpdateCaption(IntPtr hwnd)
        {
            if (hwnd == IntPtr.Zero) return;
            int immersiveDarkMode = dark ? 1 : 0;
            DwmSetWindowAttribute(hwnd, 20, ref immersiveDarkMode, sizeof(int));
            if (WindowChrome.GetWindowChrome(Window) == null) SetCaptionColor(hwnd, 35, "Canvas");
            else
            {
                int systemCaption = -1;
                DwmSetWindowAttribute(hwnd, 35, ref systemCaption, sizeof(int));
            }
            SetCaptionColor(hwnd, 36, "Ink");
        }

        void SetCaptionColor(IntPtr hwnd, int attribute, string brush)
        {
            var color = (Color)((SolidColorBrush)Window.Resources[brush]).GetAnimationBaseValue(SolidColorBrush.ColorProperty);
            int colorRef = color.R | (color.G << 8) | (color.B << 16);
            DwmSetWindowAttribute(hwnd, attribute, ref colorRef, sizeof(int));
        }

        void Preview()
        {
            var panel = Find<WrapPanel>("Preview");
            var selected = (string)font.SelectedItem ?? Preferences.DefaultCandidateFont;
            var weight = FontWeights.Normal;
            if (selected == Preferences.DefaultCandidateFont) weight = FontWeights.Light;
            else if (selected == MediumCandidateFont) weight = FontWeights.Medium;
            var family = new FontFamily(weight == FontWeights.Normal ? selected : "Noto Sans SC");
            int points = (int)(fontSize.SelectedItem ?? Preferences.DefaultCandidateFontSize);
            double size = points * (96.0 / 72);
            var reading = Find<TextBlock>("PreviewReading");
            reading.FontFamily = family;
            reading.FontWeight = weight;
            reading.FontSize = size;
            var chrome = CurrentPlugin == null ? new ThemeChrome() : CurrentPlugin.Chrome;
            bool hasPrompt = chrome.Prompt.Length != 0;
            var prompt = Find<TextBlock>("HeaderPreviewPrompt");
            var status = Find<TextBlock>("HeaderPreviewStatus");
            var cursor = Find<TextBlock>("HeaderPreviewCursor");
            prompt.Visibility = status.Visibility = cursor.Visibility =
                hasPrompt ? Visibility.Visible : Visibility.Collapsed;
            prompt.Text = chrome.Prompt;
            prompt.FontSize = cursor.FontSize = size;
            status.FontSize = size * 0.75;
            cursor.Text = dark ? "\u2588" : "_";
            reading.SetResourceReference(TextBlock.ForegroundProperty, hasPrompt ? "Ink" : "Soft");
            panel.Children.Clear();
            bool horizontal = Checked("Horizontal");
            UpdateLayoutLabels();
            panel.Orientation = horizontal ? Orientation.Horizontal : Orientation.Vertical;
            int lineCount = (int)(lines.SelectedItem ?? 1);
            int total = (int)(count.SelectedItem ?? 5) * (lineCount > 1 ? lineCount : 1);
            const string digits = "1234567890";
            Func<int, Border> item = i => {
                var text = new TextBlock { FontFamily = family, FontWeight = weight, FontSize = size };
                var number = new Run(i < digits.Length ? digits[i].ToString() : "\u2007") {
                    FontSize = size * 0.75
                };
                if (hasPrompt) number.FontFamily = prompt.FontFamily;
                number.SetResourceReference(TextElement.ForegroundProperty, "Soft");
                text.Inlines.Add(number);
                text.Inlines.Add(new Run("  " + Samples[i]));
                var border = new Border {
                    CornerRadius = new CornerRadius(chrome.AccentSelection && i == 0 ? 1 : 6),
                    Padding = new Thickness(7, 4, 7, 4),
                    Child = text
                };
                if (i == 0)
                {
                    if (chrome.AccentSelection)
                    {
                        border.SetResourceReference(Border.BackgroundProperty, "Accent");
                        text.SetResourceReference(TextBlock.ForegroundProperty, "OnAccent");
                        number.SetResourceReference(TextElement.ForegroundProperty, "OnAccent");
                    }
                    else
                    {
                        border.SetResourceReference(Border.BackgroundProperty, "Tint");
                    }
                }
                return border;
            };
            if (lineCount <= 1)
            {
                for (int i = 0; i < total; ++i) panel.Children.Add(item(i));
                return;
            }
            int columns = horizontal ? (total + lineCount - 1) / lineCount : lineCount;
            int rows = (total + columns - 1) / columns;
            var grid = new Grid();
            for (int i = 0; i < columns; ++i) grid.ColumnDefinitions.Add(new ColumnDefinition());
            for (int i = 0; i < rows; ++i) grid.RowDefinitions.Add(new RowDefinition());
            for (int i = 0; i < total; ++i)
            {
                var child = item(i);
                Grid.SetColumn(child, horizontal ? i % columns : i / rows);
                Grid.SetRow(child, horizontal ? i / columns : i % rows);
                grid.Children.Add(child);
            }
            panel.Children.Add(grid);
        }

        void UpdateLayoutLabels()
        {
            bool horizontal = Checked("Horizontal");
            bool multiple = (int)(lines.SelectedItem ?? 1) > 1;
            string linesLabel = horizontal ? "UiLinesRows" : "UiLinesColumns";
            string countLabel = multiple ? (horizontal ? "UiCountRows" : "UiCountColumns") : "UiCount";
            Find<TextBlock>("LinesLabel").SetResourceReference(TextBlock.TextProperty, linesLabel);
            Find<TextBlock>("CountLabel").SetResourceReference(TextBlock.TextProperty, countLabel);
            lines.SetResourceReference(AutomationProperties.NameProperty, linesLabel);
            count.SetResourceReference(AutomationProperties.NameProperty, countLabel);
        }

        bool appearanceEdited;

        void WatchAppearance(CheckBox box)
        {
            box.Checked += delegate { ApplyAppearance(); };
            box.Unchecked += delegate { ApplyAppearance(); };
        }

        void ApplyAppearance()
        {
            RefreshThemePreferences();
            appearanceEdited = true;
            WriteLiveAppearance(ReadAppearance());
        }

        bool WriteLiveAppearance(Preferences options)
        {
            try {
                options.WriteAppearance(directory);
                return true;
            }
            catch (Exception ex) {
                Find<DockPanel>("SaveStatus").Visibility = Visibility.Visible;
                status.Text = Label("Failed") + " (" + ex.GetBaseException().Message + ")";
                return false;
            }
        }

        Preferences ReadAppearance()
        {
            // Unopened sections have no controls or edits. Preserve their loaded values.
            var options = initialSettings.Copy();
            options.UiLanguage = SelectedLanguage;
            options.Theme = SelectedTheme;
            options.ColorSeed = colorSeed;
            options.EffectSeed = effectSeed;
            if (colorSeed == 0) options.ColorScheme = activeColor;
            if (effectChanged) {
                options.EffectId = effectSeed > 0 ? "" : activeEffect;
            }
            options.ThemeOptions = new Dictionary<string, Dictionary<string, string>>(StringComparer.OrdinalIgnoreCase);
            foreach (var kv in themeOptions)
                options.ThemeOptions[kv.Key] = new Dictionary<string, string>(kv.Value, StringComparer.OrdinalIgnoreCase);
            if (sections.ContainsKey("CandidateWindow")) {
                options.PageSize = (int)(count.SelectedItem ?? 5);
                options.CandidateLines = (int)(lines.SelectedItem ?? 1);
                options.CandidateFont = (string)font.SelectedItem;
                options.CandidateFontSize = (int)(fontSize.SelectedItem ?? Preferences.DefaultCandidateFontSize);
                options.Horizontal = Checked("Horizontal");
            }
            if (sections.ContainsKey("Candidates")) options.Emoji = Checked("Emoji");
            if (sections.ContainsKey("Voice")) {
                options.VoiceOverlayPosition = (string)Find<ComboBox>("VoiceOverlayPosition").SelectedValue ?? "bottom";
                options.VoiceShowPreview = Checked("VoiceShowPreview");
            }
            if (sections.ContainsKey("Immersive")) {
                options.ImmersiveEnabled = Checked("ImmersiveEnabled");
                options.ImmersiveFont = Preferences.NormalizeImmersiveFont((string)immersiveFont.SelectedItem);
                options.ImmersiveFontSize = Preferences.NormalizeImmersiveFontSize(
                    (int)(immersiveFontSize.SelectedItem ?? Preferences.DefaultImmersiveFontSize));
            }
            return options;
        }

        Preferences ReadOptions(out string[] removedWords)
        {
            removedWords = new string[0];
            var options = ReadAppearance();
            options.AppInputModes = appInputRules.ToDictionary(rule => rule.Name, rule => rule.Mode, StringComparer.OrdinalIgnoreCase);
            if (sections.ContainsKey("Input")) {
                string selectedHotkey = (string)(Find<ComboBox>("Hotkey").SelectedItem ?? Preferences.DefaultSwitchKey);
                if (!String.IsNullOrEmpty(initialSettings.CustomHotkey) && selectedHotkey == initialSettings.CustomHotkey) {
                    options.Hotkey = initialSettings.Hotkey;
                    options.CustomHotkey = initialSettings.CustomHotkey;
                } else {
                    options.Hotkey = selectedHotkey;
                    options.CustomHotkey = "";
                }
                options.DefaultInputLanguage = SelectedTag(Find<ListBox>("DefaultInputLanguage"));
            }
            if (sections.ContainsKey("Candidates")) {
                options.PrevPage = Find<ComboBox>("PrevPage").Text.Trim();
                options.NextPage = Find<ComboBox>("NextPage").Text.Trim();
                options.Association = Checked("Association");
                options.NumericAssociation = Checked("NumericAssociation");
                options.PersonalLearning = Checked("PersonalLearning");
                options.JapaneseDirectSelect = Checked("JapaneseDirectSelect");
                options.VvRawMode = Checked("VvRawMode");
                options.ContinuousPunctuation = Checked("ContinuousPunctuation");
                options.ChineseDirectSymbols = Checked("ChineseDirectSymbols");
                options.JapaneseDirectSymbols = Checked("JapaneseDirectSymbols");
                options.AutoPairSymbols = Checked("AutoPairSymbols");
                options.CandidateRerank = Checked("CandidateRerank");
            }
            if (sections.ContainsKey("Fuzzy")) {
                options.Retroflex = Checked("Retroflex");
                options.Nasal = Checked("Nasal");
                options.InitialNL = Checked("InitialNL");
                options.JapaneseFuzzyVoicing = Checked("JapaneseFuzzyVoicing");
                options.JapaneseFuzzyLongVowel = Checked("JapaneseFuzzyLongVowel");
                options.JapaneseFuzzyGeminate = Checked("JapaneseFuzzyGeminate");
                options.JapaneseFuzzyYoon = Checked("JapaneseFuzzyYoon");
            }
            if (sections.ContainsKey("Words")) options.CustomWords = ReadWordDraft(out removedWords);
            if (sections.ContainsKey("Voice")) ReadVoiceOptions(options);
            return options;
        }

        async void OnClosing(object sender, CancelEventArgs e)
        {
            if (allowClose) return;
            var save = SavePendingChanges();
            if (save.Status == TaskStatus.RanToCompletion) {
                e.Cancel = !save.Result;
                return;
            }
            e.Cancel = true;
            if (!await save) return;
            allowClose = true;
            await Window.Dispatcher.InvokeAsync(Window.Close);
        }

        async Task<bool> SavePendingChanges()
        {
            if (saving || importing || voiceDownloading || voiceImporting) return false;
            RefreshThemePreferences();
            string[] removedWords;
            var options = ReadOptions(out removedWords);
            bool saveProfile = Profile.Serialize(options) != Profile.Serialize(initialSettings) || Profile.HasPendingDeployment(directory);
            if (!saveProfile && removedWords.Length == 0) return true;

            bool saved = false;
            saving = true;
            Find<DockPanel>("SaveStatus").Visibility = Visibility.Visible;
            var discard = Find<Button>("Discard");
            var progress = Find<ProgressBar>("SaveProgress");
            discard.Visibility = Visibility.Collapsed;
            // Show text immediately, but don't flash an animation for quick saves.
            var showProgress = new DispatcherTimer(DispatcherPriority.Background, Window.Dispatcher) {
                Interval = TimeSpan.FromMilliseconds(700)
            };
            showProgress.Tick += delegate {
                showProgress.Stop();
                if (SystemParameters.ClientAreaAnimation) progress.Visibility = Visibility.Visible;
            };
            LockFields(true);
            try
            {
                status.Text = Label("Saving");
                showProgress.Start();
                string missing = Label("Missing"), incomplete = Label("IndexIncomplete");
                await Task.Run(() => {
                    if (saveProfile) Profile.Save(directory, options, full => {
                        Window.Dispatcher.Invoke(() => status.Text = Label("Working"));
                        Deploy(missing, incomplete, full);
                    }, initialSettings.CustomWords, colorEdited);
                    if (removedWords.Length != 0) WithWordEngine(manage => {
                        foreach (var group in removedWords.GroupBy(key => key.Substring(0, key.IndexOf('\t')))) {
                            var entries = group.Select(key => key.Substring(group.Key.Length + 1)).ToArray();
                            if (!pagedWordManagement) {
                                foreach (var entry in entries) manage(group.Key, "delete\t" + entry);
                                continue;
                            }
                            for (int i = 0; i < entries.Length; i += 64)
                                manage(group.Key, "delete_batch\n" + String.Join("\n", entries, i, Math.Min(64, entries.Length - i)));
                        }
                    });
                });
                saved = true;
                return true;
            }
            catch (DeploymentBusyException) { status.Text = Label("DeploymentBusy"); }
            catch (PageKeyFormatException) {
                status.Text = Label("InvalidPageKeys");
                Find<ListBox>("Navigation").SelectedValue = "Candidates";
                Find<ScrollViewer>("Scroller").ScrollToBottom();
            }
            catch (CustomWordFormatException) {
                status.Text = Label("InvalidWords");
                Find<ListBox>("Navigation").SelectedValue = "Words";
            }
            catch (Exception ex) { status.Text = Label("Failed") + " (" + ex.GetBaseException().Message + ")"; }
            finally {
                showProgress.Stop();
                progress.Visibility = Visibility.Collapsed;
                saving = false;
                if (!allowClose) {
                    if (!saved && appearanceEdited) WriteLiveAppearance(ReadAppearance());
                    LockFields(false);
                    discard.Visibility = Visibility.Visible;
                }
            }
            return false;
        }

        void LockFields(bool locked)
        {
            // The status line stays outside the disabled fields.
            foreach (string name in new[] { "Navigation", "Fields" })
                Find<FrameworkElement>(name).IsEnabled = !locked;
        }

        void Deploy(string missing, string incomplete, bool full)
        {
            // The installer registers FinputEngine.exe beside this program, and both
            // of them use the profile directory next to them. Keep accepting the old
            // broker.exe name while an upgraded installation is being migrated.
            string installDirectory = Path.GetDirectoryName(directory);
            string broker = Path.Combine(installDirectory, "FinputEngine.exe");
            if (!File.Exists(broker)) broker = Path.Combine(installDirectory, "broker.exe");
            if (!File.Exists(broker))
                throw new InvalidOperationException(missing);
            try { IndexCache.Deploy(directory, broker, false, false, full); }
            catch (IncompleteException) { throw new IOException(incomplete); }
        }

        string UiLangCode { get { return JapaneseUI ? "ja" : "zh"; } }

        Brush CreatePluginSwatchBrush(ThemePlugin plugin, bool isDark)
        {
            var converter = new BrushConverter();
            string[] stops = isDark ? (plugin.SwatchDark ?? plugin.SwatchLight) : (plugin.SwatchLight ?? plugin.SwatchDark);
            if (stops != null && stops.Length >= 2)
                return CreateGradient(new Point(0, 0), new Point(1, 1), stops);
            if (stops != null && stops.Length == 1)
                return (Brush)converter.ConvertFromString(stops[0]);
            var pal = plugin.ResolvePalette(isDark);
            string accent;
            if (pal.TryGetValue("Accent", out accent) && ThemeManager.IsValidHexColor(accent))
                return (Brush)converter.ConvertFromString(accent);
            return (Brush)converter.ConvertFromString("#195F48");
        }

        Canvas CreatePluginIcon(ThemePlugin plugin, bool isDark)
        {
            var canvas = new Canvas { Width = 18, Height = 18 };
            if (plugin.Icon != null && plugin.Icon.Count > 0)
            {
                var converter = new BrushConverter();
                foreach (var sh in plugin.Icon)
                {
                    Brush fill = !String.IsNullOrEmpty(sh.Fill) ? (Brush)converter.ConvertFromString(sh.Fill) : null;
                    Brush stroke = !String.IsNullOrEmpty(sh.Stroke) ? (Brush)converter.ConvertFromString(sh.Stroke) : null;
                    if (!String.IsNullOrEmpty(sh.Path))
                    {
                        try
                        {
                            var p = new System.Windows.Shapes.Path {
                                Data = Geometry.Parse(sh.Path),
                                Fill = fill,
                                Stroke = stroke,
                                StrokeThickness = sh.StrokeWidth,
                                StrokeLineJoin = PenLineJoin.Round,
                                StrokeStartLineCap = PenLineCap.Round,
                                StrokeEndLineCap = PenLineCap.Round
                            };
                            canvas.Children.Add(p);
                        }
                        catch { }
                    }
                    else if (sh.Ellipse != null && sh.Ellipse.Length == 4)
                    {
                        var el = new System.Windows.Shapes.Ellipse {
                            Width = Math.Max(0, sh.Ellipse[2]),
                            Height = Math.Max(0, sh.Ellipse[3]),
                            Fill = fill,
                            Stroke = stroke,
                            StrokeThickness = sh.StrokeWidth
                        };
                        Canvas.SetLeft(el, sh.Ellipse[0]);
                        Canvas.SetTop(el, sh.Ellipse[1]);
                        canvas.Children.Add(el);
                    }
                }
                if (canvas.Children.Count > 0) return canvas;
            }
            var star = new System.Windows.Shapes.Path {
                Data = Geometry.Parse("M9,1.5 L11.1,6.8 L16.5,9 L11.1,11.2 L9,16.5 L6.9,11.2 L1.5,9 L6.9,6.8 Z"),
                Fill = CreatePluginSwatchBrush(plugin, isDark)
            };
            canvas.Children.Add(star);
            return canvas;
        }

        void RebuildPluginSwatches()
        {
            if (colorScheme == null || effects == null || themeCatalog == null) return;
            rebuildingPluginChoices = true;
            try
            {
                // Remove previously injected plugin items (marked via Uid="PluginItem")
                for (int i = colorScheme.Items.Count - 1; i >= 0; --i)
                {
                    var li = colorScheme.Items[i] as ListBoxItem;
                    if (li != null && li.Uid == "PluginItem") colorScheme.Items.RemoveAt(i);
                }
                for (int i = effects.Items.Count - 1; i >= 0; --i)
                {
                    var li = effects.Items[i] as ListBoxItem;
                    if (li != null && li.Uid == "PluginItem") effects.Items.RemoveAt(i);
                }

                int colorInsert = Math.Max(0, colorScheme.Items.Count - 1); // before "Random"
                foreach (var plugin in themeCatalog.Themes)
                {
                    if (Preferences.ColorSchemes.Contains(plugin.Id)) continue;
                    var dot = new System.Windows.Shapes.Ellipse {
                        Width = 14, Height = 14,
                        Fill = CreatePluginSwatchBrush(plugin, dark)
                    };
                    var item = new ListBoxItem {
                        Uid = "PluginItem",
                        Tag = plugin.Id,
                        Content = dot,
                        ToolTip = plugin.GetName(UiLangCode)
                    };
                    AutomationProperties.SetName(item, plugin.GetName(UiLangCode));
                    item.PreviewMouseLeftButtonDown += (sender, e) => {
                        if (!item.IsSelected) return;
                        SelectRandomizable(colorScheme);
                        e.Handled = true;
                    };
                    colorScheme.Items.Insert(colorInsert++, item);
                }

                int effInsert = Math.Max(0, effects.Items.Count - 1); // before "Random"
                foreach (var plugin in themeCatalog.Effects)
                {
                    string desc = plugin.GetDescription(UiLangCode);
                    string name = plugin.GetName(UiLangCode);
                    var item = new ListBoxItem {
                        Uid = "PluginItem",
                        Tag = plugin.Id,
                        Content = CreatePluginIcon(plugin, dark),
                        ToolTip = !String.IsNullOrWhiteSpace(desc) ? desc : name
                    };
                    AutomationProperties.SetName(item, name);
                    item.PreviewMouseLeftButtonDown += (sender, e) => {
                        if (!item.IsSelected) return;
                        SelectRandomizable(effects);
                        e.Handled = true;
                    };
                    effects.Items.Insert(effInsert++, item);
                }
                colorScheme.SelectedValue = colorSeed > 0 ? "Random" : activeColor;
                effects.SelectedValue = effectSeed > 0 ? "Random" : activeEffect;
            }
            finally
            {
                rebuildingPluginChoices = false;
            }
        }

        void RefreshCustomSwatchBrushes()
        {
            if (colorScheme == null || themeCatalog == null) return;
            foreach (object obj in colorScheme.Items)
            {
                var li = obj as ListBoxItem;
                if (li == null || li.Uid != "PluginItem") continue;
                var plugin = themeCatalog.FindTheme(li.Tag as string);
                var dot = li.Content as System.Windows.Shapes.Ellipse;
                if (plugin != null && dot != null)
                    dot.Fill = CreatePluginSwatchBrush(plugin, dark);
            }
        }

        string GetPluginOptionValue(ThemePlugin plugin, ThemeOptionDef opt)
        {
            if (plugin == null || opt == null) return "";
            Dictionary<string, string> saved;
            themeOptions.TryGetValue(plugin.Id, out saved);
            return opt.Value(saved);
        }

        void SetPluginOptionValue(ThemePlugin plugin, ThemeOptionDef opt, string value)
        {
            if (plugin == null || opt == null) return;
            Dictionary<string, string> saved;
            if (!themeOptions.TryGetValue(plugin.Id, out saved))
            {
                saved = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
                themeOptions[plugin.Id] = saved;
            }
            saved[opt.Key] = value ?? "";
            if (opt.DoubleClick != "")
            {
                // Candidate-window actions may arrive before the settings window closes.
                try
                {
                    if (!Profile.SaveThemeOption(directory, plugin.Id, opt.Key, saved[opt.Key]))
                        throw new TimeoutException();
                }
                catch (Exception ex)
                {
                    Find<DockPanel>("SaveStatus").Visibility = Visibility.Visible;
                    status.Text = Label("Failed") + " (" + ex.GetBaseException().Message + ")";
                }
            }
            UpdateEffectLabel();
            UpdateTheme();
            ApplyAppearance();
        }

        void RebuildThemeOptionsPanel()
        {
            var section = Find<StackPanel>("ThemeOptionsSection");
            var host = Find<StackPanel>("ThemeOptionsHost");
            if (section == null || host == null || themeCatalog == null) return;
            host.Children.Clear();
            var activePlugins = new List<ThemePlugin>();
            var tp = themeCatalog.FindTheme(activeColor);
            if (tp != null && tp.Options.Count > 0) activePlugins.Add(tp);
            var ep = themeCatalog.FindEffect(activeEffect);
            if (ep != null && ep.Options.Count > 0) activePlugins.Add(ep);
            if (activePlugins.Count == 0)
            {
                section.Visibility = Visibility.Collapsed;
                return;
            }
            section.Visibility = Visibility.Visible;
            bool firstRow = true;
            foreach (var plugin in activePlugins)
            {
                foreach (var opt in plugin.Options)
                {
                    if (!firstRow)
                    {
                        var sep = new Border { Height = 1 };
                        sep.SetResourceReference(Border.BackgroundProperty, "Line");
                        host.Children.Add(sep);
                    }
                    firstRow = false;
                    var row = new DockPanel { Margin = new Thickness(0, 10, 0, 10) };
                    string current = GetPluginOptionValue(plugin, opt);
                    if (opt.Type == "bool")
                    {
                        var cb = new CheckBox {
                            VerticalAlignment = VerticalAlignment.Center,
                            IsChecked = current == "1" || String.Equals(current, "true", StringComparison.OrdinalIgnoreCase)
                        };
                        DockPanel.SetDock(cb, Dock.Right);
                        var pCap = plugin; var oCap = opt;
                        cb.Checked += delegate { SetPluginOptionValue(pCap, oCap, "1"); };
                        cb.Unchecked += delegate { SetPluginOptionValue(pCap, oCap, "0"); };
                        row.Children.Add(cb);
                    }
                    else if (opt.Type == "range")
                    {
                        double num = opt.Min;
                        Double.TryParse(current, System.Globalization.NumberStyles.Float,
                            System.Globalization.CultureInfo.InvariantCulture, out num);
                        var panel = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Center };
                        DockPanel.SetDock(panel, Dock.Right);
                        var valText = new TextBlock {
                            Text = num.ToString("0.##", System.Globalization.CultureInfo.InvariantCulture),
                            Width = 38, TextAlignment = TextAlignment.Right, Margin = new Thickness(0, 0, 8, 0)
                        };
                        valText.SetResourceReference(TextBlock.ForegroundProperty, "Soft");
                        var slider = new Slider {
                            Width = 150, Minimum = opt.Min, Maximum = opt.Max,
                            TickFrequency = opt.Step > 0 ? opt.Step : 0.1, IsSnapToTickEnabled = opt.Step > 0,
                            Value = Math.Max(opt.Min, Math.Min(opt.Max, num)),
                            VerticalAlignment = VerticalAlignment.Center
                        };
                        var pCap = plugin; var oCap = opt;
                        slider.ValueChanged += delegate {
                            string formatted = slider.Value.ToString("0.##", System.Globalization.CultureInfo.InvariantCulture);
                            valText.Text = formatted;
                            SetPluginOptionValue(pCap, oCap, formatted);
                        };
                        panel.Children.Add(valText);
                        panel.Children.Add(slider);
                        row.Children.Add(panel);
                    }
                    else if (opt.Type == "select" && opt.Choices.Count > 0)
                    {
                        var combo = new ComboBox { Width = 170, Padding = new Thickness(8, 4, 8, 4) };
                        DockPanel.SetDock(combo, Dock.Right);
                        int selIdx = 0;
                        for (int i = 0; i < opt.Choices.Count; ++i)
                        {
                            var choice = opt.Choices[i];
                            combo.Items.Add(new ComboBoxItem {
                                Tag = choice.Value,
                                Content = ThemePlugin.PickLocalized(choice.Label, UiLangCode, choice.Value)
                            });
                            if (String.Equals(choice.Value, current, StringComparison.OrdinalIgnoreCase)) selIdx = i;
                        }
                        combo.SelectedIndex = selIdx;
                        var pCap = plugin; var oCap = opt;
                        combo.SelectionChanged += delegate {
                            var ci = combo.SelectedItem as ComboBoxItem;
                            if (ci != null) SetPluginOptionValue(pCap, oCap, ci.Tag as string ?? "");
                        };
                        row.Children.Add(combo);
                    }
                    row.Children.Add(new TextBlock {
                        Text = opt.GetLabel(UiLangCode),
                        FontWeight = FontWeights.Medium,
                        VerticalAlignment = VerticalAlignment.Center
                    });
                    host.Children.Add(row);
                }
            }
        }

        static Canvas CreateButtonVectorIcon(string geometry, double size = 14, double thickness = 1.35)
        {
            var path = new System.Windows.Shapes.Path {
                Data = Geometry.Parse(geometry),
                StrokeThickness = thickness,
                StrokeStartLineCap = PenLineCap.Round,
                StrokeEndLineCap = PenLineCap.Round,
                StrokeLineJoin = PenLineJoin.Round
            };
            path.SetBinding(System.Windows.Shapes.Shape.StrokeProperty, new System.Windows.Data.Binding("Foreground") {
                RelativeSource = new System.Windows.Data.RelativeSource(
                    System.Windows.Data.RelativeSourceMode.FindAncestor, typeof(Button), 1)
            });
            var canvas = new Canvas { Width = size, Height = size };
            canvas.Children.Add(path);
            return canvas;
        }

        void RebuildUserPluginsList()
        {
            var list = Find<StackPanel>("UserPluginsList");
            var emptyHint = Find<FrameworkElement>("NoUserPluginsHint");
            if (list == null || emptyHint == null || themeCatalog == null) return;
            list.Children.Clear();
            var userPlugins = themeCatalog.Themes.Where(p => !p.IsBuiltIn)
                .Concat(themeCatalog.Effects.Where(p => !p.IsBuiltIn)).ToList();
            emptyHint.Visibility = userPlugins.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
            var iconBtnStyle = Window.TryFindResource("HeaderIconButton") as Style;
            var dangerBtnStyle = Window.TryFindResource("HeaderDangerIconButton") as Style;
            for (int i = 0; i < userPlugins.Count; ++i)
            {
                var plugin = userPlugins[i];
                if (i > 0)
                {
                    var sep = new Border { Height = 1 };
                    sep.SetResourceReference(Border.BackgroundProperty, "Line");
                    list.Children.Add(sep);
                }
                var row = new DockPanel { Margin = new Thickness(0, 10, 0, 10) };
                var actions = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Center };
                DockPanel.SetDock(actions, Dock.Right);

                string exportLabel = Label("ThemeExport");
                var exportBtn = new Button {
                    Style = iconBtnStyle,
                    ToolTip = exportLabel,
                    Margin = new Thickness(0, 0, 6, 0),
                    Content = CreateButtonVectorIcon("M7,8.8 V2.2 M4.5,4.7 L7,2.2 9.5,4.7 M2.5,9.2 V11 A1,1 0 0 0 3.5,12 H10.5 A1,1 0 0 0 11.5,11 V9.2")
                };
                System.Windows.Automation.AutomationProperties.SetName(exportBtn, exportLabel);
                var pCap = plugin;
                exportBtn.Click += delegate { ExportThemePlugin(pCap); };
                actions.Children.Add(exportBtn);

                string removeLabel = Label("ThemeRemove");
                var removeBtn = new Button {
                    Style = dangerBtnStyle,
                    ToolTip = removeLabel,
                    Content = CreateButtonVectorIcon("M2.5,4 H11.5 M5.2,4 V2.8 A0.7,0.7 0 0 1 5.9,2.1 H8.1 A0.7,0.7 0 0 1 8.8,2.8 V4 M3.8,4 L4.4,11.6 A0.9,0.9 0 0 0 5.3,12.4 H8.7 A0.9,0.9 0 0 0 9.6,11.6 L10.2,4 M5.8,6.4 V10 M8.2,6.4 V10")
                };
                System.Windows.Automation.AutomationProperties.SetName(removeBtn, removeLabel);
                removeBtn.Click += delegate { RemoveThemePlugin(pCap); };
                actions.Children.Add(removeBtn);
                row.Children.Add(actions);

                var swatch = new System.Windows.Shapes.Ellipse {
                    Width = 14, Height = 14,
                    Fill = CreatePluginSwatchBrush(plugin, dark),
                    StrokeThickness = 1,
                    Margin = new Thickness(0, 0, 11, 0),
                    VerticalAlignment = VerticalAlignment.Center
                };
                swatch.SetResourceReference(System.Windows.Shapes.Shape.StrokeProperty, "Line");
                DockPanel.SetDock(swatch, Dock.Left);
                row.Children.Add(swatch);

                var info = new StackPanel { VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(0, 0, 10, 0) };
                var titleRow = new WrapPanel { Orientation = Orientation.Horizontal };
                titleRow.Children.Add(new TextBlock {
                    Text = plugin.GetName(UiLangCode),
                    FontWeight = FontWeights.Medium,
                    VerticalAlignment = VerticalAlignment.Center
                });
                var kindBadge = new Border {
                    CornerRadius = new CornerRadius(4),
                    Padding = new Thickness(6, 1, 6, 1),
                    Margin = new Thickness(8, 0, 0, 0),
                    VerticalAlignment = VerticalAlignment.Center
                };
                kindBadge.SetResourceReference(Border.BackgroundProperty, "Tint");
                var kindTb = new TextBlock {
                    Text = plugin.IsEffect ? Label("ThemeKindEffect") : Label("ThemeKindTheme"),
                    FontSize = 11
                };
                kindTb.SetResourceReference(TextBlock.ForegroundProperty, "Soft");
                kindBadge.Child = kindTb;
                titleRow.Children.Add(kindBadge);
                if (!String.IsNullOrWhiteSpace(plugin.Version))
                {
                    var verTb = new TextBlock {
                        Text = "v" + plugin.Version,
                        FontSize = 11.5,
                        Margin = new Thickness(6, 0, 0, 0),
                        VerticalAlignment = VerticalAlignment.Center
                    };
                    verTb.SetResourceReference(TextBlock.ForegroundProperty, "Soft");
                    titleRow.Children.Add(verTb);
                }
                info.Children.Add(titleRow);

                string desc = plugin.GetDescription(UiLangCode);
                string subLine = String.IsNullOrWhiteSpace(desc)
                    ? (plugin.Author ?? "")
                    : (String.IsNullOrWhiteSpace(plugin.Author) ? desc : desc + " · " + plugin.Author);
                if (!String.IsNullOrWhiteSpace(subLine))
                {
                    var sub = new TextBlock {
                        Text = subLine,
                        FontSize = 12,
                        Margin = new Thickness(0, 2, 0, 0),
                        TextTrimming = TextTrimming.CharacterEllipsis
                    };
                    sub.SetResourceReference(TextBlock.ForegroundProperty, "Soft");
                    info.Children.Add(sub);
                }
                row.Children.Add(info);
                list.Children.Add(row);
            }
        }

        void UpdateThemeDiagnostics()
        {
            var border = Find<Border>("ThemeDiagnosticsBorder");
            var text = Find<TextBlock>("ThemeDiagnosticsText");
            if (border == null || text == null) return;
            var msgs = new List<string>();
            if (themeCatalog != null)
            {
                foreach (var b in themeCatalog.Broken)
                    msgs.Add(b.Id + ": " + b.Error);
            }
            if (!String.IsNullOrEmpty(lastPluginRuntimeError))
                msgs.Add(lastPluginRuntimeError);
            if (msgs.Count == 0)
            {
                border.Visibility = Visibility.Collapsed;
                text.Text = "";
            }
            else
            {
                border.Visibility = Visibility.Visible;
                text.Text = String.Join("\n", msgs);
            }
        }

        void ImportThemeFromDialog()
        {
            var dialog = new OpenFileDialog {
                Filter = "Finput Theme Package (*.finput-theme)|*.finput-theme|ZIP Archive (*.zip)|*.zip",
                Multiselect = false
            };
            if (dialog.ShowDialog(Window) == true)
                InstallThemeFile(dialog.FileName);
        }

        void InstallThemeFile(string path)
        {
            var preview = ThemeManager.ValidateForInstall(path, ReadAppearance());
            if (!preview.Valid || preview.Plugin == null)
            {
                lastPluginRuntimeError = Label("ThemeInstallFailed") + preview.Error;
                UpdateThemeDiagnostics();
                ThemeInstallDialog.ShowError(directory, preview.Error, Window, dark, JapaneseUI, activeColor, CurrentVariant);
                return;
            }

            ThemeValidationResult installed = null;
            var outcome = ThemeInstallDialog.ShowInstall(directory, preview, () => {
                installed = ThemeManager.InstallPackage(directory, path);
                if (!installed.Valid || installed.Plugin == null)
                {
                    lastPluginRuntimeError = Label("ThemeInstallFailed") + installed.Error;
                    UpdateThemeDiagnostics();
                }
                return installed;
            }, Window, dark, JapaneseUI, activeColor, CurrentVariant);

            if (outcome != ThemeInstallOutcome.Installed || installed == null || !installed.Valid || installed.Plugin == null)
                return;

            lastPluginRuntimeError = "";
            if (installed.Plugin.IsEffect)
            {
                effectSeed = 0;
                activeEffect = installed.Plugin.Id;
                effectChanged = true;
            }
            else
            {
                colorSeed = 0;
                activeColor = installed.Plugin.Id;
                colorEdited = true;
            }
            ReloadThemeCatalog(applyLive: true);
        }

        void ExportThemePlugin(ThemePlugin plugin)
        {
            var dialog = new SaveFileDialog {
                Filter = "Finput Theme Package (*.finput-theme)|*.finput-theme",
                FileName = plugin.Id + ThemeManager.PackageExtension
            };
            if (dialog.ShowDialog(Window) != true) return;
            var res = ThemeManager.PackTheme(plugin.Directory, dialog.FileName);
            if (!res.Valid)
            {
                MessageBox.Show(Window, res.Error, "Finput", MessageBoxButton.OK, MessageBoxImage.Warning);
                return;
            }
            status.Text = Label("ThemeExported") + Path.GetFileName(dialog.FileName);
            Find<DockPanel>("SaveStatus").Visibility = Visibility.Visible;
        }

        void RemoveThemePlugin(ThemePlugin plugin)
        {
            ThemeManager.UninstallPlugin(directory, plugin.Id);
            if (String.Equals(activeColor, plugin.Id, StringComparison.OrdinalIgnoreCase))
            {
                activeColor = "Green";
                colorEdited = true;
            }
            if (String.Equals(activeEffect, plugin.Id, StringComparison.OrdinalIgnoreCase))
            {
                activeEffect = "None";
                effectChanged = true;
            }
            ReloadThemeCatalog(applyLive: true);
        }

        void OpenThemesFolder()
        {
            string dir = ThemeManager.UserThemesDir(directory);
            Directory.CreateDirectory(dir);
            StartThemeWatcher();
            Process.Start(new ProcessStartInfo { FileName = dir, UseShellExecute = true });
        }

        void OnWindowDragOver(object sender, DragEventArgs e)
        {
            if (e.Data.GetDataPresent(DataFormats.FileDrop))
            {
                var files = e.Data.GetData(DataFormats.FileDrop) as string[];
                if (files != null && files.Any(f => f.EndsWith(ThemeManager.PackageExtension, StringComparison.OrdinalIgnoreCase)))
                {
                    e.Effects = DragDropEffects.Copy;
                    e.Handled = true;
                    return;
                }
            }
            e.Effects = DragDropEffects.None;
            e.Handled = true;
        }

        void OnWindowDrop(object sender, DragEventArgs e)
        {
            if (!e.Data.GetDataPresent(DataFormats.FileDrop)) return;
            var files = e.Data.GetData(DataFormats.FileDrop) as string[];
            if (files == null) return;
            var pkgs = files.Where(f => f.EndsWith(ThemeManager.PackageExtension, StringComparison.OrdinalIgnoreCase)).ToArray();
            if (pkgs.Length == 0) return;
            e.Handled = true;
            Window.Dispatcher.BeginInvoke(new Action(() => {
                foreach (string file in pkgs)
                    InstallThemeFile(file);
            }));
        }

        void StartThemeWatcher()
        {
            if (themeWatcher != null) return;
            string dir = ThemeManager.UserThemesDir(directory);
            if (!Directory.Exists(dir)) return;
            try
            {
                themeReloadTimer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(250) };
                themeReloadTimer.Tick += delegate {
                    themeReloadTimer.Stop();
                    ReloadThemeCatalog(applyLive: true);
                };
                themeWatcher = new FileSystemWatcher(dir) {
                    IncludeSubdirectories = true,
                    NotifyFilter = NotifyFilters.FileName | NotifyFilters.DirectoryName | NotifyFilters.LastWrite | NotifyFilters.Size,
                    EnableRaisingEvents = true
                };
                FileSystemEventHandler onFs = delegate {
                    Window.Dispatcher.BeginInvoke(new Action(() => {
                        if (themeReloadTimer != null) { themeReloadTimer.Stop(); themeReloadTimer.Start(); }
                    }));
                };
                themeWatcher.Changed += onFs;
                themeWatcher.Created += onFs;
                themeWatcher.Deleted += onFs;
                themeWatcher.Renamed += delegate { onFs(null, null); };
            }
            catch { StopThemeWatcher(); }
        }

        void StopThemeWatcher()
        {
            if (themeReloadTimer != null) { themeReloadTimer.Stop(); themeReloadTimer = null; }
            if (themeWatcher != null)
            {
                try { themeWatcher.EnableRaisingEvents = false; themeWatcher.Dispose(); } catch { }
                themeWatcher = null;
            }
        }

        internal void OpenAppearanceAfterExternalInstall()
        {
            var latest = LoadOptions(directory);
            settingsStamp = Profile.SettingsStamp(directory);
            initialSettings.ColorSeed = colorSeed = latest.ColorSeed;
            initialSettings.EffectSeed = effectSeed = latest.EffectSeed;
            initialSettings.ColorScheme = activeColor = latest.ColorScheme;
            initialSettings.EffectId = latest.EffectId;
            themeCatalog = ThemeManager.LoadCatalog(directory);
            activeEffect = ThemeManager.ResolveEffectiveEffectId(latest, themeCatalog, Preferences.LocalHour, DateTime.Now);
            Find<ListBox>("Navigation").SelectedValue = "Appearance";
            ReloadThemeCatalog(applyLive: false);
        }

        void ReloadThemeCatalog(bool applyLive)
        {
            themeCatalog = ThemeManager.LoadCatalog(directory);
            if (themeCatalog.FindTheme(activeColor) == null) activeColor = "Green";
            if (activeEffect != "None" && themeCatalog.FindEffect(activeEffect) == null)
                activeEffect = "None";
            RebuildPluginSwatches();
            if (colorScheme != null)
            {
                rebuildingPluginChoices = true;
                colorScheme.SelectedValue = colorSeed > 0 ? "Random" : activeColor;
                rebuildingPluginChoices = false;
            }
            if (effects != null)
            {
                rebuildingPluginChoices = true;
                effects.SelectedValue = effectSeed > 0 ? "Random" : activeEffect;
                rebuildingPluginChoices = false;
            }
            UpdateEffectLabel();
            RebuildUserPluginsList();
            RebuildThemeOptionsPanel();
            UpdateThemeDiagnostics();
            UpdateTheme();
            if (applyLive) ApplyAppearance();
        }
    }
}
