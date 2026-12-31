param(
    [Parameter(Mandatory=$true)][string]$X64Dll,
    [Parameter(Mandatory=$true)][string]$Arm64Dll,
    [Parameter(Mandatory=$true)][string]$Output,
    [string]$Compiler64,
    [Parameter(Mandatory=$true)][string]$CompilerArm64
)
$ErrorActionPreference='Stop'
$X64Dll=[IO.Path]::GetFullPath($X64Dll)
$Arm64Dll=[IO.Path]::GetFullPath($Arm64Dll)
$Output=[IO.Path]::GetFullPath($Output)
foreach ($path in $X64Dll,$Arm64Dll) {
    if (!(Test-Path -LiteralPath $path)) { throw "Missing input component: $path" }
}
# The wrapper is an ARM64X DLL containing a small x64 image and a small ARM64
# image. Each side loads its architecture-specific tip64 DLL by absolute path.
# The x64 image is real x64 code running under emulation, so no ARM64EC
# compiler or Visual Studio toolchain is needed.
$armCommand=Get-Command $CompilerArm64 -ErrorAction SilentlyContinue
$armCompiler=if ($armCommand) { $armCommand.Source } else { [IO.Path]::GetFullPath($CompilerArm64) }
if (!(Test-Path -LiteralPath $armCompiler)) { throw "ARM64 compiler not found: $CompilerArm64" }
$armDir=Split-Path -Parent $armCompiler
if (!$Compiler64) {
    foreach ($candidate in 'x86_64-w64-mingw32-g++.exe','x86_64-w64-mingw32-clang++.exe') {
        $inArmDir = Join-Path $armDir $candidate
        if (Test-Path -LiteralPath $inArmDir) { $Compiler64 = $inArmDir; break }
    }
    if (!$Compiler64) {
        $found = Get-Command x86_64-w64-mingw32-g++ -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($found) { $Compiler64 = $found.Source }
    }
}
if (!$Compiler64) { throw 'ARM64X wrapper needs an x64 compiler. Pass -Compiler64 with x86_64-w64-mingw32-g++.' }
$x64Command=Get-Command $Compiler64 -ErrorAction SilentlyContinue
$x64Compiler=if ($x64Command) { $x64Command.Source } else { [IO.Path]::GetFullPath($Compiler64) }
if (!(Test-Path -LiteralPath $x64Compiler)) { throw "x64 compiler not found: $Compiler64" }
$clang=Join-Path $armDir 'clang.exe'
$lld=Join-Path $armDir 'ld.lld.exe'
if (!(Test-Path -LiteralPath $clang)) { $clang=(Get-Command clang.exe -ErrorAction SilentlyContinue).Source }
if (!(Test-Path -LiteralPath $lld)) { $lld=(Get-Command ld.lld.exe -ErrorAction SilentlyContinue).Source }
if (!$clang -or !(Test-Path -LiteralPath $clang) -or !$lld -or !(Test-Path -LiteralPath $lld)) {
    throw ('The ARM64 package needs the LLVM-MinGW toolchain. Use ' +
        'aarch64-w64-mingw32-g++ from https://github.com/mstorsjo/llvm-mingw as -CompilerArm64.')
}
$root=Split-Path -Parent (Split-Path -Parent $clang)
$armLib=Join-Path $root 'aarch64-w64-mingw32\lib\libkernel32.a'
$x64Lib=Join-Path $root 'x86_64-w64-mingw32\lib\libkernel32.a'
foreach ($path in $armLib,$x64Lib) {
    if (!(Test-Path -LiteralPath $path)) { throw "Missing LLVM-MinGW import library: $path" }
}
$wrapperSource=Join-Path $PSScriptRoot '..\native\arm64x_wrapper.cpp'
$configSource=Join-Path $PSScriptRoot '..\native\arm64x_load_config.cpp'
$helperSource=Join-Path $PSScriptRoot '..\native\arm64x_helper.S'
foreach ($path in $wrapperSource,$configSource,$helperSource) {
    if (!(Test-Path -LiteralPath $path)) { throw "Missing ARM64X source: $path" }
}
$work=Join-Path $env:TEMP ('finput-arm64x-'+[guid]::NewGuid())
$null=[IO.Directory]::CreateDirectory($work)
try {
    $wrapper=Join-Path $work 'arm64x_wrapper.cpp'
    Copy-Item -LiteralPath $wrapperSource -Destination $wrapper
    $x64Name=[IO.Path]::GetFileName($X64Dll)
    $arm64Name=[IO.Path]::GetFileName($Arm64Dll)
    $x64Header=Join-Path $work 'target-x64.h'
    $arm64Header=Join-Path $work 'target-arm64.h'
    [IO.File]::WriteAllText($x64Header, "#pragma once`r`n#define TARGET_NAME L`"$x64Name`"`r`n", [Text.ASCIIEncoding]::new())
    [IO.File]::WriteAllText($arm64Header, "#pragma once`r`n#define TARGET_NAME L`"$arm64Name`"`r`n", [Text.ASCIIEncoding]::new())
    $def=Join-Path $work 'tip.def'
    [IO.File]::WriteAllText($def, "EXPORTS`r`n  DllGetClassObject`r`n  DllCanUnloadNow`r`n", [Text.ASCIIEncoding]::new())
    $image=Join-Path $work 'tip64.dll'
    function Compile([string]$compiler,[string]$source,[string]$target,[string]$header) {
        $arguments=@('-std=c++17','-O2','-fno-exceptions','-fno-rtti','-c')
        if ($header) { $arguments+=@('-include',$header) }
        & $compiler @arguments $source -o $target
        if ($LASTEXITCODE) { throw "Compilation failed for $target" }
    }
    Compile $x64Compiler $wrapper (Join-Path $work 'wrapper-x64.obj') $x64Header
    Compile $armCompiler $wrapper (Join-Path $work 'wrapper-arm64.obj') $arm64Header
    Compile $x64Compiler $configSource (Join-Path $work 'config-x64.obj') $null
    Compile $armCompiler $configSource (Join-Path $work 'config-arm64.obj') $null
    & $clang --target=arm64ec-w64-windows-gnu -c $helperSource -o (Join-Path $work 'helper.obj')
    if ($LASTEXITCODE) { throw 'Compilation failed for the ARM64X helper' }
    Push-Location $work
    try {
        # The two views have separate export tables. Native COM activation
        # needs the same class factory entry points as an emulated x64 host.
        & $lld -flavor link /dll /noentry /nodefaultlib /machine:arm64x "/def:$def" "/defarm64native:$def" `
            "/out:$image" (Join-Path $work 'wrapper-x64.obj') (Join-Path $work 'wrapper-arm64.obj') `
            (Join-Path $work 'config-x64.obj') (Join-Path $work 'config-arm64.obj') `
            (Join-Path $work 'helper.obj') $x64Lib $armLib
    } finally { Pop-Location }
    if ($LASTEXITCODE) { throw 'Could not link the ARM64X input component' }
    if (!(Test-Path -LiteralPath $image)) { throw 'The ARM64X input component was not created' }
    # Both views need a load configuration so the loader knows this is a
    # hybrid image; the rest of the PE must be a 64-bit ARM64 image.
    $bytes=[IO.File]::ReadAllBytes($image)
    if ($bytes.Length -lt 0x200) { throw 'The ARM64X input component is truncated' }
    $pe=[BitConverter]::ToInt32($bytes,0x3C)
    if ([BitConverter]::ToUInt32($bytes,$pe) -ne 0x4550 -or
        [BitConverter]::ToUInt16($bytes,$pe+4) -ne 0xAA64 -or
        [BitConverter]::ToUInt16($bytes,$pe+24) -ne 0x20B) {
        throw 'The ARM64X input component is not a PE32+ ARM64 image'
    }
    $opt=$pe+24
    $sections=[BitConverter]::ToUInt16($bytes,$pe+6)
    $optSize=[BitConverter]::ToUInt16($bytes,$pe+20)
    $loadRva=[BitConverter]::ToUInt32($bytes,$opt+192)
    $loadSize=[BitConverter]::ToUInt32($bytes,$opt+196)
    function Find-Offset([int]$rva) {
        $table=$opt+$optSize
        for ($i=0;$i -lt $sections;$i++) {
            $at=$table+$i*40
            $size=[BitConverter]::ToUInt32($bytes,$at+8)
            $address=[BitConverter]::ToUInt32($bytes,$at+12)
            $raw=[BitConverter]::ToUInt32($bytes,$at+20)
            if ($rva -ge $address -and $rva -lt $address+$size) { return $raw+$rva-$address }
        }
        return -1
    }
    $nativeExports=[BitConverter]::ToUInt32($bytes,$opt+112)
    if (!$nativeExports -or (Find-Offset $nativeExports) -lt 0) {
        throw 'The ARM64X input component has no native ARM64 export table'
    }
    $loadOffset=Find-Offset $loadRva
    if ($loadRva -eq 0 -or $loadSize -lt 224 -or $loadOffset -lt 0) {
        throw 'The ARM64X input component has no valid load configuration'
    }
    # Verify the ARM64X dynamic relocation table points the x64/EC view at a
    # load configuration with a populated CHPEMetadataPointer inside the image.
    $imageBase=[BitConverter]::ToUInt64($bytes,$opt+24)
    $dvrtOffset=[BitConverter]::ToUInt32($bytes,$loadOffset+0xE0)
    $dvrtSection=[BitConverter]::ToUInt16($bytes,$loadOffset+0xE4)
    if ($dvrtSection -eq 0 -or $dvrtSection -gt $sections) {
        throw 'The ARM64X input component has no dynamic relocation table'
    }
    $dvrtSectionHeader=$opt+$optSize+($dvrtSection-1)*40
    $dvrtRaw=[BitConverter]::ToUInt32($bytes,$dvrtSectionHeader+20)+$dvrtOffset
    $dvrtVersion=[BitConverter]::ToUInt32($bytes,$dvrtRaw)
    $dvrtSize=[BitConverter]::ToUInt32($bytes,$dvrtRaw+4)
    if ($dvrtVersion -ne 1 -or $dvrtSize -lt 16) {
        throw 'The ARM64X input component has an invalid dynamic relocation table'
    }
    $loadConfigRvaField=$opt+192
    $ecLoadRva=0
    $pos=$dvrtRaw+8
    $dvrtEnd=$dvrtRaw+8+$dvrtSize
    while ($pos+16 -le $dvrtEnd) {
        $symbol=[BitConverter]::ToUInt64($bytes,$pos)
        $baseSize=[BitConverter]::ToUInt32($bytes,$pos+8)
        $blockStart=$pos+12
        $blockEnd=$blockStart+$baseSize
        if ($symbol -eq 6) {
            # IMAGE_DYNAMIC_RELOCATION_ARM64X
            $cur=$blockStart
            while ($cur+8 -le $blockEnd) {
                $pageRva=[BitConverter]::ToUInt32($bytes,$cur)
                $pageSize=[BitConverter]::ToUInt32($bytes,$cur+4)
                $entryPos=$cur+8
                $pageEnd=$cur+$pageSize
                while ($entryPos+2 -le $pageEnd) {
                    $meta=[BitConverter]::ToUInt16($bytes,$entryPos)
                    $entryPos+=2
                    if ($meta -eq 0) { continue }
                    $offset=$meta -band 0xFFF
                    $type=($meta -shr 12) -band 3
                    $size=1 -shl (($meta -shr 14) -band 3)
                    $targetRva=$pageRva+$offset
                    if ($type -eq 1) {
                        if ($targetRva -eq $loadConfigRvaField -and $size -eq 4) {
                            $ecLoadRva=[BitConverter]::ToUInt32($bytes,$entryPos)
                        }
                        $entryPos+=$size
                    } elseif ($type -eq 2) {
                        $entryPos+=2
                    }
                }
                $cur=$pageEnd
            }
        }
        $pos=$blockEnd
    }
    $ecLoadOffset=if ($ecLoadRva -ne 0) { Find-Offset $ecLoadRva } else { -1 }
    if ($ecLoadOffset -lt 0) {
        throw 'The ARM64X input component is missing its x64/EC load configuration'
    }
    $chpePtr=[BitConverter]::ToUInt64($bytes,$ecLoadOffset+0xC8)
    $chpeRva=if ($chpePtr -gt $imageBase) { [int]($chpePtr - $imageBase) } else { 0 }
    if ($chpeRva -le 0 -or (Find-Offset $chpeRva) -lt 0) {
        throw 'The ARM64X input component has no CHPE metadata'
    }
    Copy-Item -LiteralPath $image -Destination $Output -Force
} finally {
    if ([IO.Directory]::Exists($work)) { [IO.Directory]::Delete($work,$true) }
}
