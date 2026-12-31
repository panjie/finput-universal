param([Parameter(Mandatory=$true)][string]$Destination, [string]$RuntimeSource)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\Download.ps1"
$cache = [IO.Directory]::CreateDirectory("$PSScriptRoot\..\.cache").FullName

$models = @(
    @{
        Name = 'finput-zh-v1.safetensors'
        Url = 'https://github.com/metasequoiaime/chinese-ime-lm/releases/download/rerank-v2-safetensors/rerank-6x256.safetensors'
        Hash = '6582643F0AA6F28D07717D752B20ADF09F92AE240C6813BC48E35C016DF64DFE'
        Size = 8420392
    },
    @{
        Name = 'finput-zh-rerank-v1.safetensors'
        Url = 'https://github.com/metasequoiaime/chinese-ime-lm/releases/download/rerank-v2-safetensors/rerank-8x448.safetensors'
        Hash = '94F76E88F8A3FCA46C8B1E704F189CE32FEDD24D1EA281508733EE3CAB986B84'
        Size = 25710000
    }
)

foreach ($m in $models) {
    $output = Join-Path $Destination $m.Name
    $cached = Join-Path $cache $m.Name
    $sources = @($output, $cached)
    if ($RuntimeSource) { $sources += "$RuntimeSource/data/$($m.Name)" }
    $copied = $false
    foreach ($source in $sources) {
        if (Test-FinputDownload $source $m.Hash $m.Size) {
            if ([IO.Path]::GetFullPath($source) -ne [IO.Path]::GetFullPath($output)) {
                Copy-Item -LiteralPath $source -Destination $output -Force
            }
            $copied = $true
            break
        }
    }
    if (!$copied) {
        Save-FinputDownload $m.Url $cached $m.Hash $m.Size
        Copy-Item -LiteralPath $cached -Destination $output -Force
    }
}
