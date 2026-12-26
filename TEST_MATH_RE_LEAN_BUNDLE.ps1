param(
    [string]$BundleRoot = '',
    [string]$OutputRoot = '',
    [ValidateRange(1000, 300000)]
    [int]$TimeoutMs = 120000
)

$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($BundleRoot)) {
    $v2 = Join-Path $root 'data\math_re\lean_modules_v2'
    $BundleRoot = if (Test-Path -LiteralPath (Join-Path $v2 'lean_path.txt') -PathType Leaf) { $v2 } else { Join-Path $root 'data\math_re\lean_modules' }
}
$bundle = (Resolve-Path -LiteralPath $BundleRoot).Path
if ([string]::IsNullOrWhiteSpace($OutputRoot)) { $OutputRoot = Join-Path $root '.runtime\lean_bundle_probe' }
$output = [IO.Path]::GetFullPath($OutputRoot)
New-Item -ItemType Directory -Force -Path $output | Out-Null

$lean = Join-Path $root 'runtime\lean-toolchain\bin\lean.exe'
if (!(Test-Path -LiteralPath $lean -PathType Leaf)) { throw "Portables Lean fehlt: $lean" }
$pathFile = Join-Path $bundle 'lean_path.txt'
$roots = if (Test-Path -LiteralPath $pathFile -PathType Leaf) {
    Get-Content -LiteralPath $pathFile | ForEach-Object { if ($_ -eq '.') { $bundle } elseif (![string]::IsNullOrWhiteSpace($_)) { Join-Path $bundle $_ } }
} else { @($bundle) }
$roots += Join-Path $root 'runtime\lean-toolchain\lib\lean'
$roots = @($roots | Where-Object { Test-Path -LiteralPath $_ -PathType Container })
if ($roots.Count -lt 2) { throw 'Lean-Paketabschluss ist unvollständig.' }

$moduleFile = Get-ChildItem -LiteralPath (Join-Path $bundle 'OAI') -Recurse -Filter '*.olean' -File -ErrorAction SilentlyContinue |
    Sort-Object FullName | Select-Object -First 1
if ($null -eq $moduleFile) { throw 'Kein importierbares OAI-Modul im Bundle.' }
$relative = $moduleFile.FullName.Substring($bundle.Length + 1).Replace('\', '.').Replace('.olean', '')
$probe = Join-Path $output 'bundle_probe.lean'
@("import $relative", '', 'example : True := by trivial') | Set-Content -LiteralPath $probe -Encoding utf8

$runtime = Join-Path $root '.runtime'
$env:TEMP = Join-Path $runtime 'tmp'; $env:TMP = $env:TEMP
$env:HOME = Join-Path $runtime 'home'; $env:USERPROFILE = $env:HOME
$env:APPDATA = Join-Path $runtime 'appdata'; $env:LOCALAPPDATA = $runtime
$env:XDG_CACHE_HOME = Join-Path $runtime 'cache'; $env:LEAN_PATH = ($roots -join ';')
$stdout = Join-Path $output 'lean.stdout.log'; $stderr = Join-Path $output 'lean.stderr.log'
$process = Start-Process -FilePath $lean -ArgumentList @($probe) -WindowStyle Hidden -PassThru -RedirectStandardOutput $stdout -RedirectStandardError $stderr
if (!$process.WaitForExit($TimeoutMs)) {
    $process.Kill($true)
    $process.WaitForExit()
    $exitCode = 124
} else {
    $exitCode = $process.ExitCode
}
$report = [ordered]@{
    format = 'mre-axioma-lean-bundle-probe-v1'
    bundle_root = $bundle
    imported_module = $relative
    exit_code = $exitCode
    status = if ($exitCode -eq 0) { 'IMPORT_SUCCEEDED' } elseif ($exitCode -eq 124) { 'RESOURCE_LIMIT' } else { 'IMPORT_FAILED' }
    stdout = $stdout
    stderr = $stderr
    generated_at = (Get-Date).ToString('s')
}
$report | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $output 'lean_bundle_probe.json') -Encoding utf8
$report | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $root 'data\math_re\axioma_lean_bundle_verified.json') -Encoding utf8
if ($exitCode -ne 0) { exit $exitCode }
Write-Host "Lean-Bundle-Import erfolgreich: $relative"
