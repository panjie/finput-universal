param([Parameter(Mandatory=$true)][string]$Destination, [switch]$Arm64)
$ErrorActionPreference='Stop'
$root=Split-Path $PSScriptRoot -Parent
$framework=Join-Path $env:windir 'Microsoft.NET\Framework64\v4.0.30319'
$build=Join-Path ([IO.Path]::GetTempPath()) ('finput-settings-build-'+[guid]::NewGuid())
$null=[IO.Directory]::CreateDirectory($build)
try {
    $options=@()
    if (!(Test-Path -LiteralPath "$root/AssemblyVersion.cs")) {
        $version=(Get-Content -LiteralPath "$root/../../VERSION" -Raw).Trim()
        if ($version -notmatch '^\d+\.\d+\.\d+$') { throw 'Invalid project VERSION' }
        $versionFile=Join-Path $build 'AssemblyVersion.cs'
        (Get-Content -LiteralPath "$root/AssemblyVersion.cs.in" -Raw).Replace('@PROJECT_VERSION@',$version) |
            Set-Content -LiteralPath $versionFile -Encoding ASCII
        $options+="/p:AssemblyVersionFile=$versionFile"
    }
    if ($Arm64) {
        $compiler=& "$PSScriptRoot/Get-Arm64Csc.ps1" $build
        $options+=@('/p:PlatformTarget=arm64','/p:DefineConstants=FINPUT_ARM64',"/p:CscToolPath=$(Split-Path $compiler)",'/p:CscToolExe=csc.exe')
    }
    & "$framework\MSBuild.exe" "$root\settings\Finput.Settings.csproj" /nologo /verbosity:minimal `
        "/p:BuildDirectory=$build" @options
    if ($LASTEXITCODE) { throw 'Could not compile Finput.Settings.exe' }
    $null=[IO.Directory]::CreateDirectory($Destination)
    Copy-Item -LiteralPath "$build\bin\Finput.Settings.exe" -Destination $Destination -Force
} finally {
    [IO.Directory]::Delete($build, $true)
}
