# Exercise the packaged profile helper and Qt program without registering the TIP
# or touching the installed profile.
param([Parameter(Mandatory=$true)][string]$NativeDir,
      [Parameter(Mandatory=$true)][string]$QtPrefix,
      [Parameter(Mandatory=$true)][string]$ExpectedVersion,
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
    $statusFile = "$work\voice-status.json"
    $voiceErrors = "$work\voice-status.err"
    $probe = Start-Process -FilePath $helper -ArgumentList '--voice-model --status-json' `
        -WorkingDirectory $work -PassThru -RedirectStandardOutput $statusFile -RedirectStandardError $voiceErrors
    $null = $probe.Handle
    if (!$probe.WaitForExit(10000)) {
        $probe.Kill()
        throw 'Voice status command did not exit'
    }
    if ($probe.ExitCode -ne 0) { throw "Voice status command failed ($($probe.ExitCode)). $(Get-Content $voiceErrors -Raw)" }
    $models = (Get-Content -LiteralPath $statusFile -Raw | ConvertFrom-Json).models
    if (($models.id -join ',') -ne 'sense-voice-small-int8,qwen3-asr-0.6b-int8' -or
        ($models | Where-Object { $_.installed -or $_.active })) {
        throw 'Unexpected voice model status for the temporary installation'
    }
    # Exercise public Releases parsing without making the build depend on the network.
    $service = [Reflection.Assembly]::Load([IO.File]::ReadAllBytes($helper)).GetType('Finput.UpdateService')
    $installedVersion = $service.GetProperty('CurrentVersion').GetValue($null, $null)
    if ($installedVersion -ne $ExpectedVersion -or
        (Get-Item "$NativeDir/FinputEngine.exe").VersionInfo.ProductVersion -ne $ExpectedVersion -or
        (Get-Item "$work/qt-ui/finput-settings.exe").VersionInfo.ProductVersion -ne $ExpectedVersion) {
        throw "Windows components must report project version $ExpectedVersion"
    }
    $version = [version]$installedVersion
    $next = '{0}.{1}.{2}' -f $version.Major,$version.Minor,($version.Build + 1)
    $preview = '{0}.{1}.{2}' -f $version.Major,$version.Minor,($version.Build + 2)
    $linuxOnly = '{0}.{1}.{2}' -f $version.Major,$version.Minor,($version.Build + 3)
    $evaluate = $service.GetMethod('EvaluateGitHubReleases', [Reflection.BindingFlags]'Static,NonPublic')
    $releaseRoot = 'https://github.com/panjie/finput-universal/releases'
    $architecture = if ($Arm64) { 'arm64' } else { 'x64' }
    $entries = foreach ($tag in "v$linuxOnly","v$next","v$preview","v$preview-rc.1") {
        "<entry><link rel=`"alternate`" href=`"$releaseRoot/tag/$tag`"/><title>$tag</title><content type=`"html`">&lt;p&gt;Windows release&lt;/p&gt;</content></entry>"
    }
    $feed = '<feed xmlns="http://www.w3.org/2005/Atom"><id>tag:github.com,2008:' + $releaseRoot + '</id>' + ($entries -join '') + '</feed>'
    $fetch = [Func[string,bool,string]] {
        param([string]$url, [bool]$allowHtml)
        if ($url -eq "$releaseRoot.atom" -and !$allowHtml) { return $feed }
        $relative = '/panjie/finput-universal/releases/download'
        if ($url -eq "$releaseRoot/expanded_assets/v$linuxOnly" -and $allowHtml) {
            return "<a href=`"$relative/v$linuxOnly/finput-linux-x86_64.tar.gz`">Linux</a>"
        }
        if ($url -in "$releaseRoot/expanded_assets/v$next","$releaseRoot/expanded_assets/v$preview" -and $allowHtml) {
            $tag = $url.Substring($url.LastIndexOf('/') + 1)
            return "<a href=`"$relative/$tag/FinputSetup-windows-$architecture.exe`">Windows</a>"
        }
        if ($url -eq "$releaseRoot/tag/v$preview" -and $allowHtml) {
            return '<span class="Label Label--warning">Pre-release</span>'
        }
        if ($url -eq "$releaseRoot/tag/v$next" -and $allowHtml) { return '<html>Release</html>' }
        throw "Unexpected release fetch: $url"
    }
    $update = $evaluate.Invoke($null, @($installedVersion, $fetch))
    if (!$update.HasUpdate -or !$update.RequiresFullInstaller -or $update.LatestVersion -ne $next -or
        $update.ReleaseNotes -ne 'Windows release') {
        throw 'Unexpected Windows release selection from the public feed'
    }
    if ($evaluate.Invoke($null, @($next, $fetch)).HasUpdate) {
        throw 'A current Windows build unexpectedly reports an update'
    }
    # Prevent an incomplete package from silently finding DLLs in MSYS2.
    $env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
    Remove-Item Env:QT_PLUGIN_PATH -ErrorAction SilentlyContinue
    Run-Checked "$work\qt-ui\finput-settings.exe" '--page 1 --render preview.png'
    if ((Get-Item "$work\preview.png").Length -lt 1000) { throw 'Missing Qt preview' }
    Set-Content -LiteralPath "$work\profile\immersive_draft.txt" -Encoding UTF8 -Value '# Finput'
    Run-Checked "$work\qt-ui\finput-settings.exe" '--immersive --render immersive.png'
    if ((Get-Item "$work\immersive.png").Length -lt 1000) { throw 'Missing Qt immersive preview' }
    if ((Get-Content -LiteralPath "$work\profile\immersive_draft.txt" -Raw).Trim() -ne '# Finput') {
        throw 'Rendering the Qt editor changed the existing Windows draft'
    }
} finally {
    [IO.Directory]::Delete($work, $true)
}
