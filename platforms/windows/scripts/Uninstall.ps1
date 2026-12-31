param([switch]$Register, [int]$LauncherId)

$ErrorActionPreference = 'Stop'
# Same rule as the installer: Japanese on a Japanese display language, Chinese otherwise.
$japaneseUI = (Get-UICulture).Name -like 'ja*'
function Pick($chinese, $japaneseText) { if ($japaneseUI) { $japaneseText } else { $chinese } }
# Everything the installer deploys outside profile. tests/settings/index-cache.ps1 reads these
# three lines to check that no payload file is left behind. A dictionary that a user added
# to data is not listed and is kept.
$programs = '^(broker(-[0-9a-f]{12})?|register-[0-9a-f]{12}|FinputEngine|FinputRegister|Finput\.Settings|Finput\.Updater)\.exe$|^(tip(32|64)(-[0-9a-f]{12})?|tip64-(x64|arm64)(-[0-9a-f]{12})?|FinputTip(32|64)?(-[0-9]+)?|FinputTheme|rime)\.dll$|^(finput|ja|zh|en|zh-mode)\.ico$'
$tipDlls = '^(tip(32|64)(-[0-9a-f]{12})?|tip64-(x64|arm64)(-[0-9a-f]{12})?|FinputTip(32|64)?(-[0-9]+)?)\.dll$'
$notices = 'LICENSE','THIRD-PARTY-NOTICES','librime-LICENSE','Rime-runtime-LICENSES','GPL-3.0-LICENSE','LGPL-3.0-LICENSE','Native-runtime-LICENSES','CC-BY-4.0-LICENSE','Wanxiang-dictionary-NOTICE','Mozc-LICENSE','Mozc-dictionary-NOTICE','CC-BY-SA-4.0-LICENSE','EDRDG-dictionary-NOTICE','KANJIDIC2-DTD.html','Unicode-LICENSE','ChineseLM-LICENSE','ChineseLM-NOTICE','Shuntelligence-LICENSE','ODbL-1.0-LICENSE'
$dataFiles = 'default.yaml','pinyin.yaml','punctuation.yaml','key_bindings.yaml','finput_zh.dict.yaml','finput_zh_zi.dict.yaml','finput_zh_wanxiang.dict.yaml','finput_zh_it.dict.yaml','finput_en.tsv','finput_zh_prediction.tsv','finput_completion_categories.tsv','finput-ja-v1.bin','finput_japanese.dict.yaml','finput_japanese_symbols.txt','finput-ja-s9.bin','finput-zh-v1.safetensors','finput-zh-rerank-v1.safetensors','finput_zh.schema.yaml','finput_ja.schema.yaml','opencc\t2s.json','opencc\TSPhrases.ocd2','opencc\TSCharacters.ocd2','opencc\s2t.json','opencc\STPhrases.ocd2','opencc\STCharacters.ocd2'
$dataLua = '^lua/(finput_associate|finput_completion|finput_completion_entries|finput_context|finput_digits|finput_emoji|finput_emoji_ja|finput_emoji_zh|finput_en_lexicon|finput_english|finput_ja_correction|finput_ja_lm|finput_ja_mixed|finput_japanese|finput_kana|finput_memory|finput_mixed|finput_model_mark|finput_numeric|finput_punctuation|finput_raw|finput_segments|finput_sentence|finput_special|finput_studio_decode|finput_studio_doc|finput_symbols|finput_typo|finput_user|finput_words|finput_zh_correction|finput_zh_decision|finput_zh_index|finput_zh_lm|finput_zh_mixed|finput_zh_prediction|finput_zh_script)\.lua$'
$dataThemes = '^themes/.+$'
$stockHashFile = 'finput-stock-luna-pinyin.sha256'
$uninstallFiles = 'Finput.Unregister.exe','Uninstall.ps1','Finput.Uninstall.exe'

