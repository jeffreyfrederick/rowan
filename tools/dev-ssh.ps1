# Private SSH server for testing tunnels. Listens on 127.0.0.1 only, runs as you,
# and lets in only the keys it makes, so it can't be used as a way into this machine.
#   tools/dev-ssh.ps1 start     installs Microsoft's OpenSSH on first run, starts
#   tools/dev-ssh.ps1 stop
#   tools/dev-ssh.ps1 status
#   tools/dev-ssh.ps1 reset     stops it and deletes its keys
#   tools/dev-ssh.ps1 rekey     gives it a new host key, restarting it if it runs
# Then run the core tests with ROWAN_TEST_SSH_PORT=2222 and ROWAN_SSH_DIR set to
# the client folder it prints, next to ROWAN_TEST_PG_PORT for dev-postgres.ps1.
#
# -Name runs a second server beside it, with its own port, folder and keys, for
# tests that stop, kill or re-key it without touching the shared one:
#   tools/dev-ssh.ps1 start -Name fail -Port 2223
# Its client folder also holds id_ed25519_stranger, a key the server doesn't know.
param(
    [ValidateSet('start', 'stop', 'status', 'reset', 'rekey')] [string] $Action = 'start',
    [int] $Port = 2222,
    [ValidatePattern('^[A-Za-z0-9_-]*$')] [string] $Name = '',
    [string] $Version = 'v9.5.0.0p1-Beta',
    [string] $ZipPath
)
$ErrorActionPreference = 'Stop'

$passphrase = 'rowan_dev'
$url = "https://github.com/PowerShell/Win32-OpenSSH/releases/download/$Version/OpenSSH-Win64.zip"

$root = Join-Path $env:LOCALAPPDATA 'Rowan-dev\ssh'
$bin = Join-Path $root 'OpenSSH-Win64'
$instance = if ($Name) { Join-Path $root $Name } else { $root }
$server = Join-Path $instance 'server'
$client = Join-Path $instance 'client'
$config = Join-Path $server 'sshd_config'
$pidFile = Join-Path $server 'sshd.pid'
$log = Join-Path $server 'sshd.log'

function Get-ServerProcess {
    if (-not (Test-Path $pidFile)) { return $null }
    $id = [int](Get-Content $pidFile -ErrorAction SilentlyContinue | Select-Object -First 1)
    if (-not $id) { return $null }
    Get-Process -Id $id -ErrorAction SilentlyContinue
}

# Every sshd this server started: its listener and each session under it.
function Get-ServerTree {
    $all = @(Get-CimInstance Win32_Process -Filter "Name like 'sshd%'")
    $ids = @{}
    $proc = Get-ServerProcess
    if ($proc) { $ids[[int]$proc.Id] = $true }
    # A listener started by hand, or one whose pid file is gone, still names its config.
    foreach ($p in $all) {
        if ($p.CommandLine -and $p.CommandLine.Contains($config)) { $ids[[int]$p.ProcessId] = $true }
    }
    do {
        $grew = $false
        foreach ($p in $all) {
            if (-not $ids.ContainsKey([int]$p.ProcessId) -and $ids.ContainsKey([int]$p.ParentProcessId)) {
                $ids[[int]$p.ProcessId] = $true
                $grew = $true
            }
        }
    } while ($grew)
    $ids.Keys
}

# Microsoft signs its builds; a zip whose sshd isn't signed by Microsoft is refused.
function Install-Server {
    if (Test-Path (Join-Path $bin 'sshd.exe')) { return }
    New-Item -ItemType Directory -Force $root | Out-Null
    $zip = $ZipPath
    if (-not $zip) {
        $zip = Join-Path $root 'OpenSSH-Win64.zip'
        Write-Host "Downloading OpenSSH $Version"
        Invoke-WebRequest $url -OutFile $zip
    }
    $unpack = Join-Path $root 'unpack'
    Remove-Item -Recurse -Force $unpack -ErrorAction SilentlyContinue
    Expand-Archive $zip $unpack
    $sshd = Get-ChildItem $unpack -Recurse -Filter sshd.exe | Select-Object -First 1
    $signature = Get-AuthenticodeSignature $sshd.FullName
    if ($signature.Status -ne 'Valid' -or $signature.SignerCertificate.Subject -notmatch 'O=Microsoft Corporation') {
        Remove-Item -Recurse -Force $unpack
        throw "sshd.exe in $zip isn't signed by Microsoft; not installing it"
    }
    Move-Item $sshd.Directory.FullName $bin
    Remove-Item -Recurse -Force $unpack
}

