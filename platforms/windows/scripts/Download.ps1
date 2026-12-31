# Verified build downloads for Windows PowerShell 5.1 and PowerShell 7.
function Test-FinputTransientDownloadError([Exception]$exception) {
    for ($cause = $exception; $cause; $cause = $cause.InnerException) {
        if ($cause -is [Net.WebException]) {
            if ($cause.Status -eq [Net.WebExceptionStatus]::ProtocolError) {
                return ($cause.Response -is [Net.HttpWebResponse] -and
                    [int]$cause.Response.StatusCode -in 408,429,500,502,503,504)
            }
            if ($cause.Status -in 'ConnectFailure','ConnectionClosed','KeepAliveFailure','Timeout',
                'NameResolutionFailure','ProxyNameResolutionFailure','ReceiveFailure','SendFailure','PipelineFailure') {
                return $true
            }
        }
        # PowerShell 7's WebClient can wrap connection errors as UnknownError.
        if ($cause -is [TimeoutException] -or ($cause -is [Net.Sockets.SocketException] -and
            $cause.SocketErrorCode -in 'TimedOut','ConnectionRefused','ConnectionReset','ConnectionAborted',
                'NetworkDown','NetworkUnreachable','NetworkReset','HostDown','HostUnreachable','HostNotFound','TryAgain')) {
            return $true
        }
    }
    return $false
}

function Test-FinputDownload([string]$path, [string]$sha256, [long]$size = -1) {
    return (Test-Path -LiteralPath $path -PathType Leaf) -and
        ($size -lt 0 -or (Get-Item -LiteralPath $path).Length -eq $size) -and
        (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash -eq $sha256
}

function Save-FinputDownload([string]$url, [string]$path, [string]$sha256, [long]$size = -1) {
    if (Test-FinputDownload $path $sha256 $size) { return }

    $temporary = "$path.$([guid]::NewGuid()).tmp"
    try {
        for ($attempt = 1; $attempt -le 3; $attempt++) {
            $client = New-Object Net.WebClient
            try {
                $client.DownloadFile($url, $temporary)
                break
            } catch {
                if ($attempt -eq 3 -or !(Test-FinputTransientDownloadError $_.Exception)) {
                    throw [IO.IOException]::new("Could not download '$url' (attempt $attempt/3): $($_.Exception.GetBaseException().Message)", $_.Exception)
                }
                Write-Warning "Download failed for '$url' (attempt $attempt/3); retrying in $attempt second(s)."
            } finally {
                $client.Dispose()
            }
            [IO.File]::Delete($temporary)
            Start-Sleep -Seconds $attempt
        }

        if (!(Test-FinputDownload $temporary $sha256 $size)) {
            throw "Downloaded file failed SHA-256 or size verification: '$url'."
        }
        # Publish only verified files, on the same volume as the cache. Another
        # build may have filled the cache while this one was downloading.
        try {
            [IO.File]::Move($temporary, $path)
        } catch [IO.IOException] {
            if (![IO.File]::Exists($path)) { throw }
            if (!(Test-FinputDownload $path $sha256 $size)) {
                [IO.File]::Replace($temporary, $path, "$temporary.bak")
            }
        }
    } finally {
        [IO.File]::Delete($temporary)
        [IO.File]::Delete("$temporary.bak")
    }
}
