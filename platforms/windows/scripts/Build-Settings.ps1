param([Parameter(Mandatory=$true)][string]$Destination)
$ErrorActionPreference='Stop'
$root=Split-Path $PSScriptRoot -Parent
$framework=Join-Path $env:windir 'Microsoft.NET\Framework64\v4.0.30319'
$build=Join-Path ([IO.Path]::GetTempPath()) ('finput-settings-build-'+[guid]::NewGuid())
$null=[IO.Directory]::CreateDirectory($build)
try {
    & "$framework\MSBuild.exe" "$root\settings\Finput.Settings.csproj" /nologo /verbosity:minimal `
        "/p:BuildDirectory=$build"
    if ($LASTEXITCODE) { throw 'Could not compile Finput.Settings.exe' }
    $null=[IO.Directory]::CreateDirectory($Destination)
    Copy-Item -LiteralPath "$build\bin\Finput.Settings.exe" -Destination $Destination -Force
} finally {
    [IO.Directory]::Delete($build, $true)
}
