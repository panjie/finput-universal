# Finput configuration and deployment for Windows PowerShell 5.1.
$ErrorActionPreference = 'Stop'
function Write-AtomicText($path, $content, $encoding = [Text.UTF8Encoding]::new($false)) {
    $tmp = "$path.$([guid]::NewGuid()).tmp"
    try {
        [IO.File]::WriteAllText($tmp,$content,$encoding)
        if ([IO.File]::Exists($path)) { [IO.File]::Replace($tmp,$path,"$tmp.bak"); [IO.File]::Delete("$tmp.bak") }
        else { [IO.File]::Move($tmp,$path) }
    } finally { [IO.File]::Delete($tmp) }
}
function Install-FinputData($directory) {
    $null = [IO.Directory]::CreateDirectory($directory)
    $luaDir = Join-Path $directory 'lua'
    $null = [IO.Directory]::CreateDirectory($luaDir)
    foreach ($file in Get-ChildItem "$PSScriptRoot\..\lua\*.lua") {
        Write-AtomicText (Join-Path $luaDir $file.Name) ([IO.File]::ReadAllText($file.FullName))
    }
    foreach ($file in Get-ChildItem "$PSScriptRoot\..\schemas\*.schema.yaml") {
        Write-AtomicText (Join-Path $directory $file.Name) ([IO.File]::ReadAllText($file.FullName))
    }
    $themesSrc = Join-Path $PSScriptRoot '..\themes'
    if (Test-Path -LiteralPath $themesSrc -PathType Container) {
        $themesDst = Join-Path $directory 'themes'
        if (Test-Path -LiteralPath $themesDst) { Remove-Item -LiteralPath $themesDst -Recurse -Force }
        Copy-Item -LiteralPath $themesSrc -Destination $themesDst -Recurse -Force
    }
}
