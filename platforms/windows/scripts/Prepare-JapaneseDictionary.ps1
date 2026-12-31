param([Parameter(Mandatory=$true)][string]$Destination)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\Profile.ps1"
. "$PSScriptRoot\Download.ps1"
$archiveHash = '5017EA93C0F911AD5B7B4B143D3415973AAD5B87EB3AF09700A78D43197E2C9C'
$archiveUrl = 'https://github.com/scriptin/jmdict-simplified/releases/download/3.6.2%2B20261221203755/kanjidic2-en-3.6.2%2B20261221203755.json.zip'
$symbolHash = 'BC68B032A195F203DCCBA6F95667424199BA9B185FEE2BE64EEAA959253C097A'
$symbolUrl = 'https://raw.githubusercontent.com/google/mozc/5e1d00b088100cc26b9538df061193c7b4bb9859/src/data/symbol/symbol.tsv'
$cache = [IO.Directory]::CreateDirectory("$PSScriptRoot\..\.cache").FullName
$work = Join-Path ([IO.Path]::GetTempPath()) ('finput-dictionary-' + [guid]::NewGuid())
$null = [IO.Directory]::CreateDirectory($work)
try {
    $archive = Join-Path $cache 'kanjidic2-en-3.6.2.json.zip'
    Save-FinputDownload $archiveUrl $archive $archiveHash
    $symbols = Join-Path $cache 'mozc-symbol.tsv'
    Save-FinputDownload $symbolUrl $symbols $symbolHash
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [IO.Compression.ZipFile]::ExtractToDirectory($archive, $work)
    $builder = Join-Path $work 'BuildJapaneseDictionary.exe'
    & "$env:SystemRoot/Microsoft.NET/Framework64/v4.0.30319/csc.exe" /nologo /platform:x64 /codepage:65001 /optimize+ /r:System.Runtime.Serialization.dll "/out:$builder" "$PSScriptRoot\..\tools\BuildJapaneseDictionary.cs"
    if ($LASTEXITCODE) { throw 'Could not compile the Japanese dictionary builder' }
    $dictionary = Join-Path $work 'finput_japanese.dict.yaml'
    $symbolList = Join-Path $work 'finput_japanese_symbols.txt'
    & $builder "$Destination/finput-ja-v1.bin" $dictionary (Join-Path $work 'kanjidic2-en-3.6.2.json') $symbols $symbolList "$PSScriptRoot\..\lua\finput_kana.lua" "$PSScriptRoot\..\tools\JapanesePhrases.tsv"
    if ($LASTEXITCODE) { throw 'Could not build the Japanese dictionary' }
    Write-AtomicText "$Destination/finput_japanese.dict.yaml" ([IO.File]::ReadAllText($dictionary))
    Write-AtomicText "$Destination/finput_japanese_symbols.txt" ([IO.File]::ReadAllText($symbolList))
} finally {
    if ([IO.Directory]::Exists($work)) { [IO.Directory]::Delete($work, $true) }
}
