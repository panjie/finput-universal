param([string]$Destination = (Join-Path $env:LOCALAPPDATA 'Finput'), [string]$RuntimeSource, [switch]$PayloadOnly, [switch]$Arm64)
$ErrorActionPreference='Stop'
. "$PSScriptRoot\Profile.ps1"
. "$PSScriptRoot\Download.ps1"
$r=$RuntimeSource
$download=$null
$tempRoot=[IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\')
$runtimePrefix='finput-runtime-'
try {
    if (!$r) {
        # The archive contains both CPU architectures under the same DLL filename.
        # Extract the pinned distribution as data; never run its system installer.
        $cache=[IO.Directory]::CreateDirectory("$PSScriptRoot\..\.cache").FullName
        $package=Join-Path $cache 'weasel-0.17.4.0-installer.exe'
        Save-FinputDownload 'https://github.com/rime/weasel/releases/download/0.17.4/weasel-0.17.4.0-installer.exe' $package 'CF509534A8F5F8AF9C98ED7CBB8F135439F145A8CBE7E50EDE42BB5B5AB45C29'
        $download=Join-Path $tempRoot ($runtimePrefix+[guid]::NewGuid())
        $r=$download
        $null=[IO.Directory]::CreateDirectory($r)
        & 7z x $package "-o$r" -aou 'rime.dll' 'data\*' | Out-Null
        if ($LASTEXITCODE) {throw 'Could not extract runtime assets'}
        if ($Arm64) {
            $archive='rime-1.18.0-Windows-msvc-arm64.7z'
            $package=Join-Path $cache $archive
            Save-FinputDownload "https://github.com/rime/librime/releases/download/1.18.0/$archive" $package '6A34255FF65493C246D3C92E0C7CA188C63F89F35D54AD11CDD5DC7FD756EF49'
            & 7z e $package "-o$r" -aoa 'dist\lib\rime.dll' | Out-Null
            if ($LASTEXITCODE) { throw 'Could not extract ARM64 librime' }
        }
    }
    $machine=if ($Arm64) { 0xAA64 } else { 0x8664 }
    $dll = Get-ChildItem $r -Filter 'rime*.dll' | Where-Object {
        $bytes=[IO.File]::ReadAllBytes($_.FullName)
        [BitConverter]::ToUInt16($bytes,[BitConverter]::ToInt32($bytes,60)+4) -eq $machine
    } | Select-Object -First 1
    if (!$dll -and $Arm64) {throw 'The engine requires an ARM64 librime build with librime-lua.'}
    if (!$dll) {throw 'The engine requires an x64 librime build with librime-lua.'}
    $shared=Join-Path $Destination 'data'
    $user=Join-Path $Destination 'profile'
    foreach ($path in $Destination,$shared,"$shared\opencc",$user) { $null=[IO.Directory]::CreateDirectory($path) }
    $installed=Join-Path $Destination 'rime.dll'
    if (!(Test-Path $installed) -or (Get-FileHash $installed).Hash -ne (Get-FileHash $dll.FullName).Hash) {
        Copy-Item $dll.FullName $installed -Force
    }
    foreach ($name in 'default.yaml','pinyin.yaml','punctuation.yaml','key_bindings.yaml') {
        Copy-Item "$r\data\$name" $shared -Force
    }
    foreach ($name in 'finput_zh.dict.yaml','finput_zh_it.dict.yaml','finput_en.tsv') {
        Copy-Item "$PSScriptRoot\..\dicts\$name" $shared -Force
    }
    & "$PSScriptRoot\Prepare-ChineseDictionary.ps1" -Destination $shared -RuntimeSource $r
    & "$PSScriptRoot\Prepare-CompletionCategories.ps1" -Destination $shared
    # Keep the installed filename compatible with earlier engines.
    $pinyinIndex = "$shared\finput_zh_prediction.tsv"
    $builder = "$pinyinIndex.$([guid]::NewGuid()).exe"
    $pinyinIndexTemp = "$builder.tmp"
    try {
        & "$env:SystemRoot\Microsoft.NET\Framework64\v4.0.30319\csc.exe" /nologo /optimize+ /codepage:65001 "/out:$builder" "$PSScriptRoot\..\tools\BuildPinyinIndex.cs"
        if ($LASTEXITCODE) { throw 'Could not compile the Chinese pinyin index builder' }
        & $builder $shared $pinyinIndexTemp "$shared\finput_completion_categories.tsv"
        if ($LASTEXITCODE) { throw 'Could not build the Chinese pinyin index' }
        Write-AtomicText $pinyinIndex ([IO.File]::ReadAllText($pinyinIndexTemp))
    } finally {
        [IO.File]::Delete($builder)
        [IO.File]::Delete($pinyinIndexTemp)
    }
    $openccFiles = 't2s.json','TSPhrases.ocd2','TSCharacters.ocd2','s2t.json','STPhrases.ocd2','STCharacters.ocd2'
    $missingOpencc = @($openccFiles | Where-Object { !(Test-Path -LiteralPath "$r\data\opencc\$_") })
    if ($missingOpencc.Count -gt 0) {
        $cache = [IO.Directory]::CreateDirectory("$PSScriptRoot\..\.cache").FullName
        $package = Join-Path $cache 'weasel-0.17.4.0-installer.exe'
        Save-FinputDownload 'https://github.com/rime/weasel/releases/download/0.17.4/weasel-0.17.4.0-installer.exe' $package 'CF509534A8F5F8AF9C98ED7CBB8F135439F145A8CBE7E50EDE42BB5B5AB45C29'
        $openccTemp = Join-Path $tempRoot ($runtimePrefix + 'opencc-' + [guid]::NewGuid())
        $null = [IO.Directory]::CreateDirectory($openccTemp)
        try {
            & 7z x $package "-o$openccTemp" -aou 'data\opencc\*' | Out-Null
            if ($LASTEXITCODE) { throw 'Could not extract OpenCC assets' }
            foreach ($name in $openccFiles) { Copy-Item "$openccTemp\data\opencc\$name" "$shared\opencc" -Force }
        } finally {
            if ([IO.Directory]::Exists($openccTemp)) { [IO.Directory]::Delete($openccTemp, $true) }
        }
    } else {
        foreach ($name in $openccFiles) { Copy-Item "$r\data\opencc\$name" "$shared\opencc" -Force }
    }
    & "$PSScriptRoot\Build-Settings.ps1" -Destination $Destination -Arm64:$Arm64
    Install-FinputData $shared
    & "$PSScriptRoot\Prepare-JapaneseModel.ps1" -Destination $shared -RuntimeSource $r
    & "$PSScriptRoot\Prepare-JapaneseDictionary.ps1" -Destination $shared
    & "$PSScriptRoot\Prepare-JapaneseReranker.ps1" -Destination $shared -RuntimeSource $r
    & "$PSScriptRoot\Prepare-ChineseModel.ps1" -Destination $shared -RuntimeSource $r
    # Reused payload directories may still contain models shipped by older builds.
    if ($PayloadOnly) {
        foreach ($name in 'zh-hans-t-essay-bgw.gram','zh-hant-t-essay-bgw.gram') {
            [IO.File]::Delete((Join-Path $shared $name))
        }
    }
    Copy-Item -LiteralPath "$PSScriptRoot\..\LICENSE" -Destination $Destination -Force
    $thirdParty = Join-Path $PSScriptRoot '..\third_party'
    foreach ($name in 'THIRD-PARTY-NOTICES','librime-LICENSE','Rime-runtime-LICENSES',
                     'GPL-3.0-LICENSE','LGPL-3.0-LICENSE','Native-runtime-LICENSES',
                     'CC-BY-4.0-LICENSE','Wanxiang-dictionary-NOTICE',
                     'Mozc-LICENSE','Mozc-dictionary-NOTICE','CC-BY-SA-4.0-LICENSE',
                     'EDRDG-dictionary-NOTICE','KANJIDIC2-DTD.html','Unicode-LICENSE',
                     'ChineseLM-LICENSE','ChineseLM-NOTICE','Shuntelligence-LICENSE','ODbL-1.0-LICENSE') {
        Copy-Item -LiteralPath (Join-Path $thirdParty $name) -Destination $Destination -Force
    }
    $defaultPatch = "`n__patch:`n  schema_list:`n    - {schema: finput_zh}`n    - {schema: finput_ja}`n  switcher/hotkeys: []`n"
    Write-AtomicText "$shared\default.yaml" (([IO.File]::ReadAllText("$shared\default.yaml")).TrimEnd() + $defaultPatch)
    if (!$PayloadOnly) {
        $prepare=Start-Process -FilePath "$Destination\Finput.Settings.exe" -ArgumentList '--prepare-profile' -Wait -PassThru -WindowStyle Hidden
        if ($prepare.ExitCode) { throw 'Could not prepare the Finput profile' }
    }
} finally {
    if ($download) {
        $path=[IO.Path]::GetFullPath($download)
        if ([IO.Path]::GetDirectoryName($path) -eq $tempRoot -and
            [IO.Path]::GetFileName($path).StartsWith($runtimePrefix) -and
            [IO.Directory]::Exists($path)) {
            [IO.Directory]::Delete($path, $true)
        }
    }
}
