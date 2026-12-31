param([Parameter(Mandatory=$true)][string]$Work)
$ErrorActionPreference='Stop'
. "$PSScriptRoot/Download.ps1"
# The inbox Framework compiler predates /platform:arm64. Only the build
# machine needs Roslyn; the resulting apps run on .NET Framework 4.8.1.
$cache=[IO.Directory]::CreateDirectory("$PSScriptRoot/../.cache").FullName
$package=Join-Path $cache 'microsoft.net.compilers.toolset.4.12.0.nupkg'
Save-FinputDownload 'https://api.nuget.org/v3-flatcontainer/microsoft.net.compilers.toolset/4.12.0/microsoft.net.compilers.toolset.4.12.0.nupkg' $package 'FE24EF31A6FFCB7C49383D2FD362763DEE291AD9B9D98CC0C19EF80203B99EBC'
& 7z x $package "-o$Work" 'tasks\net472\*' -y | Out-Null
if ($LASTEXITCODE) { throw 'Could not extract the ARM64 C# compiler' }
Join-Path $Work 'tasks/net472/csc.exe'
