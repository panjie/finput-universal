# Exercise the packaged WPF bridge and Qt program without registering the TIP
# or touching the installed profile.
param([Parameter(Mandatory=$true)][string]$NativeDir,
      [Parameter(Mandatory=$true)][string]$QtPrefix,
      [switch]$Arm64)
$ErrorActionPreference = 'Stop'
$work = Join-Path $env:TEMP ('finput-smoke-' + [guid]::NewGuid())
$null = [IO.Directory]::CreateDirectory($work)
function Run-Checked($program, $arguments) {
    $p = Start-Process -FilePath $program -ArgumentList $arguments -WorkingDirectory $work -PassThru
    if (!$p.WaitForExit(45000)) {
        $p.Kill()
        throw "Timed out: $program"
    }
    if ($p.ExitCode -ne 0) { throw "$program failed: $($p.ExitCode)" }
}
try {
    Copy-Item "$NativeDir\FinputTheme.dll" $work
    & "$PSScriptRoot\Build-Settings.ps1" -Destination $work -Arm64:$Arm64
    & "$PSScriptRoot\Stage-Qt.ps1" -Program "$NativeDir\finput-settings.exe" -Destination "$work\qt-ui" -Prefix $QtPrefix
    $helper = "$work\Finput.Settings.exe"
    Run-Checked $helper '--prepare-profile'
    Set-Content -LiteralPath "$work\change.json" -Encoding ASCII -Value '{"Theme":"Dark"}'
    Run-Checked $helper '--apply-qt change.json'
    $prefs = Get-Content "$work\profile\finput_settings.json" -Raw -Encoding UTF8 | ConvertFrom-Json
    if ($prefs.Theme -ne 'Dark' -or !(Test-Path "$work\profile\appearance.ini")) {
        throw 'Profile update did not reach the Windows runtime'
    }
    # Prevent an incomplete package from silently finding DLLs in MSYS2.
    $env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
    Remove-Item Env:QT_PLUGIN_PATH -ErrorAction SilentlyContinue
    Run-Checked "$work\qt-ui\finput-settings.exe" '--page 1 --render preview.png'
    if ((Get-Item "$work\preview.png").Length -lt 1000) { throw 'Missing Qt preview' }
} finally {
    [IO.Directory]::Delete($work, $true)
}
