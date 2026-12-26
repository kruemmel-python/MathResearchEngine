param(
    [Parameter(Mandatory = $true)]
    [ValidateNotNullOrEmpty()]
    [string]$RunDirectory,
    [ValidateRange(128, 4096)]
    [int]$MaxOutputTokens = 1536,
    [ValidateRange(1, 65535)]
    [int]$Port = 9381
)

$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($root)) { $root = Split-Path -Parent $PSCommandPath }
if ([string]::IsNullOrWhiteSpace($root)) { throw 'Der Projektpfad des gestarteten Skripts konnte nicht ermittelt werden.' }
$run = [System.IO.Path]::GetFullPath($RunDirectory)
if (!(Test-Path -LiteralPath (Join-Path $run 'manifest.json') -PathType Leaf)) { throw "Kein gültiger AXIOMA-Lauf: $run" }

# The report and every transient file remain below the installation root.
$runtime = Join-Path $root '.runtime'
$logs = Join-Path $runtime 'logs'
$tmp = Join-Path $runtime 'tmp'
$cache = Join-Path $runtime 'cache'
$homeRoot = Join-Path $runtime 'home'
New-Item -ItemType Directory -Force -Path $logs, $tmp, $cache, $homeRoot, (Join-Path $runtime 'appdata') | Out-Null
$env:TEMP = $tmp; $env:TMP = $tmp; $env:HOME = $homeRoot; $env:USERPROFILE = $homeRoot
$env:APPDATA = (Join-Path $runtime 'appdata'); $env:LOCALAPPDATA = $runtime; $env:XDG_CACHE_HOME = $cache
$env:PYTHONPYCACHEPREFIX = (Join-Path $cache 'pycache')

$endpoint = "http://127.0.0.1:$Port"
try { $null = Invoke-RestMethod -Uri "$endpoint/health" -TimeoutSec 2 } catch {
    $service = Join-Path $root 'RUN_AXIOMA_LITERT.ps1'
    $stdout = Join-Path $logs 'axioma-litert.stdout.log'; $stderr = Join-Path $logs 'axioma-litert.stderr.log'
    Start-Process -FilePath 'powershell.exe' -ArgumentList @('-NoProfile','-ExecutionPolicy','Bypass','-File',$service,'-Port',$Port) -WindowStyle Hidden -RedirectStandardOutput $stdout -RedirectStandardError $stderr | Out-Null
    $deadline = (Get-Date).AddSeconds(90)
    do { Start-Sleep -Seconds 2; try { $null = Invoke-RestMethod -Uri "$endpoint/health" -TimeoutSec 2; break } catch {} } while ((Get-Date) -lt $deadline)
    try { $null = Invoke-RestMethod -Uri "$endpoint/health" -TimeoutSec 2 } catch { throw "Der lokale LiteRT-Dienst wurde nicht bereit. Details: $stderr" }
}

$exe = Join-Path $root 'build-axioma\Release\math_research_v03.exe'
if (!(Test-Path -LiteralPath $exe -PathType Leaf)) { throw "Axioma-Executable fehlt: $exe" }
& $exe axioma-export-html $run $endpoint $MaxOutputTokens
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
$report = Join-Path $run 'axioma_report.html'
if (!(Test-Path -LiteralPath $report -PathType Leaf)) { throw 'Der HTML-Bericht wurde nicht erzeugt.' }
Start-Process -FilePath $report