function Test-StockDictionary([string]$path, [string]$record) {
    if (!(Test-Path -LiteralPath $path -PathType Leaf) -or !(Test-Path -LiteralPath $record -PathType Leaf)) { return $false }
    if ((Get-Item -LiteralPath $path -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) { return $false }
    $expected = [IO.File]::ReadAllText($record).Trim()
    return $expected -match '^[0-9a-f]{64}$' -and
        $expected -eq (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash
}

function Test-RegularDirectory([string]$path) {
    return [IO.Directory]::Exists($path) -and
        !([IO.File]::GetAttributes($path) -band [IO.FileAttributes]::ReparsePoint)
}

function Assert-FinputDataDirectory([string]$path) {
    if (!(Test-RegularDirectory $path)) {
        throw (Pick '安装目录是链接或无法访问，无法清除全部本地数据。' 'インストールフォルダーがリンクであるか、アクセスできないため、ローカルデータをすべて削除できません。')
    }
}

function Remove-FinputTree([IO.FileSystemInfo]$item) {
    # Unlink reparse points without enumerating or changing their targets.
    if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) { $item.Delete(); return }
    if ($item -is [IO.DirectoryInfo]) {
        foreach ($child in $item.GetFileSystemInfos()) { Remove-FinputTree $child }
        $item.Delete()
    } else {
        Remove-Item -LiteralPath $item.FullName -Force
    }
}

function Remove-EmptyDirectory([string]$path) {
    if ((Test-RegularDirectory $path) -and !(Get-ChildItem -LiteralPath $path -Force | Select-Object -First 1)) {
        [IO.Directory]::Delete($path)
    }
}

function Clear-RetiredTipDlls([string]$tempRoot = [IO.Path]::GetTempPath()) {
    if (!(Test-RegularDirectory $tempRoot)) { return }
    foreach ($stale in Get-ChildItem -LiteralPath $tempRoot -Filter 'finput-retired-*.dll' -File -Force -ErrorAction SilentlyContinue) {
        if ($stale.Attributes -band [IO.FileAttributes]::ReparsePoint) { continue }
        try { [IO.File]::Delete($stale.FullName) } catch {}
    }
}

function Remove-TipDll([string]$path, [Collections.Generic.List[string]]$deferred = $null, [string]$tempRoot = [IO.Path]::GetTempPath()) {
    try {
        Remove-Item -LiteralPath $path -Force -ErrorAction Stop
        return
    } catch {
        $err = $_.Exception
        if ($err -is [Management.Automation.ActionPreferenceStopException] -and $err.ErrorRecord) {
            $err = $err.ErrorRecord.Exception
        }
        $err = $err.GetBaseException()
        if ($err -isnot [UnauthorizedAccessException] -and $err -isnot [IO.IOException]) { throw }
    }
    # A TSF text service DLL can stay mapped inside running 32-bit apps (e.g. background
    # office or tray processes) even after Finput is disabled and unregistered. Windows
    # denies deleting a mapped image, but allows renaming it within the same volume so
    # the install directory can still be removed cleanly.
    $moved = $false
    if (Test-RegularDirectory $tempRoot) {
        $srcRoot = [IO.Path]::GetPathRoot([IO.Path]::GetFullPath($path))
        $tmpRoot = [IO.Path]::GetPathRoot([IO.Path]::GetFullPath($tempRoot))
        if ([string]::Equals($srcRoot, $tmpRoot, [StringComparison]::OrdinalIgnoreCase)) {
            $retired = Join-Path $tempRoot ('finput-retired-' + [guid]::NewGuid().ToString('N') + '-' + [IO.Path]::GetFileName($path))
            try {
                [IO.File]::Move($path, $retired)
                $moved = $true
            } catch {}
        }
    }
    if (!$moved -and $null -ne $deferred) {
        $deferred.Add($path)
    }
}

function Remove-FinputLua([string]$path, [string]$packagedDir = $null) {
    if (!(Test-RegularDirectory $path)) { return }
    $retiredStockHashes = @{
        'finput_zh_prediction.lua' = @(
            '898E73D1C0BFDDE5658BF0D882FD3EC0CF974176FD4A46D8FBD7DB41DBE80897',
            '59DCDF7EA30C27D5A373B01BE0ABF5F7F5FE566B5883FF697FF5CB66D6F34F89'
        )
        'finput_completion_entries.lua' = @(
            'F388A0498519328763BED78E112CA08B0A47A7DCFE4D4FE02056C9D611C276D1',
            '7D9909D32BBC96A1CFDDC05B9C8A2EE8742DB94B6116493D2113AE9DB914EA9C',
            '5F68CC6D69859513BFF55C867FB08F2749D5787426117D5329B3CE230A92844E',
            '94BECB6223B9F7B8D94752C06F597A8A5BFA0E078749381CDBEA3AAA0513E140'
        )
    }
    foreach ($file in Get-ChildItem -LiteralPath $path -File -Force) {
        if ($file.Attributes -band [IO.FileAttributes]::ReparsePoint) { continue }
        if ($packagedDir) {
            # In profile\lua, only delete files byte-identical to packaged or known retired stock copies.
            $packaged = Join-Path $packagedDir $file.Name
            $isStock = $false
            if ((Test-Path -LiteralPath $packaged -PathType Leaf) -and
                !((Get-Item -LiteralPath $packaged -Force).Attributes -band [IO.FileAttributes]::ReparsePoint)) {
                $isStock = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash -eq
                    (Get-FileHash -LiteralPath $packaged -Algorithm SHA256).Hash
            } elseif ($retiredStockHashes.ContainsKey($file.Name)) {
                $isStock = $retiredStockHashes[$file.Name] -contains
                    (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash
            }
            if ($isStock) { [IO.File]::Delete($file.FullName) }
        } elseif ("lua/$($file.Name)" -match $dataLua) {
            if ($retiredStockHashes.ContainsKey($file.Name)) {
                if ($retiredStockHashes[$file.Name] -contains
                    (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash) {
                    [IO.File]::Delete($file.FullName)
                }
            } else {
                [IO.File]::Delete($file.FullName)
            }
        }
    }
    Remove-EmptyDirectory $path
}

function Remove-FinputFiles([string]$directory, [bool]$removeAllData, [Collections.Generic.List[string]]$deferred = $null, [string]$tempRoot = [IO.Path]::GetTempPath()) {
    Clear-RetiredTipDlls $tempRoot
    if ($removeAllData) {
        Assert-FinputDataDirectory $directory
        foreach ($item in Get-ChildItem -LiteralPath $directory -Force) {
            # Keep the uninstaller usable if a file is locked and cleanup must be retried.
            if ($item.Name -in $uninstallFiles) { continue }
            if ($item -is [IO.FileInfo] -and !($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -and
                $item.Name -match $tipDlls) {
                Remove-TipDll $item.FullName $deferred $tempRoot
            } else {
                Remove-FinputTree $item
            }
        }
        return
    }

    $qt = Join-Path $directory 'qt-ui'
    if ((Test-RegularDirectory $qt) -and (Test-Path -LiteralPath "$qt\finput-settings.exe")) {
        Remove-FinputTree (Get-Item -LiteralPath $qt -Force)
    }
    foreach ($file in Get-ChildItem -LiteralPath $directory -File -Force) {
        $original = $file.Name -replace '(?:~RF[0-9a-f]+|\.[0-9a-f]{32})\.tmp$', ''
        if ($original -match $programs) {
            if (!($file.Attributes -band [IO.FileAttributes]::ReparsePoint) -and $file.Name -match $tipDlls) {
                Remove-TipDll $file.FullName $deferred $tempRoot
            } else {
                Remove-Item -LiteralPath $file.FullName -Force
            }
        }
    }
    foreach ($name in $notices) { [IO.File]::Delete((Join-Path $directory $name)) }
    $data = Join-Path $directory 'data'
    [IO.File]::Delete((Join-Path $directory 'finput-installed-data.sha256'))
    $stockRecord = Join-Path $directory $stockHashFile

    # Clean profile overrides before deleting data\, so packaged copies in data\
    # can verify that a profile schema or Lua file is an unmodified stock copy.
    $profile = Join-Path $directory 'profile'
    if (Test-RegularDirectory $profile) {
        foreach ($name in 'finput_zh.schema.yaml','finput_ja.schema.yaml') {
            $profileCopy = Join-Path $profile $name
            $packagedCopy = Join-Path $data $name
            if ((Test-Path -LiteralPath $profileCopy -PathType Leaf) -and
                (Test-Path -LiteralPath $packagedCopy -PathType Leaf) -and
                !((Get-Item -LiteralPath $profileCopy -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) -and
                !((Get-Item -LiteralPath $packagedCopy -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) -and
                (Get-FileHash -LiteralPath $profileCopy -Algorithm SHA256).Hash -eq
                    (Get-FileHash -LiteralPath $packagedCopy -Algorithm SHA256).Hash) {
                [IO.File]::Delete($profileCopy)
            }
        }
        foreach ($name in 'finput-index-v1.sha256','finput-index-v2.sha256') {
            [IO.File]::Delete((Join-Path $profile $name))
        }
        $build = Get-Item -LiteralPath (Join-Path $profile 'build') -Force -ErrorAction SilentlyContinue
        if ($build -is [IO.DirectoryInfo]) { Remove-FinputTree $build }
        Remove-FinputLua (Join-Path $profile 'lua') (Join-Path $data 'lua')
        Remove-EmptyDirectory $profile
    }

    if (Test-RegularDirectory $data) {
        $opencc = Join-Path $data 'opencc'
        $hasOpencc = Test-RegularDirectory $opencc
        foreach ($name in $dataFiles) {
            if ($name.StartsWith('opencc\') -and !$hasOpencc) { continue }
            $path = Join-Path $data $name
            [IO.File]::Delete($path)
        }
        # Clean up retired stock Chinese data if present from an older install.
        foreach ($legacyName in 'essay.txt','zh-hant-t-essay-bgw.gram','zh-hans-t-essay-bgw.gram') {
            [IO.File]::Delete((Join-Path $data $legacyName))
        }
        $legacyLuna = Join-Path $data 'luna_pinyin.dict.yaml'
        if (Test-StockDictionary $legacyLuna $stockRecord) { [IO.File]::Delete($legacyLuna) }
        Remove-EmptyDirectory $opencc
        Remove-FinputLua (Join-Path $data 'lua')
        $dataThemesDir = Join-Path $data 'themes'
        if (Test-RegularDirectory $dataThemesDir) { Remove-FinputTree (Get-Item -LiteralPath $dataThemesDir -Force) }
        Remove-EmptyDirectory $data
    }

    [IO.File]::Delete($stockRecord)
}

function Complete-FinputFileRemoval([string]$directory) {
    foreach ($name in $uninstallFiles) {
        [IO.File]::Delete((Join-Path $directory $name))
    }
    Remove-EmptyDirectory $directory
}

function Remove-CompatibilityJunction([string]$legacy, [string]$directory) {
    # Inspect the junction itself, including if it is already dangling. Do
    # not resolve the path: an unrelated link may ultimately reach Finput.
    $item = Get-Item -LiteralPath $legacy -Force -ErrorAction SilentlyContinue
    if (!$item -or $item.LinkType -ne 'Junction') { return }
    $targets = @($item.Target)
    if ($targets.Count -eq 1 -and $targets[0] -and
        [string]::Equals($targets[0].TrimEnd('\'), [IO.Path]::GetFullPath($directory).TrimEnd('\'),
            [StringComparison]::OrdinalIgnoreCase)) {
        [IO.Directory]::Delete($legacy)
    }
}

function Resolve-InstallDestination([string]$scriptPath, [string]$registeredLocation, [string]$defaultDestination) {
    $configured = if ($registeredLocation -and $registeredLocation.Trim()) {
        $registeredLocation.Trim().Trim('"')
    } else {
        $defaultDestination
    }
    $destination = [IO.Path]::GetFullPath($configured).TrimEnd('\')
    $expectedScript = Join-Path $destination 'Uninstall.ps1'
    if (![string]::Equals([IO.Path]::GetFullPath($scriptPath), $expectedScript, [StringComparison]::OrdinalIgnoreCase)) {
        throw 'Run the installed copy of the Finput uninstaller.'
    }
    return $destination
}

$defaultDestination = Join-Path ([Environment]::GetFolderPath('LocalApplicationData')) 'Finput'
$key = 'Software\Microsoft\Windows\CurrentVersion\Uninstall\Finput'
$root = [Microsoft.Win32.RegistryKey]::OpenBaseKey('CurrentUser', 'Registry64')
$registeredLocation = $null
$existingEntry = $root.OpenSubKey($key)
if ($existingEntry) {
    try { $registeredLocation = [string]$existingEntry.GetValue('InstallLocation') }
    finally { $existingEntry.Dispose() }
}
try {
    $destination = Resolve-InstallDestination $PSCommandPath $registeredLocation $defaultDestination
} catch {
    $root.Dispose()
    throw
}
$launcherPath = Join-Path $destination 'Finput.Uninstall.exe'
if ($Register) {
    $entry = $root.CreateSubKey($key)
    try {
        $entry.SetValue('DisplayName', 'Finput')
        $entry.SetValue('DisplayIcon', (Join-Path $destination 'finput.ico'))
        $entry.SetValue('InstallLocation', $destination)
        $entry.SetValue('UninstallString', ('"{0}"' -f $launcherPath))
        $entry.SetValue('NoModify', 1)
        $entry.SetValue('NoRepair', 1)
    } finally { $entry.Dispose(); $root.Dispose() }
    exit 0
}

Add-Type -AssemblyName PresentationFramework
function Show-UninstallPrompt {
    $xaml = @'
<Window xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation"
        xmlns:x="http://schemas.microsoft.com/winfx/2006/xaml"
        Width="460" SizeToContent="Height" ResizeMode="NoResize"
        WindowStartupLocation="CenterScreen" ShowInTaskbar="False"
        Background="#F8F8F4" Foreground="#182D25" UseLayoutRounding="True" FontFamily="Noto Sans SC">
 <Window.Resources>
  <Style x:Key="OptionCheckBox" TargetType="CheckBox">
   <Setter Property="Cursor" Value="Hand"/>
   <Setter Property="FontSize" Value="13"/>
   <Setter Property="Foreground" Value="#182D25"/>
   <Setter Property="FocusVisualStyle" Value="{x:Null}"/>
   <Setter Property="Template">
    <Setter.Value>
     <ControlTemplate TargetType="CheckBox">
      <Border Name="Surface" Background="#FFFFFF" BorderBrush="#DFE6DE" BorderThickness="1"
              CornerRadius="9" Padding="14,12">
       <Grid>
        <Grid.ColumnDefinitions>
         <ColumnDefinition Width="Auto"/>
         <ColumnDefinition Width="*"/>
        </Grid.ColumnDefinitions>
        <Border Name="Box" Width="18" Height="18" CornerRadius="4" BorderThickness="1"
                BorderBrush="#9AAEA2" VerticalAlignment="Top" Margin="0,1,10,0">
         <Path Name="Check" Width="11" Height="8" Stretch="Uniform" Data="M 0,4 L 3,7 L 9,1"
               Stroke="White" StrokeThickness="2" StrokeStartLineCap="Round" StrokeEndLineCap="Round"
               StrokeLineJoin="Round" HorizontalAlignment="Center" VerticalAlignment="Center"
               Visibility="Collapsed"/>
        </Border>
        <ContentPresenter Grid.Column="1"/>
       </Grid>
      </Border>
      <ControlTemplate.Triggers>
       <Trigger Property="IsChecked" Value="True">
        <Setter TargetName="Box" Property="Background" Value="#195F48"/>
        <Setter TargetName="Box" Property="BorderThickness" Value="0"/>
        <Setter TargetName="Check" Property="Visibility" Value="Visible"/>
       </Trigger>
       <Trigger Property="IsMouseOver" Value="True">
        <Setter TargetName="Box" Property="BorderBrush" Value="#195F48"/>
       </Trigger>
       <Trigger Property="IsKeyboardFocused" Value="True">
        <Setter TargetName="Surface" Property="BorderBrush" Value="#195F48"/>
       </Trigger>
      </ControlTemplate.Triggers>
     </ControlTemplate>
    </Setter.Value>
   </Setter>
  </Style>
  <Style x:Key="PrimaryButton" TargetType="Button">
   <Setter Property="FontSize" Value="13"/>
   <Setter Property="Padding" Value="22,9"/>
   <Setter Property="MinWidth" Value="96"/>
   <Setter Property="Foreground" Value="White"/>
   <Setter Property="Background" Value="#195F48"/>
   <Setter Property="BorderThickness" Value="0"/>
   <Setter Property="Cursor" Value="Hand"/>
   <Setter Property="Template">
    <Setter.Value>
     <ControlTemplate TargetType="Button">
      <Border Name="Surface" CornerRadius="7" Background="{TemplateBinding Background}" Padding="{TemplateBinding Padding}">
       <ContentPresenter HorizontalAlignment="Center" VerticalAlignment="Center"/>
      </Border>
      <ControlTemplate.Triggers>
       <Trigger Property="IsMouseOver" Value="True"><Setter TargetName="Surface" Property="Opacity" Value=".86"/></Trigger>
       <Trigger Property="IsPressed" Value="True"><Setter TargetName="Surface" Property="Opacity" Value=".72"/></Trigger>
      </ControlTemplate.Triggers>
     </ControlTemplate>
    </Setter.Value>
   </Setter>
  </Style>
 </Window.Resources>
 <StackPanel Margin="26,24,26,22">
  <TextBlock Name="Heading" FontSize="21" FontWeight="SemiBold" TextWrapping="Wrap"/>
  <TextBlock Name="Description" Foreground="#52675D" FontSize="13" TextWrapping="Wrap" Margin="0,9,0,17"/>
  <CheckBox Name="RemoveAllData" Style="{StaticResource OptionCheckBox}">
   <StackPanel>
    <TextBlock Name="OptionLabel" TextWrapping="Wrap"/>
    <TextBlock Name="Hint" Foreground="#6B7F74" FontSize="12" TextWrapping="Wrap" Margin="0,6,0,0"/>
   </StackPanel>
  </CheckBox>
  <StackPanel Orientation="Horizontal" HorizontalAlignment="Right" Margin="0,22,0,0">
   <Button Name="ConfirmButton" Style="{StaticResource PrimaryButton}" IsDefault="True"/>
  </StackPanel>
 </StackPanel>
</Window>
'@
    $window = [System.Windows.Markup.XamlReader]::Parse($xaml)
    $window.Title = 'Finput'
    # Use the installed Finput icon instead of the PowerShell host icon.
    $iconPath = Join-Path $destination 'finput.ico'
    if (Test-Path -LiteralPath $iconPath) {
        try {
            $iconStream = [IO.File]::OpenRead($iconPath)
            try {
                $window.Icon = [System.Windows.Media.Imaging.BitmapFrame]::Create($iconStream,
                    [System.Windows.Media.Imaging.BitmapCreateOptions]::None,
                    [System.Windows.Media.Imaging.BitmapCacheOption]::OnLoad)
            } finally { $iconStream.Dispose() }
        } catch { }
    }
    $window.FindName('Heading').Text = Pick '卸载 Finput' 'Finput のアンインストール'
    $window.FindName('Description').Text = Pick '将卸载当前账户的 Finput，并停用输入法。' 'このアカウントの Finput をアンインストールし、入力機能を無効にします。'
    $option = $window.FindName('RemoveAllData')
    $label = Pick '删除全部本地数据' 'すべてのローカルデータを削除する'
    $hint = Pick ("永久删除安装目录（$destination），包括设置、已安装的主题、自定义词、词典和学习记录。") ("インストールフォルダー（$destination）を完全に削除します（設定、インストール済みのテーマ、単語登録、辞書、学習履歴を含みます）。")
    $window.FindName('OptionLabel').Text = $label
    $window.FindName('Hint').Text = $hint
    [System.Windows.Automation.AutomationProperties]::SetName($option, $label)
    [System.Windows.Automation.AutomationProperties]::SetHelpText($option, $hint)
    $window.FindName('ConfirmButton').Content = Pick '卸载' 'アンインストール'
    $window.FindName('ConfirmButton').Add_Click({ $window.DialogResult = $true })
    $window.Add_KeyDown({ param($sender, $eventArgs)
        if ($eventArgs.Key -eq [System.Windows.Input.Key]::Escape) { $window.Close() }
    })
    if ($window.ShowDialog() -ne $true) { return $null }
    return [pscustomobject]@{ RemoveAllData = $option.IsChecked -eq $true }
}
$mutex = New-Object Threading.Mutex($false, 'Local\Finput.Setup')
$owned = $false
try {
    # Release the installed executable before offering to remove it. Bound the
    # wait so a stuck launcher cannot silence the prompt indefinitely.
    if ($LauncherId) {
        Get-Process -Id $LauncherId -ErrorAction SilentlyContinue |
            Where-Object { $_.Path -eq $launcherPath } | Wait-Process -Timeout 10 -ErrorAction SilentlyContinue
    }
    try { $owned = $mutex.WaitOne(0) } catch [Threading.AbandonedMutexException] { $owned = $true }
    if (!$owned) { throw (Pick '安装或卸载程序已打开。' 'インストーラーまたはアンインストーラーが既に開いています。') }
    $prompt = Show-UninstallPrompt
    if (!$prompt) { exit 0 }
    $removeAllData = $prompt.RemoveAllData
    if ($removeAllData) { Assert-FinputDataDirectory $destination }
    $session = (Get-Process -Id $PID).SessionId
    $legacy = [IO.Path]::GetFullPath((Join-Path ([Environment]::GetFolderPath('LocalApplicationData')) 'FinputNative')).TrimEnd('\')
    function Test-InInstall([string]$processPath, [string]$subDir = '') {
        if (!$processPath) { return $false }
        $dir = [IO.Path]::GetDirectoryName($processPath)
        if (!$dir) { return $false }
        $dir = [IO.Path]::GetFullPath($dir).TrimEnd('\')
        $destTarget = if ($subDir) { Join-Path $destination $subDir } else { $destination }
        $legacyTarget = if ($subDir) { Join-Path $legacy $subDir } else { $legacy }
        return [string]::Equals($dir, $destTarget, [StringComparison]::OrdinalIgnoreCase) -or
            [string]::Equals($dir, $legacyTarget, [StringComparison]::OrdinalIgnoreCase)
    }
    if ((Get-Process -Name 'Finput.Settings' -ErrorAction SilentlyContinue | Where-Object {
            $_.SessionId -eq $session -and (Test-InInstall $_.Path)
        }) -or (Get-Process -Name 'finput-settings' -ErrorAction SilentlyContinue | Where-Object {
            $_.SessionId -eq $session -and (Test-InInstall $_.Path 'qt-ui')
        })) {
        throw (Pick '请先关闭 Finput 设置窗口，再重试卸载。' 'Finput の設定画面を閉じてから、アンインストールを再試行してください。')
    }
    $registrar = Join-Path $destination 'Finput.Unregister.exe'
    $start = [Diagnostics.ProcessStartInfo]::new($registrar, '--disable')
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $process = [Diagnostics.Process]::Start($start)
    try {
        $process.WaitForExit()
        if ($process.ExitCode) { throw (Pick '无法停用输入法。请切换到其他输入法后重试。' '入力機能を無効にできませんでした。別の入力方法に切り替えてから、もう一度お試しください。') }
    } finally { $process.Dispose() }
    $run = $root.OpenSubKey('Software\Microsoft\Windows\CurrentVersion\Run', $true)
    if ($run) { try { $run.DeleteValue('Finput', $false) } finally { $run.Dispose() } }
    try {
        $sid = [Security.Principal.WindowsIdentity]::GetCurrent().User.Value
        $scheduler = New-Object -ComObject Schedule.Service
        $scheduler.Connect()
        $folder = $scheduler.GetFolder('\')
        try { $folder.DeleteTask("Finput-$sid", 0) } catch {}
    } catch {}
    # Remove the COM classes whose servers live in this installation. Earlier releases
    # registered them under other file names, so the server path decides, not a list of IDs.
    # 32-bit text services and the engine are registered in the 32-bit registry view.
    $prefix = $destination.TrimEnd('\') + '\'
    foreach ($view in 'Registry64','Registry32') {
        $viewRoot = [Microsoft.Win32.RegistryKey]::OpenBaseKey('CurrentUser', $view)
        try {
            $classes = $viewRoot.OpenSubKey('Software\Classes\CLSID')
            if ($classes) {
                foreach ($id in $classes.GetSubKeyNames()) {
                    $class = $classes.OpenSubKey($id)
                    if (!$class) { continue }
                    $inside = $false
                    foreach ($server in 'LocalServer32','InprocServer32') {
                        $location = $class.OpenSubKey($server)
                        if (!$location) { continue }
                        $serverPath = ([string]$location.GetValue('')).Trim('"')
                        $location.Dispose()
                        if ($serverPath.StartsWith($prefix, [StringComparison]::OrdinalIgnoreCase)) { $inside = $true }
                    }
                    $class.Dispose()
                    if ($inside) { $viewRoot.DeleteSubKeyTree("Software\Classes\CLSID\$id", $false) }
                }
                $classes.Dispose()
            }
        } finally {
            $viewRoot.Dispose()
        }
    }
    # Exit normally so librime can flush learning before program files are removed.
    Add-Type -Name BrokerThread -Namespace Finput -MemberDefinition @'
    [System.Runtime.InteropServices.DllImport("user32.dll")]
    public static extern bool PostThreadMessageW(uint thread, uint message, System.UIntPtr w, System.IntPtr l);
'@
    foreach ($engine in Get-Process -ErrorAction SilentlyContinue | Where-Object {
        $_.SessionId -eq $session -and $_.Name -match '^(FinputEngine|broker(-[0-9a-f]{12})?)$' -and
        (Test-InInstall $_.Path)
    }) {
        $thread = $engine.Threads | Sort-Object StartTime | Select-Object -First 1
        if ($thread -and !$engine.HasExited) {
            [void][Finput.BrokerThread]::PostThreadMessageW($thread.Id, 0x12, [UIntPtr]::Zero, [IntPtr]::Zero)
            if (!$engine.WaitForExit(10000)) {
                throw (Pick '无法关闭 Finput 输入引擎。' 'Finput 入力エンジンを終了できませんでした。')
            }
        }
    }
    # The shell must not hold the directory open while the uninstaller removes it.
    [Environment]::CurrentDirectory = [Environment]::SystemDirectory
    $deferredTipDlls = [Collections.Generic.List[string]]::new()
    Remove-FinputFiles $destination $removeAllData $deferredTipDlls
    if ($removeAllData) { Remove-CompatibilityJunction $legacy $destination }
    $root.DeleteSubKeyTree($key,$false)
    $root.DeleteSubKeyTree('Software\Classes\.finput-theme',$false)
    $root.DeleteSubKeyTree('Software\Classes\Finput.ThemePackage',$false)
    Complete-FinputFileRemoval $destination
    $hasRemainingNonDeferred = [IO.Directory]::Exists($destination) -and @(
        Get-ChildItem -LiteralPath $destination -Force -ErrorAction SilentlyContinue |
            Where-Object { $_.FullName -notin $deferredTipDlls }
    ).Count -gt 0
    $done = if ($removeAllData) {
        Pick '已卸载 Finput，并删除了全部本地数据。' 'Finput をアンインストールし、すべてのローカルデータを削除しました。'
    } elseif ($hasRemainingNonDeferred) {
        Pick '已卸载 Finput。用户数据保留在安装目录中。' 'Finput をアンインストールしました。ユーザーデータはインストールフォルダーに保持されています。'
    } else { Pick '已卸载 Finput。' 'Finput をアンインストールしました。' }
    if ($deferredTipDlls.Count -gt 0) {
        $lockedList = ($deferredTipDlls | Sort-Object -Unique) -join "`n"
        $done += "`n`n" + (Pick `
            '以下输入法组件正被运行中的应用占用，关闭相关应用或重新登录后可手动删除：' `
            '以下の入力コンポーネントは実行中のアプリで使用中のため残っています。該当アプリを閉じるかサインアウト後に削除できます：') + "`n" + $lockedList
    }
    [void][Windows.MessageBox]::Show($done,'Finput')
} catch {
    $failure = (Pick '卸载未完成。请关闭使用 Finput 的应用，或注销并重新登录后重试。' 'アンインストールを完了できませんでした。Finput を使用しているアプリを閉じるか、サインアウトしてからもう一度お試しください。') + "`n`n" + $_.Exception.Message
    [void][Windows.MessageBox]::Show($failure,'Finput')
    exit 1
} finally {
    if ($owned) { $mutex.ReleaseMutex() }
    $mutex.Dispose()
    $root.Dispose()
}
