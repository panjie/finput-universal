# Resolve normal and transitive DLL imports with the same MinGW toolchain
# that built the UI. Never copy DLLs from Windows or the working directory.
param([Parameter(Mandatory=$true)][string]$Program,
      [Parameter(Mandatory=$true)][string]$Destination,
      [Parameter(Mandatory=$true)][string]$Prefix)
$ErrorActionPreference = 'Stop'
$bin = Join-Path $Prefix 'bin'
$objdump = Join-Path $bin 'objdump.exe'
if (!(Test-Path -LiteralPath $objdump)) { $objdump = Join-Path $bin 'llvm-objdump.exe' }
if (!(Test-Path -LiteralPath $objdump)) { throw "Missing objdump in $bin" }
$plugins = Join-Path $Prefix 'share\qt6\plugins'
$null = [IO.Directory]::CreateDirectory("$Destination\platforms")
Copy-Item -LiteralPath $Program -Destination $Destination
Copy-Item -LiteralPath "$plugins\platforms\qwindows.dll" -Destination "$Destination\platforms"
Set-Content -LiteralPath "$Destination\qt.conf" -Encoding ASCII -Value "[Paths]`nPlugins=."
$pending = New-Object System.Collections.Queue
$pending.Enqueue($Program)
$pending.Enqueue("$plugins\platforms\qwindows.dll")
while ($pending.Count) {
    $image = $pending.Dequeue()
    $imports = & $objdump -p $image
    if ($LASTEXITCODE) { throw "Cannot inspect $image" }
    foreach ($line in $imports) {
        if ($line -notmatch 'DLL Name:\s*([^\\/:]+\.dll)\s*$') { continue }
        $name = $Matches[1]
        if ($name -match '^(api|ext)-ms-' -or (Test-Path -LiteralPath "$Destination\$name")) { continue }
        $dll = Join-Path $bin $name
        if (Test-Path -LiteralPath $dll) {
            Copy-Item -LiteralPath $dll -Destination $Destination
            $pending.Enqueue($dll)
        } elseif (!(Test-Path -LiteralPath "$env:SystemRoot\System32\$name")) {
            throw "Missing dependency $name required by $image"
        }
    }
}
$null = [IO.Directory]::CreateDirectory("$Destination\licenses")
foreach ($lib in 'qt6-base','lua','libzip') {
    Copy-Item -LiteralPath "$Prefix\share\licenses\$lib" -Destination "$Destination\licenses" -Recurse
}
