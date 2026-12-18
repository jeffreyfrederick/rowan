# Private Postgres for development and live tests. Listens on 127.0.0.1 only.
#   tools/dev-postgres.ps1 start     installs on first run, loads test data, starts
#   tools/dev-postgres.ps1 stop
#   tools/dev-postgres.ps1 status
#   tools/dev-postgres.ps1 reset     stops it and deletes the data
param(
    [ValidateSet('start', 'stop', 'status', 'reset')] [string] $Action = 'start',
    [string] $ZipPath
)
$ErrorActionPreference = 'Stop'

$port = 55432
$devUser = 'rowan_dev'
$devPassword = 'rowan_dev'
$certUser = 'rowan_cert'
$version = '17.12-2'
$url = "https://get.enterprisedb.com/postgresql/postgresql-$version-windows-x64-binaries.zip"
$sha256 = '520C8C6F19ABB3B31FA83EC5E486E2F769EEDD7593D94E60A7CDA8A5BFB4DF91'

$root = Join-Path $env:LOCALAPPDATA 'Rowan-dev\postgres'
$bin = Join-Path $root 'pgsql\bin'
$data = Join-Path $root 'data'
$log = Join-Path $root 'server.log'
$seed = Join-Path $PSScriptRoot '..\tests\seed.sql'

$ssl = Join-Path $root 'ssl'

# A throwaway CA signs the server's cert and a client cert, so every sslmode
# and cert login can be tested. Clients verify with ssl\ca.crt; the client
# files log in as $certUser. Needs openssl, which Git for Windows ships.
function Initialize-Ssl {
    $openssl = (Get-Command openssl.exe -ErrorAction SilentlyContinue).Source
    if (-not $openssl) {
        $git = (Get-Command git.exe -ErrorAction SilentlyContinue).Source
        if ($git) { $openssl = Join-Path (Split-Path (Split-Path $git)) 'usr\bin\openssl.exe' }
    }
    if (-not $openssl -or -not (Test-Path $openssl)) { Write-Host 'openssl not found; SSL stays off'; return $false }
    New-Item -ItemType Directory -Force $ssl | Out-Null
    Push-Location $ssl
    $global:LASTEXITCODE = 0
    try {
        if (-not (Test-Path ca.crt)) {
            & $openssl req -x509 -newkey rsa:2048 -nodes -days 3650 -subj '/CN=Rowan Dev CA' -keyout ca.key -out ca.crt 2>&1 | Out-Null
        }
        if (-not (Test-Path server.crt)) {
            Set-Content server.ext -Encoding ascii @(
                'subjectAltName=DNS:localhost,IP:127.0.0.1',
                'basicConstraints=CA:FALSE',
                'extendedKeyUsage=serverAuth')
            & $openssl req -newkey rsa:2048 -nodes -subj '/CN=localhost' -keyout server.key -out server.csr 2>&1 | Out-Null
            & $openssl x509 -req -in server.csr -CA ca.crt -CAkey ca.key -CAcreateserial -days 3650 -extfile server.ext -out server.crt 2>&1 | Out-Null
        }
        if (-not (Test-Path client.crt)) {
            Set-Content client.ext -Encoding ascii @('basicConstraints=CA:FALSE', 'extendedKeyUsage=clientAuth')
            & $openssl req -newkey rsa:2048 -nodes -subj "/CN=$certUser" -keyout client.key -out client.csr 2>&1 | Out-Null
            & $openssl x509 -req -in client.csr -CA ca.crt -CAkey ca.key -CAcreateserial -days 3650 -extfile client.ext -out client.crt 2>&1 | Out-Null
            # The same key, encrypted, for the key password path.
            & $openssl pkey -in client.key -aes256 -passout "pass:$devPassword" -out client-encrypted.key 2>&1 | Out-Null
        }
        if ($global:LASTEXITCODE) { throw 'Creating the dev certificates failed' }
    } finally { Pop-Location }
    return $true
}

# $certUser logs in only with a client certificate.
function Set-CertLogin {
    $hba = Join-Path $data 'pg_hba.conf'
    $rules = Get-Content $hba
    if ($rules -match $certUser) { return }
    Set-Content $hba -Encoding ascii @(
        "hostnossl all $certUser 127.0.0.1/32 reject",
        "hostssl all $certUser 127.0.0.1/32 cert")
    Add-Content $hba $rules
}

# The role the user-management tests make signs in with its password, so the
# SCRAM verifier Rowan writes gets checked; every other role here is trusted.
function Set-RoleTestLogin {
    $hba = Join-Path $data 'pg_hba.conf'
    $rules = Get-Content $hba
    if ($rules -match 'rowan_test_role') { return $false }
    Set-Content $hba -Encoding ascii @('host all rowan_test_role 127.0.0.1/32 scram-sha-256')
    Add-Content $hba $rules
    return $true
}