function New-Key([string] $path, [string] $secret) {
    if (Test-Path $path) { return }
    # Windows PowerShell 5 drops an empty argument on its way to a program.
    if (-not $secret -and $PSVersionTable.PSVersion.Major -lt 7) { $secret = '""' }
    & (Join-Path $bin 'ssh-keygen.exe') -q -t ed25519 -N $secret -f $path | Out-Null
}

function Initialize-Keys {
    New-Item -ItemType Directory -Force $server, $client | Out-Null
    $hostKey = Join-Path $server 'ssh_host_ed25519_key'
    New-Key $hostKey ''
    # One key without a passphrase, one with, for both sign-in paths.
    $plain = Join-Path $client 'id_ed25519'
    $locked = Join-Path $client 'id_ed25519_pass'
    New-Key $plain ''
    New-Key $locked $passphrase
    # A key the server turns down, for a named server's failure tests.
    if ($Name) { New-Key (Join-Path $client 'id_ed25519_stranger') '' }
    $authorized = Join-Path $server 'authorized_keys'
    Set-Content $authorized -Encoding ascii @((Get-Content "$plain.pub"), (Get-Content "$locked.pub"))
    $fwd = { param($p) $p -replace '\\', '/' }
    Set-Content $config -Encoding ascii @(
        "Port $Port",
        'ListenAddress 127.0.0.1',
        "HostKey $(& $fwd $hostKey)",
        "AuthorizedKeysFile $(& $fwd $authorized)",
        "PidFile $(& $fwd $pidFile)",
        'PubkeyAuthentication yes',
        'PasswordAuthentication no',
        'KbdInteractiveAuthentication no',
        'AllowTcpForwarding local',
        'PermitOpen 127.0.0.1:* localhost:*',
        'PermitTTY no',
        'StrictModes no',
        'SyslogFacility LOCAL0',
        'LogLevel INFO',
        "AllowUsers $env:USERNAME")
}

switch ($Action) {
    'start' {
        if (Get-ServerProcess) { Write-Host "Already running on 127.0.0.1:$Port"; break }
        Install-Server
        Initialize-Keys
        $proc = Start-Process (Join-Path $bin 'sshd.exe') -WindowStyle Hidden -PassThru `
            -ArgumentList @('-D', '-f', "`"$config`"", '-E', "`"$log`"")
        Start-Sleep -Seconds 1
        if ($proc.HasExited) { throw "sshd stopped at once; see $log" }
        Set-Content $pidFile $proc.Id
        Write-Host "Running on 127.0.0.1:$Port as $env:USERNAME"
        Write-Host "  `$env:ROWAN_TEST_SSH_PORT = '$Port'"
        Write-Host "  `$env:ROWAN_SSH_DIR = '$client'"
    }
    'stop' {
        # Each open session has an sshd of its own; end those too, as a server going
        # down would. Only this server's: another may be running beside it.
        foreach ($id in @(Get-ServerTree)) { Stop-Process -Id $id -Force -ErrorAction SilentlyContinue }
        Remove-Item $pidFile -ErrorAction SilentlyContinue
        Write-Host 'Stopped'
    }
    'status' {
        if (Get-ServerProcess) { Write-Host "Running on 127.0.0.1:$Port" } else { Write-Host 'Not running' }
    }
    'reset' {
        & $PSCommandPath stop -Port $Port -Name $Name
        Remove-Item -Recurse -Force $server, $client -ErrorAction SilentlyContinue
        if ($Name) { Remove-Item -Recurse -Force $instance -ErrorAction SilentlyContinue }
        Write-Host 'Keys deleted; the next start makes new ones'
    }
    'rekey' {
        # A new host key, as a reinstalled server has: clients that knew the old one must refuse it.
        $running = [bool](Get-ServerProcess)
        if ($running) { & $PSCommandPath stop -Port $Port -Name $Name }
        Remove-Item (Join-Path $server 'ssh_host_ed25519_key*') -Force -ErrorAction SilentlyContinue
        Initialize-Keys
        Write-Host 'New host key made'
        if ($running) { & $PSCommandPath start -Port $Port -Name $Name }
    }
}
