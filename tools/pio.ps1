# Run PlatformIO for one env with the toolchain that env names in platformio.ini
# (platform = ${core2.platform} or ${core3.platform}).
#
#   powershell -File tools\pio.ps1 -e ws_lcd_200            # build
#   powershell -File tools\pio.ps1 -e ws_lcd_200 -t upload  # any extra pio args pass through
#
# core2 (Arduino 2.0.17): the default ~/.platformio install and its pio.exe, .pio/ workspace.
# core3 (Arduino 3.x, pioarduino): its own core dir ~/.platformio-core3, PlatformIO Core 6.2
# in ~/.platformio-core3-venv (created on first use) and the .pio-core3/ workspace. The two
# platforms break each other's packages in a shared core dir, and a different core dir
# changes the project checksum, which wipes every other env's build in a shared workspace.
# Firmware of a core3 env therefore lands in .pio-core3/build/<env>/.

param(
  [Parameter(Mandatory = $true)][Alias('e')][string]$Environment,
  [Parameter(ValueFromRemainingArguments = $true)][string[]]$Rest
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$core3PioVersion = '6.2.0'

$core = $null
$files = @(Join-Path $repo 'platformio.ini') + (Get-ChildItem (Join-Path $repo 'boards') -Filter *.ini | ForEach-Object FullName)
foreach ($f in $files) {
  $text = (Get-Content $f -Raw) -replace "`r`n", "`n"
  $m = [regex]::Match($text, "(?ms)^\[env:$([regex]::Escape($Environment))\]\n(.*?)(?=^\[|\z)")
  if ($m.Success) {
    $c = [regex]::Matches($m.Groups[1].Value, '(?m)^platform\s*=\s*\$\{(core[23])\.platform\}')
    if ($c.Count -ne 1) { throw "env $Environment in $f must name exactly one toolchain (core2/core3)" }
    $core = $c[0].Groups[1].Value
    break
  }
}
if (-not $core) { throw "env $Environment not found" }
# PS 5.1 turns native stderr (gcc warnings, pip notices) into terminating errors under Stop.
$ErrorActionPreference = 'Continue'

if ($core -eq 'core2') {
  $pio = Join-Path $HOME '.platformio\penv\Scripts\pio.exe'
  $env:PLATFORMIO_CORE_DIR = Join-Path $HOME '.platformio'
  Remove-Item Env:PLATFORMIO_WORKSPACE_DIR -ErrorAction SilentlyContinue
} else {
  $venv = Join-Path $HOME '.platformio-core3-venv'
  $pio = Join-Path $venv 'Scripts\pio.exe'
  if (-not (Test-Path $pio)) {
    Write-Host "Creating $venv with PlatformIO Core $core3PioVersion"
    & (Join-Path $HOME '.platformio\penv\Scripts\python.exe') -m venv $venv
    & (Join-Path $venv 'Scripts\python.exe') -m pip install --quiet "platformio==$core3PioVersion"
  }
  $env:PLATFORMIO_CORE_DIR = Join-Path $HOME '.platformio-core3'
  $env:PLATFORMIO_WORKSPACE_DIR = Join-Path $repo '.pio-core3'
}
# pioarduino's installer refuses to run under MSYS (Git Bash).
Remove-Item Env:MSYSTEM -ErrorAction SilentlyContinue

Write-Host "[$core] $Environment -> $pio"
Push-Location $repo
try {
  & $pio run -e $Environment @Rest
  exit $LASTEXITCODE
} finally {
  Pop-Location
}
