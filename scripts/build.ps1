param(
    [string]$IdfPath = $env:IDF_PATH,
    [string]$ToolsPath = $env:IDF_TOOLS_PATH,
    [string]$PythonEnvPath = $env:IDF_PYTHON_ENV_PATH,
    [switch]$Web,
    [switch]$SkipPythonConstraints,
    [string]$BuildDirectory = 'build',
    [string]$Sdkconfig
)
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path $PSScriptRoot -Parent
if (-not $IdfPath) {
    $settingsPath = Join-Path $projectRoot '.vscode/settings.json'
    if (Test-Path -LiteralPath $settingsPath) {
        $IdfPath = (Get-Content -LiteralPath $settingsPath -Raw | ConvertFrom-Json).'idf.currentSetup'
    }
}
if (-not $IdfPath -or -not (Test-Path -LiteralPath (Join-Path $IdfPath 'tools/idf.py'))) {
    throw 'Set IDF_PATH or pass -IdfPath pointing to ESP-IDF 6.1.'
}
if (-not $ToolsPath) { $ToolsPath = Join-Path $env:USERPROFILE '.espressif' }
if (-not $PythonEnvPath) { throw 'Set IDF_PYTHON_ENV_PATH or pass -PythonEnvPath for your ESP-IDF Python environment.' }
$pythonExe = Join-Path $PythonEnvPath 'Scripts/python.exe'
if (-not (Test-Path -LiteralPath $pythonExe)) { throw "Python environment is missing: $PythonEnvPath" }
$env:IDF_PATH = $IdfPath
$env:IDF_TOOLS_PATH = $ToolsPath
$env:IDF_PYTHON_ENV_PATH = $PythonEnvPath
$env:PYTHONUTF8 = '1'
if ($SkipPythonConstraints) { $env:IDF_PYTHON_CHECK_CONSTRAINTS = 'no' }
$previousPath = $env:PATH
$exports = & $pythonExe (Join-Path $IdfPath 'tools/idf_tools.py') export --format key-value
if ($LASTEXITCODE -ne 0) { throw 'ESP-IDF tool export failed.' }
foreach ($entry in $exports) {
    if ($entry -match '^([A-Za-z_][A-Za-z0-9_]*)=(.*)$') {
        $value = $Matches[2].Replace('%PATH%', $previousPath)
        [Environment]::SetEnvironmentVariable($Matches[1], $value, 'Process')
    }
}
Push-Location $projectRoot
try {
    if ($Web) {
        Push-Location (Join-Path $projectRoot 'web')
        try {
            & npm.cmd ci
            if ($LASTEXITCODE -ne 0) { throw 'Web dependency installation failed.' }
            & npm.cmd run build
            if ($LASTEXITCODE -ne 0) { throw 'Web build failed.' }
        } finally { Pop-Location }
    }
    $idfArguments = @('-B', $BuildDirectory)
    if ($Sdkconfig) { $idfArguments += @('-D', "SDKCONFIG=$Sdkconfig") }
    $idfArguments += 'build'
    & $pythonExe (Join-Path $IdfPath 'tools/idf.py') @idfArguments
    if ($LASTEXITCODE -ne 0) { throw 'Firmware build failed.' }
} finally { Pop-Location }
