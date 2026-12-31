param(
    [Parameter(Mandatory=$true)][string]$NativeDir,
    [Parameter(Mandatory=$true)][string]$Destination,
    [string]$QtPrefix,
    [string]$RuntimeSource
)
$ErrorActionPreference='Stop'
$stage=$Destination
$null=[IO.Directory]::CreateDirectory($stage)
foreach ($name in 'tip64-x64.dll','FinputEngine.exe','FinputTheme.dll','register.exe') {
    $image = Join-Path $NativeDir $name
    $bytes = [IO.File]::ReadAllBytes($image)
    $offset = [BitConverter]::ToInt32($bytes, 60)
    if ([BitConverter]::ToUInt32($bytes,$offset) -ne 0x4550 -or
        [BitConverter]::ToUInt16($bytes,$offset+4) -ne 0x8664) {
        throw "Expected a Windows x64 image: $image"
    }
    if ($name -eq 'tip64-x64.dll') {
        $hash=(Get-FileHash -LiteralPath $image -Algorithm SHA256).Hash.Substring(0,12).ToLowerInvariant()
        $name="tip64-x64-$hash.dll"
    }
    Copy-Item -LiteralPath $image -Destination (Join-Path $stage $name)
}
if ($QtPrefix) {
    & "$PSScriptRoot\Stage-Qt.ps1" -Program "$NativeDir\finput-settings.exe" -Destination "$stage\qt-ui" -Prefix $QtPrefix
}
& "$PSScriptRoot\Prepare.ps1" -PayloadOnly -Destination $stage -RuntimeSource $RuntimeSource
Copy-Item "$PSScriptRoot\..\assets\zh.ico" "$stage\zh-mode.ico" -Force
Copy-Item "$PSScriptRoot\..\assets\en.ico" $stage -Force
Copy-Item "$PSScriptRoot\..\assets\finput.ico" $stage -Force
# Older TSF registrations refer to zh.ico as the profile icon.
Copy-Item "$PSScriptRoot\..\assets\finput.ico" "$stage\zh.ico" -Force
Copy-Item "$PSScriptRoot\..\assets\finput_ja.ico" "$stage\ja.ico" -Force
Copy-Item "$PSScriptRoot\Uninstall.ps1" $stage
$framework=Join-Path $env:SystemRoot 'Microsoft.NET\Framework64\v4.0.30319'
$launcher=Join-Path $stage 'Finput.Uninstall.exe'
$launcherPlatform='x64'
& "$framework\csc.exe" /nologo /target:winexe "/platform:$launcherPlatform" /optimize+ /codepage:65001 "/out:$launcher" /reference:System.Windows.Forms.dll "/win32icon:$PSScriptRoot\..\assets\finput.ico" "$PSScriptRoot\..\installer\UninstallLauncher.cs"
if ($LASTEXITCODE) { throw 'Could not compile Finput.Uninstall.exe' }

$updater=Join-Path $stage 'Finput.Updater.exe'
$updaterWork=Join-Path ([IO.Path]::GetTempPath()) ('finput-updater-build-'+[guid]::NewGuid())
$null=[IO.Directory]::CreateDirectory($updaterWork)
try {
    $wpf=Join-Path $framework 'WPF'
    $wpfRefs=foreach ($assembly in 'WindowsBase','PresentationCore','PresentationFramework') {
        "/reference:$wpf\$assembly.dll"
    }
    $updaterPlatform='x64'
    $updaterCsc="$framework\csc.exe"
    & $updaterCsc /nologo /target:winexe "/platform:$updaterPlatform" /optimize+ /codepage:65001 "/out:$updater" @wpfRefs /reference:System.Xaml.dll /reference:System.Web.Extensions.dll /reference:System.IO.Compression.dll /reference:System.IO.Compression.FileSystem.dll "/win32icon:$PSScriptRoot\..\assets\finput.ico" "/resource:$PSScriptRoot\..\assets\finput.ico,finput.ico" "$PSScriptRoot\..\AssemblyVersion.cs" "$PSScriptRoot\..\installer\Updater.cs" "$PSScriptRoot\..\installer\SetupText.cs" "$PSScriptRoot\..\installer\InstallEngine.cs" "$PSScriptRoot\..\installer\InstallLocation.cs"
    if ($LASTEXITCODE) { throw 'Could not compile Finput.Updater.exe' }
} finally {
    if ([IO.Directory]::Exists($updaterWork)) { [IO.Directory]::Delete($updaterWork, $true) }
}
