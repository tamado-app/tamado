param(
    [string]$Version = '1.3.0',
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
$tamadoPdb = Join-Path $buildDir 'Tamado.pdb'
$setupExe = Join-Path $buildDir 'TamadoSetup.exe'
if (-not (Test-Path $tamadoExe)) { throw "Не найден $tamadoExe" }
if (-not (Test-Path $tamadoPdb)) { throw "Не найден файл символов $tamadoPdb" }
if (-not (Test-Path $setupExe)) { throw "Не найден $setupExe" }

# Verify Tamado.exe does not embed the local build path to its PDB.
$exeBytes = [IO.File]::ReadAllBytes($tamadoExe)
$exeAscii = [Text.Encoding]::ASCII.GetString($exeBytes)
if ($exeAscii.IndexOf('build\release\Tamado.pdb', [StringComparison]::OrdinalIgnoreCase) -ge 0) {
    throw "В Tamado.exe найден локальный путь сборки к Tamado.pdb!"
}

# Archive matching PDB symbols locally (never shipped in release-dist or public assets).
$symbolsDir = Join-Path $repoRoot "build\symbols\$Version"
New-Item -ItemType Directory -Force $symbolsDir | Out-Null
Copy-Item -LiteralPath $tamadoPdb -Destination (Join-Path $symbolsDir 'Tamado.pdb') -Force
$exeHash = (Get-FileHash -LiteralPath $tamadoExe -Algorithm SHA256).Hash.ToLowerInvariant()
[IO.File]::WriteAllText((Join-Path $symbolsDir 'Tamado.exe.sha256'), "$exeHash  Tamado.exe`n", [Text.UTF8Encoding]::new($false))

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
if (Test-Path (Join-Path $repoRoot 'LICENSE-EXCEPTION.txt')) {
    Copy-Item -LiteralPath (Join-Path $repoRoot 'LICENSE-EXCEPTION.txt') -Destination (Join-Path $portableRoot 'LICENSE-EXCEPTION.txt') -Force
}
if (Test-Path (Join-Path $repoRoot 'THIRD_PARTY_LICENSES.txt')) {
    Copy-Item -LiteralPath (Join-Path $repoRoot 'THIRD_PARTY_LICENSES.txt') -Destination (Join-Path $portableRoot 'THIRD_PARTY_LICENSES.txt') -Force
}
if (Test-Path (Join-Path $repoRoot 'PRIVACY.md')) {
    Copy-Item -LiteralPath (Join-Path $repoRoot 'PRIVACY.md') -Destination (Join-Path $portableRoot 'PRIVACY.md') -Force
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

# 5. Guard: never ship any .pdb inside public dist folder
$leakedPdb = Get-ChildItem -LiteralPath $distDir -Recurse -Filter '*.pdb' -ErrorAction SilentlyContinue
if ($leakedPdb) {
    throw "Обнаружен .pdb в папке релиза $distDir!"
}

Write-Host "=== Release package ready in $distDir ==="
Write-Host "Symbols archived locally in $symbolsDir"
Get-ChildItem -LiteralPath $distDir | Select-Object Name, Length | Format-Table -AutoSize
Get-Content -LiteralPath $sumsPath
