# Shows the Pi's live CAN stream (canlogd, TCP 9000). Run it in two windows for the two-client demo.
# Usage: .\stream.ps1 [-Pi <ip>] [-Count <lines>] [-FindOnly]
#   Without -Pi it finds the Pi on the Ethernet share by its MAC. -FindOnly prints the IP and the ssh command.
param([string]$Pi, [int]$Count = 0, [switch]$FindOnly)

$PiMac = 'b8-27-eb-c9-37-7a'
$Port = 9000
$MaxLine = 200
$ConnectMs = 1000

# Returns an open TcpClient to ip:port, or $null after the timeout
function Connect-Pi([string]$ip) {
    $c = New-Object System.Net.Sockets.TcpClient
    $task = $c.ConnectAsync($ip, $Port)
    if ($task.Wait($ConnectMs) -and $c.Connected) {
        return $c
    }
    $c.Close()
    return $null
}

$addr = $null
if ($Pi) {
    if (-not [System.Net.IPAddress]::TryParse($Pi, [ref]$addr)) {
        Write-Host "not an IP address: $Pi"
        exit 2
    }
    $candidates = @($Pi)
} else {
    # arp keeps old leases for the same MAC, so try each one
    $candidates = @(arp -a -N 192.168.137.1 | Select-String $PiMac | ForEach-Object { ($_ -split '\s+')[1] })
}

$client = $null
foreach ($ip in $candidates) {
    $client = Connect-Pi $ip
    if ($client) {
        $Pi = $ip
        break
    }
}
if (-not $client) {
    Write-Host "Pi not reachable on port $Port (tried: $($candidates -join ', '))"
    exit 1
}

if ($FindOnly) {
    $client.Close()
    Write-Host "Pi: $Pi    ssh root@$Pi"
    exit 0
}

Write-Host "connected to $Pi`:$Port (Ctrl+C to stop)"
$reader = New-Object System.IO.StreamReader($client.GetStream())
$n = 0
try {
    while (($line = $reader.ReadLine()) -ne $null) {
        if ($line.Length -gt $MaxLine) {
            $line = $line.Substring(0, $MaxLine)
        }
        Write-Host $line
        $n++
        if ($Count -gt 0 -and $n -ge $Count) {
            break
        }
    }
} finally {
    $reader.Close()
    $client.Close()
}
