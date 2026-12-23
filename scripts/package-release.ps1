param(
    [string]$Version = '1.1.0',
    [switch]$SkipBuild
)
$ErrorActionPreference = 'Stop'

$repoRoot = Split-Path -Parent $PSScriptRoot
if (-not $SkipBuild) {
    & (Join-Path $PSScriptRoot 'check.ps1')
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

$buildDir = Join-Path $repoRoot 'build\release'
$tamadoExe = Join-Path $buildDir 'Tamado.exe'
$setupExe = Join-Path $buildDir 'TamadoSetup.exe'
if (-not (Test-Path $tamadoExe)) { throw "Не найден $tamadoExe" }
if (-not (Test-Path $setupExe)) { throw "Не найден $setupExe" }

$distDir = Join-Path $repoRoot 'build\release-dist'
if (Test-Path $distDir) { Remove-Item -Recurse -Force $distDir }
New-Item -ItemType Directory -Force $distDir | Out-Null

# 1. Copy user-level installer
$setupOutName = "Tamado-$Version-win64-setup.exe"
$setupOutPath = Join-Path $distDir $setupOutName
Copy-Item -LiteralPath $setupExe -Destination $setupOutPath -Force

# 2. Build portable zip with a top-level Tamado\ folder and marker file
$portableStage = Join-Path $distDir 'portable-stage'
$portableRoot = Join-Path $portableStage 'Tamado'
New-Item -ItemType Directory -Force $portableRoot | Out-Null
Copy-Item -LiteralPath $tamadoExe -Destination (Join-Path $portableRoot 'Tamado.exe') -Force
Set-Content -LiteralPath (Join-Path $portableRoot 'tamado.portable') -Value 'Tamado portable mode marker. Settings are stored in .\data\' -Encoding UTF8
if (Test-Path (Join-Path $repoRoot 'LICENSE')) {
    Copy-Item -LiteralPath (Join-Path $repoRoot 'LICENSE') -Destination (Join-Path $portableRoot 'LICENSE.txt') -Force
}
if (Test-Path (Join-Path $repoRoot 'THIRD_PARTY_LICENSES.txt')) {
    Copy-Item -LiteralPath (Join-Path $repoRoot 'THIRD_PARTY_LICENSES.txt') -Destination (Join-Path $portableRoot 'THIRD_PARTY_LICENSES.txt') -Force
}
@"
Tamado v$Version (Portable)
===========================
Портативный режим включён файлом tamado.portable.
Все настройки и модель прогноза заряда хранятся в папке .\data\ рядом с Tamado.exe.
Чтобы переключиться в обычный режим (%LOCALAPPDATA%\Tamado), удалите файл tamado.portable.

GitHub: https://github.com/tamado-app/tamado
Лицензия: GNU GPL v3.0
"@ | Set-Content -LiteralPath (Join-Path $portableRoot 'README-PORTABLE.txt') -Encoding UTF8

$portableOutName = "Tamado-$Version-win64-portable.zip"
$portableOutPath = Join-Path $distDir $portableOutName
Compress-Archive -Path $portableRoot -DestinationPath $portableOutPath -CompressionLevel Optimal -Force
Remove-Item -Recurse -Force $portableStage

# 3. Generate SHA256SUMS.txt (standard lowercase hex + two spaces + filename)
$sums = @()
foreach ($file in @($setupOutPath, $portableOutPath)) {
    $hash = (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash.ToLowerInvariant()
    $name = Split-Path -Leaf $file
    $sums += "$hash  $name"
}
$sumsPath = Join-Path $distDir 'SHA256SUMS.txt'
# Без BOM: в Windows PowerShell 5.1 `-Encoding UTF8` добавил бы его, и разбор потерял бы первую строку.
[IO.File]::WriteAllText($sumsPath, ($sums -join "`n") + "`n", [Text.UTF8Encoding]::new($false))

# 4. Smoke-test silent installer into a temporary folder (no Start Menu / Registry changes)
$smokeDir = Join-Path $distDir 'smoke-install'
$proc = Start-Process -FilePath $setupOutPath -ArgumentList @('--silent', '--no-shortcuts', '--install-dir', $smokeDir) -Wait -PassThru
if ($proc.ExitCode -ne 0 -or -not (Test-Path (Join-Path $smokeDir 'Tamado.exe'))) {
    throw "Проверка установщика завершилась с ошибкой (ExitCode=$($proc.ExitCode))"
}
$installedHash = (Get-FileHash -LiteralPath (Join-Path $smokeDir 'Tamado.exe') -Algorithm SHA256).Hash
$builtHash = (Get-FileHash -LiteralPath $tamadoExe -Algorithm SHA256).Hash
if ($installedHash -ne $builtHash) {
    throw "Хэш установленного Tamado.exe не совпал с собранным бинарником!"
}
Remove-Item -Recurse -Force $smokeDir

Write-Host "=== Release package ready in $distDir ==="
Get-ChildItem -LiteralPath $distDir | Select-Object Name, Length | Format-Table -AutoSize
Get-Content -LiteralPath $sumsPath
