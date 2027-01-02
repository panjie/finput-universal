param(
    [Parameter(Mandatory=$true)][string]$NativeDir,
    [string]$QtPrefix,
    [string]$RuntimeSource,
    [switch]$Arm64,
    [string]$X64NativeDir,
    [string]$Compiler64,
    [string]$CompilerArm64,
    [switch]$RequireTip32,
    [string]$Output
)
$ErrorActionPreference='Stop'
if (!$QtPrefix) { throw 'The Windows installer requires the Qt frontend (-QtPrefix).' }
$root=Split-Path $PSScriptRoot -Parent
$work=Join-Path $env:TEMP ('finput-package-'+[guid]::NewGuid())
$payload=Join-Path $work 'payload'
try {
    $payloadArguments = @{} + $PSBoundParameters
    $payloadArguments.Remove('Output')
    & "$PSScriptRoot/Build-Payload.ps1" @payloadArguments -Destination $payload
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zip=Join-Path $work 'payload.zip'
    [IO.Compression.ZipFile]::CreateFromDirectory($payload,$zip)
    $framework=Join-Path $env:SystemRoot 'Microsoft.NET/Framework64/v4.0.30319'
    $exe=Join-Path $work 'FinputSetup.exe'
    $platform=if ($Arm64) { 'arm64' } else { 'x64' }
    $csc=if ($Arm64) { & "$PSScriptRoot/Get-Arm64Csc.ps1" $work } else { "$framework/csc.exe" }
    & $csc /nologo /target:winexe "/platform:$platform" /optimize+ /codepage:65001 "/out:$exe" /reference:System.IO.Compression.dll /reference:System.IO.Compression.FileSystem.dll "/win32icon:$root\assets\finput.ico" "/resource:$zip,payload.zip" "$root\AssemblyVersion.cs" "$root\installer\Setup.cs" "$root\installer\SetupText.cs" "$root\installer\InstallEngine.cs" "$root\installer\InstallLocation.cs"
    if ($LASTEXITCODE) { throw 'Could not compile FinputSetup.exe' }
    $target = if ($Output) { [IO.Path]::GetFullPath($Output) } else { Join-Path $root 'build/FinputSetup.exe' }
    $null=[IO.Directory]::CreateDirectory((Split-Path $target -Parent))
    Copy-Item -LiteralPath $exe -Destination $target -Force
    Write-Output "Created $target"
} finally {
    if ([IO.Directory]::Exists($work)) { [IO.Directory]::Delete($work,$true) }
}
