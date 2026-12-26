param(
    [ValidateRange(1024, 65535)]
    [int]$Port = 9381,
    [ValidateSet('auto', 'gpu', 'cpu')]
    [string]$Backend = 'auto'
)

$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$runtime = Join-Path $root '.runtime'
$tmp = Join-Path $runtime 'tmp'
$cache = Join-Path $runtime 'cache'
$homeRoot = Join-Path $runtime 'home'
New-Item -ItemType Directory -Force -Path $tmp, $cache, $homeRoot, (Join-Path $runtime 'appdata') | Out-Null

# This launcher prevents the LiteRT process and its Python runtime from choosing
# user-profile locations on C: for temporary files, cache, or configuration.
# The Windows paging file is an OS-level setting and cannot be relocated here.
$env:TEMP = $tmp
$env:TMP = $tmp
$env:HOME = $homeRoot
$env:USERPROFILE = $homeRoot
$env:APPDATA = (Join-Path $runtime 'appdata')
$env:LOCALAPPDATA = $runtime
$env:XDG_CACHE_HOME = $cache
$env:PYTHONPYCACHEPREFIX = (Join-Path $cache 'pycache')
$env:PIP_CACHE_DIR = (Join-Path $cache 'pip')

$python = Join-Path $root 'ai_runtime\python\python.exe'
$service = Join-Path $root 'ai_runtime\lfm3_omni_service.py'
$model = Join-Path $root 'ai_runtime\models\LFM3-Omni-2B_int8.litertlm'
foreach ($path in @($python, $service, $model)) {
    if (!(Test-Path -LiteralPath $path)) { throw "Erforderliche Axioma-Datei fehlt: $path" }
}

& $python $service --model $model --tmp-dir $tmp --serve --host 127.0.0.1 --port $Port --backend $Backend
exit $LASTEXITCODE
