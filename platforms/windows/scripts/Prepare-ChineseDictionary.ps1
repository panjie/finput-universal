param([Parameter(Mandatory=$true)][string]$Destination, [string]$RuntimeSource)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\Download.ps1"

$version = 'v18.2.4'
$archiveUrl = "https://github.com/amzxyz/rime-wanxiang/releases/download/$version/rime-wanxiang-base.zip"
$archiveHash = 'A62C2C580D343C679A0871C841FE7FEBAE2CAA612CDEBE8EFB553AFE0DD0058D'
$archiveSize = 26087667

$cache = [IO.Directory]::CreateDirectory("$PSScriptRoot\..\.cache").FullName
$archiveCache = Join-Path $cache "rime-wanxiang-base-$version.zip"
$ziName = 'finput_zh_zi.dict.yaml'
$phrasesName = 'finput_zh_wanxiang.dict.yaml'
$ziOutput = Join-Path $Destination $ziName
$phrasesOutput = Join-Path $Destination $phrasesName
$ziCache = Join-Path $cache $ziName
$phrasesCache = Join-Path $cache $phrasesName
$stampFile = Join-Path $cache 'finput-zh-wanxiang.stamp'
$hashFile = Join-Path $cache 'finput-zh-wanxiang.sha256'
$builderSource = [IO.Path]::GetFullPath("$PSScriptRoot\..\tools\BuildChineseDictionary.cs")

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
$sha = [Security.Cryptography.SHA256]::Create()
try {
    $stampBytes = [Text.Encoding]::UTF8.GetBytes("$version`n$archiveHash`n$builderHash")
    $expectedStamp = [BitConverter]::ToString($sha.ComputeHash($stampBytes)).Replace('-', '')
} finally {
    $sha.Dispose()
}

if ((Test-Path -LiteralPath $ziCache) -and (Test-Path -LiteralPath $phrasesCache) -and
    (Test-Path -LiteralPath $stampFile) -and (Test-Path -LiteralPath $hashFile)) {
    $savedStamp = ([IO.File]::ReadAllText($stampFile)).Trim()
    $savedHashes = @(([IO.File]::ReadAllText($hashFile)).Trim() -split "`r?`n")
    if ($savedStamp -eq $expectedStamp -and $savedHashes.Count -eq 2 -and
        $savedHashes[0] -match '^[0-9A-F]{64}$' -and $savedHashes[1] -match '^[0-9A-F]{64}$' -and
        (Get-FileHash -LiteralPath $ziCache -Algorithm SHA256).Hash -eq $savedHashes[0] -and
        (Get-FileHash -LiteralPath $phrasesCache -Algorithm SHA256).Hash -eq $savedHashes[1]) {
        if ([IO.Path]::GetFullPath($ziCache) -ne [IO.Path]::GetFullPath($ziOutput)) {
            Copy-Item -LiteralPath $ziCache -Destination $ziOutput -Force
        }
        if ([IO.Path]::GetFullPath($phrasesCache) -ne [IO.Path]::GetFullPath($phrasesOutput)) {
            Copy-Item -LiteralPath $phrasesCache -Destination $phrasesOutput -Force
        }
        return
    }
}

$work = [IO.Directory]::CreateDirectory((Join-Path ([IO.Path]::GetTempPath()) ('finput-zh-dict-' + [guid]::NewGuid()))).FullName
try {
    Save-FinputDownload $archiveUrl $archiveCache $archiveHash $archiveSize
    $extractDir = Join-Path $work 'wanxiang'
    $null = [IO.Directory]::CreateDirectory($extractDir)
    & 7z x $archiveCache "-o$extractDir" 'dicts\zi.dict.yaml' 'dicts\jichu.dict.yaml' 'dicts\duoyin.dict.yaml' 'dicts\cuoyin.dict.yaml' 'dicts\mingren.dict.yaml' 'dicts\yiren.dict.yaml' 'dicts\diming.dict.yaml' | Out-Null
    if ($LASTEXITCODE) { throw 'Could not extract Wanxiang Chinese dictionaries' }

    $builder = Join-Path $work 'BuildChineseDictionary.exe'
    & "$env:SystemRoot\Microsoft.NET\Framework64\v4.0.30319\csc.exe" /nologo /platform:x64 /optimize+ /codepage:65001 "/out:$builder" $builderSource
    if ($LASTEXITCODE) { throw 'Could not compile the Chinese dictionary builder' }

    $builtZi = Join-Path $work $ziName
    $builtPhrases = Join-Path $work $phrasesName
    & $builder (Join-Path $extractDir 'dicts') $version $builtZi $builtPhrases
    if ($LASTEXITCODE -or !(Test-Path -LiteralPath $builtZi) -or !(Test-Path -LiteralPath $builtPhrases)) {
        throw 'Could not build the Wanxiang Chinese dictionaries'
    }

    $ziHash = (Get-FileHash -LiteralPath $builtZi -Algorithm SHA256).Hash
    $phrasesHash = (Get-FileHash -LiteralPath $builtPhrases -Algorithm SHA256).Hash

    Copy-Item -LiteralPath $builtZi -Destination $ziOutput -Force
    Copy-Item -LiteralPath $builtPhrases -Destination $phrasesOutput -Force
    Publish-CacheFile $builtZi $ziCache
    Publish-CacheFile $builtPhrases $phrasesCache

    $hashTemp = Join-Path $work 'hash.txt'
    $stampTemp = Join-Path $work 'stamp.txt'
    [IO.File]::WriteAllText($hashTemp, "$ziHash`n$phrasesHash", [Text.UTF8Encoding]::new($false))
    [IO.File]::WriteAllText($stampTemp, $expectedStamp, [Text.UTF8Encoding]::new($false))
    Publish-CacheFile $hashTemp $hashFile
    Publish-CacheFile $stampTemp $stampFile
} finally {
    if ((Split-Path $work) -eq [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\')) {
        Remove-Item -LiteralPath $work -Recurse -Force
    }
}
