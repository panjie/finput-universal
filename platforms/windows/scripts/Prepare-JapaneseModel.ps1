param([Parameter(Mandatory=$true)][string]$Destination, [string]$RuntimeSource)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\Download.ps1"
$revision = '5e1d00b088100cc26b9538df061193c7b4bb9859'
$archiveHash = '0C43CCBA8E2EE4CC328F3625AF7196634C099B11CED85105A3993211188E12D7'
$baseModelHash = '84568DF41230D1B069D1741A65FDF26B6974B673BBF03AE6AD54359E33C1425E'
$cache = [IO.Directory]::CreateDirectory("$PSScriptRoot\..\.cache").FullName
$name = 'finput-ja-v1.bin'
$baseName = 'mozc-ja-base-v1.bin'
$output = Join-Path $Destination $name
$cached = Join-Path $cache $name
$baseCache = Join-Path $cache $baseName
$stampFile = Join-Path $cache 'finput-ja-v1.stamp'
$hashFile = Join-Path $cache 'finput-ja-v1.sha256'
$terms = [IO.Path]::GetFullPath("$PSScriptRoot\..\dicts\japanese_it.tsv")
$modernTerms = [IO.Path]::GetFullPath("$PSScriptRoot\..\dicts\japanese_modern.tsv")
$expressions = [IO.Path]::GetFullPath("$PSScriptRoot\..\tools\JapaneseExpressions.tsv")
$builderSource = [IO.Path]::GetFullPath("$PSScriptRoot\..\tools\BuildJapaneseModel.cs")

function Publish-CacheFile([string]$sourcePath, [string]$targetPath) {
    $temporary = $targetPath + '.' + [guid]::NewGuid()
    try {
        Copy-Item -LiteralPath $sourcePath -Destination $temporary
        if (Test-Path -LiteralPath $targetPath) { [IO.File]::Replace($temporary, $targetPath, "$temporary.bak") }
        else { try { [IO.File]::Move($temporary, $targetPath) } catch [IO.IOException] { if (!(Test-Path -LiteralPath $targetPath)) { throw } } }
    } finally {
        if (Test-Path -LiteralPath $temporary) { [IO.File]::Delete($temporary) }
        if (Test-Path -LiteralPath "$temporary.bak") { [IO.File]::Delete("$temporary.bak") }
    }
}

$builderHash = (Get-FileHash -LiteralPath $builderSource -Algorithm SHA256).Hash
$termsHash = (Get-FileHash -LiteralPath $terms -Algorithm SHA256).Hash
$modernTermsHash = (Get-FileHash -LiteralPath $modernTerms -Algorithm SHA256).Hash
$expressionsHash = (Get-FileHash -LiteralPath $expressions -Algorithm SHA256).Hash
$sha = [Security.Cryptography.SHA256]::Create()
try {
    $stampBytes = [Text.Encoding]::UTF8.GetBytes("$baseModelHash`n$builderHash`n$termsHash`n$modernTermsHash`n$expressionsHash")
    $expectedStamp = [BitConverter]::ToString($sha.ComputeHash($stampBytes)).Replace('-', '')
} finally {
    $sha.Dispose()
}

if ((Test-Path -LiteralPath $cached) -and (Test-Path -LiteralPath $stampFile) -and (Test-Path -LiteralPath $hashFile)) {
    $savedStamp = ([IO.File]::ReadAllText($stampFile)).Trim()
    $savedHash = ([IO.File]::ReadAllText($hashFile)).Trim()
    if ($savedStamp -eq $expectedStamp -and $savedHash -match '^[0-9A-F]{64}$' -and
        (Get-FileHash -LiteralPath $cached -Algorithm SHA256).Hash -eq $savedHash) {
        if ([IO.Path]::GetFullPath($cached) -ne [IO.Path]::GetFullPath($output)) {
            Copy-Item -LiteralPath $cached -Destination $output -Force
        }
        return
    }
}

$work = [IO.Directory]::CreateDirectory((Join-Path $env:TEMP ('finput-model-' + [guid]::NewGuid()))).FullName
try {
    $builder = $null
    $baseReady = $false
    $baseSources = @($baseCache, $cached, $output)
    if ($RuntimeSource) { $baseSources += "$RuntimeSource/data/$name" }
    foreach ($source in $baseSources) {
        if ((Test-Path -LiteralPath $source) -and (Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash -eq $baseModelHash) {
            if ([IO.Path]::GetFullPath($source) -ne [IO.Path]::GetFullPath($baseCache)) {
                Publish-CacheFile $source $baseCache
            }
            $baseReady = $true
            break
        }
    }
    if (!$baseReady) {
        $archive = Join-Path $work 'mozc.tar.gz'
        Save-FinputDownload "https://codeload.github.com/google/mozc/tar.gz/$revision" $archive $archiveHash
        $dictionary = "mozc-$revision/src/data/dictionary_oss"
        $manualDictionary = "mozc-$revision/src/data/dictionary_manual"
        & tar.exe -xf $archive -C $work $dictionary $manualDictionary
        if ($LASTEXITCODE) { throw 'Could not extract the Mozc dictionary' }
        $builder = Join-Path $work 'BuildJapaneseModel.exe'
        & "$env:SystemRoot/Microsoft.NET/Framework64/v4.0.30319/csc.exe" /nologo /platform:x64 /codepage:65001 /optimize+ "/out:$builder" $builderSource
        if ($LASTEXITCODE) { throw 'Could not compile the Japanese model builder' }
        $builtBase = Join-Path $work $baseName
        & $builder "$work/$dictionary" $builtBase "$work/$manualDictionary"
        if ($LASTEXITCODE -or (Get-FileHash $builtBase -Algorithm SHA256).Hash -ne $baseModelHash) { throw 'Japanese model build failed verification' }
        Publish-CacheFile $builtBase $baseCache
    }
    if (!$builder) {
        $builder = Join-Path $work 'BuildJapaneseModel.exe'
        & "$env:SystemRoot/Microsoft.NET/Framework64/v4.0.30319/csc.exe" /nologo /platform:x64 /codepage:65001 /optimize+ "/out:$builder" $builderSource
        if ($LASTEXITCODE) { throw 'Could not compile the Japanese model builder' }
    }
    $merged = Join-Path $work $name
    & $builder --merge $baseCache $merged $terms $modernTerms $expressions
    if ($LASTEXITCODE -or !(Test-Path -LiteralPath $merged)) { throw 'Japanese IT/AI, modern term, and set-expression merge failed' }
    $mergedHash = (Get-FileHash -LiteralPath $merged -Algorithm SHA256).Hash
    Copy-Item -LiteralPath $merged -Destination $output -Force
    Publish-CacheFile $merged $cached
    $hashTemp = Join-Path $work 'hash.txt'
    $stampTemp = Join-Path $work 'stamp.txt'
    [IO.File]::WriteAllText($hashTemp, $mergedHash, [Text.UTF8Encoding]::new($false))
    [IO.File]::WriteAllText($stampTemp, $expectedStamp, [Text.UTF8Encoding]::new($false))
    Publish-CacheFile $hashTemp $hashFile
    Publish-CacheFile $stampTemp $stampFile
} finally {
    if ((Split-Path $work) -eq [IO.Path]::GetFullPath($env:TEMP).TrimEnd('\')) {
        Remove-Item -LiteralPath $work -Recurse -Force
    }
}
