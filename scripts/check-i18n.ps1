$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path -Parent $PSScriptRoot
$failed = 0

function Check-LocalePair([string]$ruPath, [string]$enPath, [string]$label) {
    if (!(Test-Path $ruPath)) { Write-Error "Missing $ruPath"; $script:failed++; return }
    if (!(Test-Path $enPath)) { Write-Error "Missing $enPath"; $script:failed++; return }
    try {
        $ruObj = Get-Content -LiteralPath $ruPath -Raw -Encoding UTF8 | ConvertFrom-Json -AsHashtable
        $enObj = Get-Content -LiteralPath $enPath -Raw -Encoding UTF8 | ConvertFrom-Json -AsHashtable
    } catch {
        Write-Host "FAIL [$label]: JSON parse error: $_"
        $script:failed++
        return
    }

    $pluralRe = '\.(one|few|many|other)$'
    $phRe = [regex]'\{([a-zA-Z0-9_]+)\}'
    $ruPlurals = [System.Collections.Generic.HashSet[string]]::new()
    $enPlurals = [System.Collections.Generic.HashSet[string]]::new()

    foreach ($k in $ruObj.Keys) {
        $v = [string]$ruObj[$k]
        if ([string]::IsNullOrWhiteSpace($v)) {
            Write-Host "FAIL [$label]: empty RU value for '$k'"
            $script:failed++
        }
        if ($k -match $pluralRe) {
            [void]$ruPlurals.Add(($k -replace $pluralRe, ''))
            continue
        }
        if (-not $enObj.ContainsKey($k)) {
            Write-Host "FAIL [$label]: key '$k' exists in RU but missing in EN"
            $script:failed++
            continue
        }
        $ruPh = ($phRe.Matches($v) | ForEach-Object { $_.Groups[1].Value } | Sort-Object -Unique) -join ','
        $enPh = ($phRe.Matches([string]$enObj[$k]) | ForEach-Object { $_.Groups[1].Value } | Sort-Object -Unique) -join ','
        if ($ruPh -ne $enPh) {
            Write-Host "FAIL [$label]: placeholder mismatch for '$k' (RU: [$ruPh] vs EN: [$enPh])"
            $script:failed++
        }
    }
    foreach ($k in $enObj.Keys) {
        $v = [string]$enObj[$k]
        if ([string]::IsNullOrWhiteSpace($v)) {
            Write-Host "FAIL [$label]: empty EN value for '$k'"
            $script:failed++
        }
        if ($k -match $pluralRe) {
            [void]$enPlurals.Add(($k -replace $pluralRe, ''))
            continue
        }
        if (-not $ruObj.ContainsKey($k)) {
            Write-Host "FAIL [$label]: key '$k' exists in EN but missing in RU"
            $script:failed++
        }
    }
    foreach ($p in $ruPlurals) {
        if (-not $enPlurals.Contains($p)) {
            Write-Host "FAIL [$label]: plural base '$p' exists in RU but missing in EN"
            $script:failed++
        }
    }
    foreach ($p in $enPlurals) {
        if (-not $ruPlurals.Contains($p)) {
            Write-Host "FAIL [$label]: plural base '$p' exists in EN but missing in RU"
            $script:failed++
        }
    }
    Write-Host "Checked locale pair [$label]: RU=$($ruObj.Count) keys, EN=$($enObj.Count) keys"
}

Check-LocalePair (Join-Path $repoRoot 'src\resources\locales\ru.json') `
                 (Join-Path $repoRoot 'src\resources\locales\en.json') 'app'
Check-LocalePair (Join-Path $repoRoot 'src\installer\locales\setup-ru.json') `
                 (Join-Path $repoRoot 'src\installer\locales\setup-en.json') 'installer'

# Scan localized UI and app source files for forgotten Cyrillic string literals (ignoring comments).
$scanFiles = @()
$scanFiles += Get-ChildItem (Join-Path $repoRoot 'src\ui') -Include *.cpp,*.h -Recurse
$scanFiles += Get-Item (Join-Path $repoRoot 'src\installer\TamadoSetup.cpp')
$scanFiles += Get-Item (Join-Path $repoRoot 'src\sensors\SensorFormat.cpp')
$scanFiles += Get-Item (Join-Path $repoRoot 'src\battery\BatteryForecast.cpp')
$scanFiles += Get-Item (Join-Path $repoRoot 'src\app\UpdateClient.cpp')
$scanFiles += Get-Item (Join-Path $repoRoot 'src\app\AppController.cpp')
$scanFiles += Get-Item (Join-Path $repoRoot 'src\app\AppCli.cpp')
$scanFiles += Get-Item (Join-Path $repoRoot 'src\app\ConfigStore.cpp')
$scanFiles += Get-Item (Join-Path $repoRoot 'src\app\NotificationManager.cpp')
$scanFiles += Get-Item (Join-Path $repoRoot 'src\audio\AudioNaming.cpp')
$scanFiles += Get-Item (Join-Path $repoRoot 'src\ai\AiQuotaLogic.cpp')

$strLitRe = [regex]'(?:L|u8|u|U)?"(?:\\.|[^"\\])*"'
$cyrRe = [regex]'[\p{IsCyrillic}]'

foreach ($f in $scanFiles) {
    $lines = Get-Content -LiteralPath $f.FullName -Encoding UTF8
    $inBlockComment = $false
    for ($i = 0; $i -lt $lines.Count; $i++) {
        $line = $lines[$i]
        # Strip simple /* ... */ and // comments before checking string literals.
        if ($inBlockComment) {
            $endIdx = $line.IndexOf('*/')
            if ($endIdx -lt 0) { continue }
            $line = $line.Substring($endIdx + 2)
            $inBlockComment = $false
        }
        $clean = ''
        $inStr = $false
        $esc = $false
        for ($c = 0; $c -lt $line.Length; $c++) {
            $ch = $line[$c]
            if ($inStr) {
                $clean += $ch
                if ($esc) { $esc = $false }
                elseif ($ch -eq '\') { $esc = $true }
                elseif ($ch -eq '"') { $inStr = $false }
                continue
            }
            if ($ch -eq '/' -and $c + 1 -lt $line.Length -and $line[$c + 1] -eq '/') { break }
            if ($ch -eq '/' -and $c + 1 -lt $line.Length -and $line[$c + 1] -eq '*') {
                $inBlockComment = $true
                $endIdx = $line.IndexOf('*/', $c + 2)
                if ($endIdx -ge 0) { $c = $endIdx + 1; $inBlockComment = $false; continue }
                break
            }
            if ($ch -eq '"') { $inStr = $true }
            $clean += $ch
        }
        foreach ($m in $strLitRe.Matches($clean)) {
            if ($cyrRe.IsMatch($m.Value)) {
                $rel = $f.FullName.Substring($repoRoot.Length + 1)
                Write-Host "FAIL [cyrillic-literal]: ${rel}:$($i + 1): $($m.Value)"
                $script:failed++
            }
        }
    }
}

if ($failed -gt 0) {
    Write-Error "I18n validation failed with $failed error(s)."
    exit 1
}
Write-Host "I18n validation passed (0 parity/placeholder/Cyrillic issues)."
exit 0