function Test-Running { & "$bin\pg_ctl.exe" -D $data status *> $null; $LASTEXITCODE -eq 0 }

function Install-Server {
    New-Item -ItemType Directory -Force $root | Out-Null
    $zip = $ZipPath
    if (-not $zip) {
        $zip = Join-Path $root 'postgres.zip'
        Write-Host 'Downloading Postgres...'
        curl.exe -sSL -o $zip $url
    }
    if ((Get-FileHash $zip -Algorithm SHA256).Hash -ne $sha256) { throw "Checksum mismatch for $zip" }
    tar -xf $zip -C $root pgsql/bin pgsql/lib pgsql/share
}

function Initialize-Data {
    & "$bin\initdb.exe" -D $data -U postgres -A trust -E UTF8 --locale=C | Out-Null
    if ($LASTEXITCODE) { throw 'initdb failed' }
    # The dev role logs in with a real password, so auth paths get exercised.
    $hba = Join-Path $data 'pg_hba.conf'
    $rules = Get-Content $hba
    Set-Content $hba @("host all $devUser 127.0.0.1/32 scram-sha-256") -Encoding ascii
    Add-Content $hba $rules
}

switch ($Action) {
    'start' {
        if (-not (Test-Path "$bin\pg_ctl.exe")) { Install-Server }
        $fresh = -not (Test-Path $data)
        if ($fresh) { Initialize-Data }
        $roleRule = Set-RoleTestLogin
        if (Test-Running) {
            if ($roleRule) { & "$bin\pg_ctl.exe" -D $data reload | Out-Null }
            Write-Host "Already running on 127.0.0.1:$port"
            return
        }
        $options = "-p $port -c listen_addresses=127.0.0.1 -c shared_buffers=512MB"
        $sslOn = Initialize-Ssl
        if ($sslOn) {
            # Relative paths resolve against the data directory.
            Copy-Item "$ssl\server.crt", "$ssl\server.key", "$ssl\ca.crt" $data -Force
            $options += ' -c ssl=on -c ssl_ca_file=ca.crt'
            Set-CertLogin
        }
        # Detached: the server would inherit a piped handle and hold it open forever.
        Start-Process "$bin\pg_ctl.exe" -WindowStyle Hidden -ArgumentList @('-D', "`"$data`"", '-l', "`"$log`"", '-o', "`"$options`"", 'start')
        $ready = $false
        foreach ($attempt in 1..60) {
            & "$bin\pg_isready.exe" -h 127.0.0.1 -p $port *> $null
            if ($LASTEXITCODE -eq 0) { $ready = $true; break }
            Start-Sleep -Milliseconds 500
        }
        if (-not $ready) { throw "Server failed to start; see $log" }
        if ($fresh) {
            Write-Host 'Loading test data (5M rows, about a minute)...'
            & "$bin\psql.exe" -h 127.0.0.1 -p $port -U postgres -q -v ON_ERROR_STOP=1 -f $seed
            if ($LASTEXITCODE) { throw 'Seeding failed' }
        }
        if ($sslOn) {
            $sql = "DO `$`$BEGIN IF NOT EXISTS (SELECT FROM pg_roles WHERE rolname = '$certUser') THEN CREATE ROLE $certUser LOGIN; END IF; END`$`$"
            & "$bin\psql.exe" -h 127.0.0.1 -p $port -U postgres -d postgres -q -v ON_ERROR_STOP=1 -c $sql
            if ($LASTEXITCODE) { throw "Creating $certUser failed" }
        }
        Write-Host "Ready: host 127.0.0.1, port $port, database rowan_test, user $devUser, password $devPassword"
        if ($sslOn) { Write-Host "SSL on; verify with $ssl\ca.crt, log in as $certUser with $ssl\client.crt" }
    }
    'stop' {
        if (Test-Running) { & "$bin\pg_ctl.exe" -D $data -m fast -w stop | Out-Null }
        Write-Host 'Stopped'
    }
    'status' {
        if ((Test-Path "$bin\pg_ctl.exe") -and (Test-Running)) { Write-Host "Running on 127.0.0.1:$port" }
        else { Write-Host 'Not running' }
    }
    'reset' {
        if ((Test-Path "$bin\pg_ctl.exe") -and (Test-Running)) { & "$bin\pg_ctl.exe" -D $data -m fast -w stop | Out-Null }
        if (Test-Path $data) { Remove-Item $data -Recurse -Force }
        Write-Host 'Data removed; the next start rebuilds it'
    }
}
