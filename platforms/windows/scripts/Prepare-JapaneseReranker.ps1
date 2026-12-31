param([Parameter(Mandatory=$true)][string]$Destination, [string]$RuntimeSource)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\Download.ps1"
$url = 'https://github.com/shuntilettuce/Japanese-IME-for-HarmonyOS-next/releases/download/shuntelligence-open-v1/shuntelligence-open-S9.bin'
$modelHash = '38BB28A57010E73B3F45DB02C40FE0527C091139F89F083D01C78F19D5999DCA'
$expectedSize = 8264088
$name = 'finput-ja-s9.bin'
$cache = [IO.Directory]::CreateDirectory("$PSScriptRoot\..\.cache").FullName
$cached = Join-Path $cache $name
$output = Join-Path $Destination $name

if (Test-FinputDownload $output $modelHash $expectedSize) { return }
if (Test-FinputDownload $cached $modelHash $expectedSize) {
    Copy-Item -LiteralPath $cached -Destination $output -Force
    return
}
if ($RuntimeSource) {
    $runtime = Join-Path $RuntimeSource "data/$name"
    if (Test-FinputDownload $runtime $modelHash $expectedSize) {
        Copy-Item -LiteralPath $runtime -Destination $output -Force
        return
    }
}

Save-FinputDownload $url $cached $modelHash $expectedSize
Copy-Item -LiteralPath $cached -Destination $output -Force
