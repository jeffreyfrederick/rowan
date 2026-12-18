# Builds with MSVC + Qt and launches the app. -NoLaunch only builds.
param(
    [ValidateSet('Debug', 'Release')] [string] $Config = 'Debug',
    [string] $Target = 'rowan',
    [switch] $NoLaunch
)
$ErrorActionPreference = 'Stop'

$repo = Split-Path $PSScriptRoot -Parent
if (-not $env:QT_ROOT) { $env:QT_ROOT = 'C:\Qt\6.11.1\msvc2022_64' }
if (-not (Test-Path "$env:QT_ROOT\bin\Qt6Core.dll")) { throw "Qt not found at $env:QT_ROOT; set QT_ROOT" }

if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $vs = & $vswhere -latest -products * -property installationPath
    $vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
    cmd /c "`"$vcvars`" >nul && set" | ForEach-Object {
        if ($_ -match '^([^=]+)=(.*)$') { Set-Item "env:$($Matches[1])" $Matches[2] }
    }
}
if (-not $env:VCPKG_ROOT) { $env:VCPKG_ROOT = $env:VCPKG_INSTALLATION_ROOT }
if (-not $env:VCPKG_ROOT) {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $env:VCPKG_ROOT = Join-Path (& $vswhere -latest -products * -property installationPath) 'VC\vcpkg'
}
if (-not (Get-Command ninja.exe -ErrorAction SilentlyContinue)) { $env:PATH = "C:\Qt\Tools\Ninja;$env:PATH" }
$env:PATH = "$env:QT_ROOT\bin;$env:PATH"

$preset = "x64-$($Config.ToLower())"
Push-Location $repo
try {
    cmake --preset $preset
    if ($LASTEXITCODE) { throw 'configure failed' }
    cmake --build "out/build/$preset" --target $Target
    if ($LASTEXITCODE) { throw 'build failed' }
    if (-not $NoLaunch) {
        $exe = Get-ChildItem "out/build/$preset" -Recurse -Filter "$Target.exe" | Select-Object -First 1
        Start-Process $exe.FullName
    }
} finally {
    Pop-Location
}
