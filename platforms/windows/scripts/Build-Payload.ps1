param(
    [Parameter(Mandatory=$true)][string]$NativeDir,
    [Parameter(Mandatory=$true)][string]$Destination,
    [string]$QtPrefix,
    [string]$RuntimeSource,
    [switch]$Arm64,
    [string]$X64NativeDir,
    [string]$Compiler64,
    [string]$CompilerArm64,
    [switch]$RequireTip32
)
$ErrorActionPreference='Stop'
$stage=$Destination
$null=[IO.Directory]::CreateDirectory($stage)
foreach ($pattern in 'tip32*.dll','tip64.dll','tip64-x64*.dll','tip64-arm64*.dll',
                     'FinputEngine.exe','broker.exe','broker-*.exe') {
    Get-ChildItem $stage -Filter $pattern -File -ErrorAction SilentlyContinue | Remove-Item -Force
}
function Assert-PeMachine([string]$path,[uint16]$expected) {
    if (!(Test-Path -LiteralPath $path)) { throw "Missing native component: $path" }
    $bytes=[IO.File]::ReadAllBytes($path)
    if ($bytes.Length -lt 64 -or [BitConverter]::ToUInt16($bytes,0) -ne 0x5A4D) {
        throw "$path is not a PE image"
    }
    $offset=[BitConverter]::ToInt32($bytes,60)
    if ($offset -lt 64 -or $offset -gt $bytes.Length-24 -or [BitConverter]::ToUInt32($bytes,$offset) -ne 0x4550) {
        throw "$path is not a PE image"
    }
    $actual=[BitConverter]::ToUInt16($bytes,$offset+4)
    if ($actual -ne $expected) {
        throw ('{0} has PE Machine 0x{1:X4}; expected 0x{2:X4}.' -f $path,$actual,$expected)
    }
}
function ContentName([string]$path,[string]$prefix) {
    $hash=(Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.Substring(0,12).ToLowerInvariant()
    "$prefix-$hash.dll"
}
$machine=if ($Arm64) { 0xAA64 } else { 0x8664 }
foreach ($name in 'FinputEngine.exe','FinputTheme.dll','register.exe') {
    $image = Join-Path $NativeDir $name
    Assert-PeMachine $image $machine
    Copy-Item -LiteralPath $image -Destination (Join-Path $stage $name) -Force
}
if ($Arm64) {
    if (!$X64NativeDir) { throw 'ARM64 packaging requires -X64NativeDir containing tip64-x64.dll' }
    $tipX64Src = Join-Path $X64NativeDir 'tip64-x64.dll'
    Assert-PeMachine $tipX64Src 0x8664
    $tipX64Name = ContentName $tipX64Src 'tip64-x64'
    $tipX64Dest = Join-Path $stage $tipX64Name
    Copy-Item -LiteralPath $tipX64Src -Destination $tipX64Dest -Force

    $tipArm64Src = Join-Path $NativeDir 'tip64-arm64.dll'
    Assert-PeMachine $tipArm64Src 0xAA64
    $tipArm64Name = ContentName $tipArm64Src 'tip64-arm64'
    $tipArm64Dest = Join-Path $stage $tipArm64Name
    Copy-Item -LiteralPath $tipArm64Src -Destination $tipArm64Dest -Force

    if (!$CompilerArm64) {
        foreach ($candidate in 'aarch64-w64-mingw32-g++','aarch64-w64-mingw32-clang++') {
            $found = Get-Command $candidate -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
            if ($found) { $CompilerArm64 = $found.Source; break }
        }
    }
    if (!$CompilerArm64) { throw 'ARM64 packaging requires -CompilerArm64 (LLVM-MinGW aarch64-w64-mingw32-g++)' }
    $arm64xArgs = @{
        X64Dll = $tipX64Dest
        Arm64Dll = $tipArm64Dest
        Output = (Join-Path $stage 'tip64.dll')
        CompilerArm64 = $CompilerArm64
    }
    if ($Compiler64) { $arm64xArgs.Compiler64 = $Compiler64 }
    & "$PSScriptRoot\Build-Arm64X.ps1" @arm64xArgs
    if ($LASTEXITCODE) { throw 'Could not build the ARM64X input component' }
} else {
    $tipX64Src = Join-Path $NativeDir 'tip64-x64.dll'
    Assert-PeMachine $tipX64Src 0x8664
    $tipX64Name = ContentName $tipX64Src 'tip64-x64'
    Copy-Item -LiteralPath $tipX64Src -Destination (Join-Path $stage $tipX64Name) -Force
}
$tip32Src = Join-Path $NativeDir 'tip32.dll'
if (!(Test-Path -LiteralPath $tip32Src) -and $X64NativeDir) {
    $tip32Src = Join-Path $X64NativeDir 'tip32.dll'
}
if (Test-Path -LiteralPath $tip32Src) {
    Assert-PeMachine $tip32Src 0x014C
    $tip32Name = ContentName $tip32Src 'tip32'
    Copy-Item -LiteralPath $tip32Src -Destination (Join-Path $stage $tip32Name) -Force
} elseif ($RequireTip32) {
    throw "Missing required 32-bit component: $tip32Src"
} else {
    Write-Warning '32-bit tip32.dll not found; the package will not support 32-bit applications.'
}
if ($QtPrefix) {
    & "$PSScriptRoot\Stage-Qt.ps1" -Program "$NativeDir\finput-settings.exe" -Destination "$stage\qt-ui" -Prefix $QtPrefix
}
& "$PSScriptRoot\Prepare.ps1" -PayloadOnly -Destination $stage -RuntimeSource $RuntimeSource -Arm64:$Arm64
Copy-Item "$PSScriptRoot\..\assets\zh.ico" "$stage\zh-mode.ico" -Force
Copy-Item "$PSScriptRoot\..\assets\en.ico" $stage -Force
Copy-Item "$PSScriptRoot\..\assets\finput.ico" $stage -Force
# Older TSF registrations refer to zh.ico as the profile icon.
Copy-Item "$PSScriptRoot\..\assets\finput.ico" "$stage\zh.ico" -Force
Copy-Item "$PSScriptRoot\..\assets\finput_ja.ico" "$stage\ja.ico" -Force
Copy-Item "$PSScriptRoot\Uninstall.ps1" $stage
$framework=Join-Path $env:SystemRoot 'Microsoft.NET\Framework64\v4.0.30319'
$launcher=Join-Path $stage 'Finput.Uninstall.exe'
$launcherPlatform=if ($Arm64) { 'anycpu' } else { 'x64' }
& "$framework\csc.exe" /nologo /target:winexe "/platform:$launcherPlatform" /optimize+ /codepage:65001 "/out:$launcher" /reference:System.Windows.Forms.dll "/win32icon:$PSScriptRoot\..\assets\finput.ico" "$PSScriptRoot\..\installer\UninstallLauncher.cs"
if ($LASTEXITCODE) { throw 'Could not compile Finput.Uninstall.exe' }

$updater=Join-Path $stage 'Finput.Updater.exe'
$updaterWork=Join-Path ([IO.Path]::GetTempPath()) ('finput-updater-build-'+[guid]::NewGuid())
$null=[IO.Directory]::CreateDirectory($updaterWork)
try {
    $wpf=Join-Path $framework 'WPF'
    $armWpf=Join-Path $env:windir 'Microsoft.NET\FrameworkArm64\v4.0.30319\WPF'
    if ($Arm64 -and (Test-Path "$armWpf\PresentationCore.dll")) { $wpf=$armWpf }
    $wpfRefs=foreach ($assembly in 'WindowsBase','PresentationCore','PresentationFramework') {
        "/reference:$wpf\$assembly.dll"
    }
    $updaterPlatform=if ($Arm64) { 'arm64' } else { 'x64' }
    $updaterCsc=if ($Arm64) { & "$PSScriptRoot\Get-Arm64Csc.ps1" $updaterWork } else { "$framework\csc.exe" }
    & $updaterCsc /nologo /target:winexe "/platform:$updaterPlatform" /optimize+ /codepage:65001 "/out:$updater" @wpfRefs /reference:System.Xaml.dll /reference:System.Web.Extensions.dll /reference:System.IO.Compression.dll /reference:System.IO.Compression.FileSystem.dll "/win32icon:$PSScriptRoot\..\assets\finput.ico" "/resource:$PSScriptRoot\..\assets\finput.ico,finput.ico" "$PSScriptRoot\..\AssemblyVersion.cs" "$PSScriptRoot\..\installer\Updater.cs" "$PSScriptRoot\..\installer\SetupText.cs" "$PSScriptRoot\..\installer\InstallEngine.cs" "$PSScriptRoot\..\installer\InstallLocation.cs"
    if ($LASTEXITCODE) { throw 'Could not compile Finput.Updater.exe' }
} finally {
    if ([IO.Directory]::Exists($updaterWork)) { [IO.Directory]::Delete($updaterWork, $true) }
}
