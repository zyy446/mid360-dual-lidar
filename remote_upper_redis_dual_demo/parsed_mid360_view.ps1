param(
    [string]$RedisHost = '192.168.192.118',
    [int]$RedisPort = 6379,
    [string]$ChannelPattern = 'mid360:*'
)

$ErrorActionPreference = 'Stop'

function Read-RespObject {
    param([System.IO.StreamReader]$Reader)

    $prefixValue = $Reader.Read()
    if ($prefixValue -lt 0) {
        throw 'Redis connection closed.'
    }

    $prefix = [char]$prefixValue
    $line = $Reader.ReadLine()
    if ($null -eq $line) {
        throw 'Redis connection closed.'
    }

    switch ($prefix) {
        '+' { return $line }
        '-' { throw "Redis error: $line" }
        ':' { return [int]$line }
        '$' {
            $length = [int]$line
            if ($length -lt 0) {
                return $null
            }

            $buffer = New-Object char[] $length
            $offset = 0
            while ($offset -lt $length) {
                $readCount = $Reader.Read($buffer, $offset, $length - $offset)
                if ($readCount -le 0) {
                    throw 'Redis connection closed while reading bulk string.'
                }
                $offset += $readCount
            }

            $cr = $Reader.Read()
            $lf = $Reader.Read()
            if ($cr -ne 13 -or $lf -ne 10) {
                throw 'Invalid RESP terminator.'
            }

            return -join $buffer
        }
        '*' {
            $count = [int]$line
            $items = New-Object object[] $count
            for ($i = 0; $i -lt $count; $i++) {
                $items[$i] = Read-RespObject -Reader $Reader
            }
            return $items
        }
        default { throw "Unsupported RESP prefix: $prefix" }
    }
}

function Show-ParsedMessage {
    param(
        [string]$Channel,
        [string]$Payload
    )

    try {
        $data = $Payload | ConvertFrom-Json -ErrorAction Stop
    }
    catch {
        Write-Host "[WARN] Failed to parse JSON from channel=$Channel"
        return
    }

    $coding = '?'
    if ($null -ne $data.trigger -and $null -ne $data.trigger.coding) {
        $coding = [string]$data.trigger.coding
    }

    $clusterCount = '?'
    if ($null -ne $data.cluster_count) {
        $clusterCount = [string]$data.cluster_count
    }

    $nearestDistance = '?'
    if ($null -ne $data.nearest_obstacle_distance_m) {
        $nearestDistance = [string]$data.nearest_obstacle_distance_m
    }

    $timestamp = Get-Date -Format 'yyyy-MM-dd HH:mm:ss'
    Write-Host "[$timestamp] channel=$Channel coding=$coding cluster_count=$clusterCount nearest_obstacle_distance_m=$nearestDistance"
}

Write-Host '========================================================'
Write-Host ' MID360 Parsed View'
Write-Host " Redis Host      : $RedisHost`:$RedisPort"
Write-Host " Channel Pattern : $ChannelPattern"
Write-Host ' Fields          : coding / cluster_count / nearest_obstacle_distance_m'
Write-Host ' Press Ctrl+C to stop'
Write-Host '========================================================'
Write-Host ''

$client = $null
$stream = $null
$reader = $null

try {
    $client = [System.Net.Sockets.TcpClient]::new()
    $client.Connect($RedisHost, $RedisPort)
    $stream = $client.GetStream()
    $reader = New-Object System.IO.StreamReader($stream, [System.Text.Encoding]::UTF8, $false, 1024, $true)

    $patternLength = [System.Text.Encoding]::UTF8.GetByteCount($ChannelPattern)
    $subscribeCommand = "*2`r`n" +
        "`$10`r`nPSUBSCRIBE`r`n" +
        "`$" + $patternLength + "`r`n" +
        $ChannelPattern + "`r`n"
    $commandBytes = [System.Text.Encoding]::UTF8.GetBytes($subscribeCommand)
    $stream.Write($commandBytes, 0, $commandBytes.Length)
    $stream.Flush()

    while ($true) {
        $message = Read-RespObject -Reader $reader
        if ($message -isnot [System.Array]) {
            continue
        }

        if ($message.Length -ge 3 -and $message[0] -eq 'psubscribe') {
            Write-Host "[OK] subscribed: pattern=$($message[1]) count=$($message[2])"
            continue
        }

        if ($message.Length -ge 4 -and $message[0] -eq 'pmessage') {
            Show-ParsedMessage -Channel $message[2] -Payload $message[3]
        }
    }
}
finally {
    if ($reader) { $reader.Dispose() }
    if ($stream) { $stream.Dispose() }
    if ($client) { $client.Dispose() }
}
