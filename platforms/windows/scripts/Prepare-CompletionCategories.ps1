param([Parameter(Mandatory=$true)][string]$Destination)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\Profile.ps1"
. "$PSScriptRoot\Download.ps1"

$cache = [IO.Directory]::CreateDirectory("$PSScriptRoot\..\.cache").FullName
$countryVersion = 'b308798e6a52c231b192eec2fcefeb886a7e16bc'
$countries = Join-Path $cache "completion-countries-$countryVersion.json"
$countryUrl = "https://raw.githubusercontent.com/mledoze/countries/$countryVersion/countries.json"
Save-FinputDownload $countryUrl $countries '58B5C76BFE021F534144A50B6DF800F153182D83E0DB053D846208AFC8B0FF62' 1398344
$cedict = Join-Path $cache 'cc-cedict-20261007032622.txt.gz'
$cedictUrl = 'https://github.com/oxalis-ink/cc-cedict/releases/download/1.0%2B20261007032622/cedict_1_0_ts_utf-8_mdbg.txt.gz'
Save-FinputDownload $cedictUrl $cedict '00E6C188DF0056C42C0448386D0B4F532AA805D9FDD87AEF139F72B421ACE2F4' 3979067

# These sources supply categories only. Finput's conversion dictionaries supply
# all displayed text and readings.
$rows = [Collections.Generic.SortedSet[string]]::new([StringComparer]::Ordinal)
$languages = @{zho = 'zh'; jpn = 'ja'}
foreach ($country in (ConvertFrom-Json -InputObject ([IO.File]::ReadAllText($countries)))) {
    if (!$country.independent) { continue }
    foreach ($locale in $languages.Keys) {
        $name = $country.translations.$locale
        if ($name.official -and $name.official -cne $name.common) {
            $null = $rows.Add($languages[$locale] + [char]9 + $name.official)
        }
    }
}

$compressed = [IO.File]::OpenRead($cedict)
try {
    $entries = [IO.StreamReader]::new([IO.Compression.GZipStream]::new(
        $compressed, [IO.Compression.CompressionMode]::Decompress))
    try {
        while ($null -ne ($line = $entries.ReadLine())) {
            if ($line.Contains('(idiom)') -and $line -cmatch '^\S+ (\S+) \[') {
                $null = $rows.Add('zh' + [char]9 + $Matches[1])
            }
        }
    } finally {
        $entries.Dispose()
    }
} finally {
    $compressed.Dispose()
}

foreach ($file in 'JapaneseExpressions.tsv','JapanesePhrases.tsv') {
    foreach ($line in [IO.File]::ReadLines("$PSScriptRoot\..\tools\$file")) {
        if ($line -cmatch '^([^#@\t][^\t]*)\t') { $null = $rows.Add('ja' + [char]9 + $Matches[1]) }
    }
}
Write-AtomicText (Join-Path $Destination 'finput_completion_categories.tsv') (($rows -join [char]10) + [char]10)
