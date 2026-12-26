param(
    [Parameter(Mandatory = $true)]
    [ValidateNotNullOrEmpty()]
    [string]$Topic,
    # Do not derive this default in the param block: when the native GUI starts
    # PowerShell, $PSScriptRoot is not populated until the script body executes.
    [string]$OutputRoot = '',
    [ValidateRange(128, 4096)]
    [int]$Port = 9381,
    [ValidateRange(1, 4096)]
    [int]$MaxOutputTokens = 768,
    [ValidateSet(1, 2, 4)]
    [int]$AgentCount = 4,
    [string]$SourceDatabase = '',
    # Explicitly schedules source-derived Lean scaffolds. This can require
    # several GiB for deep Math_re imports, so normal GUI runs leave it off.
    [switch]$AutoFormalizer
)

$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($root)) {
    $root = Split-Path -Parent $PSCommandPath
}
if ([string]::IsNullOrWhiteSpace($root)) {
    $root = Split-Path -Parent $MyInvocation.MyCommand.Path
}
if ([string]::IsNullOrWhiteSpace($root)) {
    throw 'Der Projektpfad des gestarteten Skripts konnte nicht ermittelt werden.'
}
if ([string]::IsNullOrWhiteSpace($OutputRoot)) {
    $OutputRoot = Join-Path $root 'axioma_runs'
}
if ([string]::IsNullOrWhiteSpace($SourceDatabase)) {
    $portableSource = Join-Path $root 'data\math_re\research.sqlite'
    if (Test-Path -LiteralPath $portableSource -PathType Leaf) {
        $SourceDatabase = $portableSource
    }
}
$portableRoot = [IO.Path]::GetFullPath($root).TrimEnd('\\')
foreach ($candidate in @($OutputRoot, $SourceDatabase)) {
    if ([string]::IsNullOrWhiteSpace($candidate)) { continue }
    $resolvedCandidate = [IO.Path]::GetFullPath($candidate)
    if (!($resolvedCandidate.Equals($portableRoot, [StringComparison]::OrdinalIgnoreCase) -or
          $resolvedCandidate.StartsWith($portableRoot + '\', [StringComparison]::OrdinalIgnoreCase))) {
        throw "Portabler AXIOMA-Lauf verweigert Pfade außerhalb des Installationsordners: $resolvedCandidate"
    }
}
$runtime = Join-Path $root '.runtime'
$logs = Join-Path $runtime 'logs'
$tmp = Join-Path $runtime 'tmp'
$cache = Join-Path $runtime 'cache'
$homeRoot = Join-Path $runtime 'home'
New-Item -ItemType Directory -Force -Path $OutputRoot, $logs, $tmp, $cache, $homeRoot, (Join-Path $runtime 'appdata') | Out-Null

# All mutable workflow state remains below the installation root. Windows paging
# remains an OS-level setting and is deliberately not changed here.
$env:TEMP = $tmp
$env:TMP = $tmp
$env:HOME = $homeRoot
$env:USERPROFILE = $homeRoot
$env:HOMEDRIVE = [IO.Path]::GetPathRoot($root).TrimEnd('\\')
$env:HOMEPATH = $homeRoot.Substring($env:HOMEDRIVE.Length)
$env:APPDATA = (Join-Path $runtime 'appdata')
$env:LOCALAPPDATA = $runtime
$env:XDG_CACHE_HOME = $cache
$env:PYTHONPYCACHEPREFIX = (Join-Path $cache 'pycache')
# A portable run must not inherit a developer-machine Lean environment.
# In particular, an existing LEAN_PATH could make a proof appear to work only
# because it loaded OLeans from F:, H:, or a user profile on C:.
Remove-Item -LiteralPath 'Env:\LEAN_PATH' -ErrorAction SilentlyContinue
Remove-Item -LiteralPath 'Env:\LEAN_SYSROOT' -ErrorAction SilentlyContinue
Remove-Item -LiteralPath 'Env:\MRE_MATH_RE_LEAN_ROOT' -ErrorAction SilentlyContinue
Remove-Item -LiteralPath 'Env:\MRE_AXIOMA_LEAN_EXE' -ErrorAction SilentlyContinue
$env:MRE_AXIOMA_PORTABLE_ONLY = '1'
$portableLean = Join-Path $root 'runtime\lean-toolchain\bin\lean.exe'
if (Test-Path -LiteralPath $portableLean -PathType Leaf) {
    $env:MRE_AXIOMA_LEAN_EXE = $portableLean
}
$portableLeanModules = Join-Path $root 'data\math_re\lean_modules'
$topologyPreservingBundle = Join-Path $root 'data\math_re\lean_modules_v2'
if ((Test-Path -LiteralPath (Join-Path $topologyPreservingBundle 'lean_path.txt') -PathType Leaf) -and
    (Test-Path -LiteralPath (Join-Path $topologyPreservingBundle 'mathlib_closure_manifest.json') -PathType Leaf)) {
    $portableLeanModules = $topologyPreservingBundle
}
if (Test-Path -LiteralPath $portableLeanModules -PathType Container) {
    # This directory is a closed Lean import bundle.  The adapter only treats
    # declarations as formally usable when their matching compiled module is
    # present here.
    $env:MRE_MATH_RE_LEAN_ROOT = $portableLeanModules
}
if (![string]::IsNullOrWhiteSpace($SourceDatabase)) {
    $env:MRE_AXIOMA_SOURCE_DATABASE = $SourceDatabase
}
if ($AutoFormalizer) {
    $env:MRE_AXIOMA_AUTO_FORMALIZER = '1'
} else {
    Remove-Item -LiteralPath 'Env:\MRE_AXIOMA_AUTO_FORMALIZER' -ErrorAction SilentlyContinue
}

$endpoint = "http://127.0.0.1:$Port"
$health = "$endpoint/health"
try { $null = Invoke-RestMethod -Uri $health -TimeoutSec 2 } catch {
    $stdout = Join-Path $logs 'axioma-litert.stdout.log'
    $stderr = Join-Path $logs 'axioma-litert.stderr.log'
    $service = Join-Path $root 'RUN_AXIOMA_LITERT.ps1'
    Start-Process -FilePath 'powershell.exe' -ArgumentList @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $service, '-Port', $Port) `
        -WindowStyle Hidden -RedirectStandardOutput $stdout -RedirectStandardError $stderr | Out-Null
    $deadline = (Get-Date).AddSeconds(90)
    do {
        Start-Sleep -Seconds 2
        try { $null = Invoke-RestMethod -Uri $health -TimeoutSec 2; break } catch { }
    } while ((Get-Date) -lt $deadline)
    try { $null = Invoke-RestMethod -Uri $health -TimeoutSec 2 } catch {
        throw "Der lokale LiteRT-Dienst wurde nicht bereit. Details: $stderr"
    }
}

$exe = Join-Path $root 'build-axioma\Release\math_research_v03.exe'
if (!(Test-Path -LiteralPath $exe)) {
    throw "Axioma-Executable fehlt. Zuerst BUILD_WINDOWS.ps1 ausführen: $exe"
}
$arguments = @('axioma', $OutputRoot, $Topic, $endpoint, $MaxOutputTokens, $AgentCount)
if (![string]::IsNullOrWhiteSpace($SourceDatabase)) {
    if (!(Test-Path -LiteralPath $SourceDatabase -PathType Leaf)) {
        throw "Math_re-Quelldatenbank nicht gefunden: $SourceDatabase"
    }
    $arguments += $SourceDatabase
}
& $exe @arguments
exit $LASTEXITCODE
