$ErrorActionPreference = "Stop"

$repoRoot = Split-Path -Parent $PSScriptRoot
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) {
    Write-Error "Не найден vswhere.exe: $vswhere"
    exit 1
}

$vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) {
    Write-Error "Не найдена установка Visual Studio с компонентами C++."
    exit 1
}

$vcvars = Join-Path $vsPath "VC\Auxiliary\Build\vcvars64.bat"
$cmakeDir = Join-Path $vsPath "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin"
$ninjaDir = Join-Path $vsPath "Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja"

if (-not (Test-Path $vcvars)) {
    Write-Error "Не найден vcvars64.bat: $vcvars"
    exit 1
}

# Импортируем переменные окружения MSVC x64 в текущую сессию
$envLines = cmd /c "`"$vcvars`" >nul 2>&1 && set"
if ($LASTEXITCODE -ne 0) {
    Write-Error "Не удалось инициализировать окружение vcvars64.bat"
    exit $LASTEXITCODE
}
foreach ($line in $envLines) {
    $eq = $line.IndexOf('=')
    if ($eq -gt 0) {
        $name = $line.Substring(0, $eq)
        $value = $line.Substring($eq + 1)
        [Environment]::SetEnvironmentVariable($name, $value, "Process")
    }
}

if (Test-Path $cmakeDir) { $env:PATH = "$cmakeDir;$env:PATH" }
if (Test-Path $ninjaDir) { $env:PATH = "$ninjaDir;$env:PATH" }

$buildDir = Join-Path $repoRoot "build\release"

Write-Host "=== CMake Configure (Ninja / Release) ==="
cmake -S $repoRoot -B $buildDir -G Ninja -DCMAKE_BUILD_TYPE=Release
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "=== CMake Build ==="
# A clean build also works when Ninja cannot decode localized MSVC include messages.
cmake --build $buildDir --clean-first
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "=== I18n Parity & Hygiene ==="
& (Join-Path $PSScriptRoot 'check-i18n.ps1')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$collectorTest = Join-Path $repoRoot 'collector\test\collector.test.mjs'
if ((Test-Path $collectorTest) -and (Get-Command node -ErrorAction SilentlyContinue)) {
    Write-Host "=== Hardware Collector Tests (Node) ==="
    node --test $collectorTest
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

Write-Host "=== CTest ==="
& (Join-Path $PSScriptRoot 'run-hidden-ui.ps1') -Mode UiTests -OutputLog (Join-Path $buildDir 'hidden-ctest.log')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "=== ALL CHECKS PASSED ==="
exit 0
