# Локальная проверка перед пушем: повторяет Linux-джобы CI настолько, насколько
# это возможно на Windows (MSYS2 UCRT64, тот же компилятор, что и в build.cmd).
#
# Шаги:
#   1. core-only — ядро, CLI и тесты без Qt; предупреждения как ошибки
#      (аналог джобы «Core (GCC, -Werror)»);
#   2. release   — полное приложение и тесты
#      (аналог джоб «Linux (AppImage)» и «Windows (installer)»);
#   3. ctest на обеих сборках (ключ -SkipTests пропускает тесты).
#
# Ключ -Docker дополнительно прогоняет tools/ci-repro.sh: ubuntu 24.04 + g++ 13
# с системными pugixml 1.14 — точная среда CI. Это не роскошь: MSYS2 имеет более
# новые библиотеки, и часть ошибок CI видна только в контейнере (пример —
# присваивание std::string pugi::xml_attribute, прогон CI 49517944520).
# Нужен запущенный Docker Desktop.
#
# На Windows не проверяется (требуются другие ОС): сборка macOS (DMG),
# прогон libFuzzer, AppImage. Clang-вариант приложения — см. build.cmd.
#
# Запуск:
#   powershell -ExecutionPolicy Bypass -File tools\check-local.ps1 [-Docker] [-SkipTests]
#
# Путь к MSYS2 — переменная окружения MSYS2_ROOT (по умолчанию D:\Install\MSYS2,
# как в build.cmd).

param(
    [switch]$Docker,
    [switch]$SkipTests
)

$ErrorActionPreference = 'Stop'
Set-Location (Split-Path $PSScriptRoot -Parent)
$repo = (Get-Location).Path

$msys2 = if ($env:MSYS2_ROOT) { $env:MSYS2_ROOT } else { 'D:\Install\MSYS2' }
$ucrtBin = Join-Path $msys2 'ucrt64\bin'
foreach ($tool in 'cmake.exe', 'ctest.exe') {
    if (-not (Test-Path (Join-Path $ucrtBin $tool))) {
        Write-Host "[ошибка] $tool не найден в '$ucrtBin'." -ForegroundColor Red
        Write-Host "         Задайте путь к MSYS2: `$env:MSYS2_ROOT = 'C:\msys64'"
        exit 1
    }
}
$env:PATH = (Join-Path $ucrtBin '.') + ';' + (Join-Path $msys2 'usr\bin') + ';' + $env:PATH
$env:MSYSTEM = 'UCRT64'
$jobs = [Math]::Max(1, [Math]::Min(8, [int]$env:NUMBER_OF_PROCESSORS))

if ($Docker -and -not (Get-Command docker -ErrorAction SilentlyContinue)) {
    Write-Host '[ошибка] -Docker требует установленный и запущенный Docker.' -ForegroundColor Red
    exit 1
}

$script:failed = $false
function Invoke-Check {
    param([string]$Name, [scriptblock]$Step)
    Write-Host "`n=== $Name ===" -ForegroundColor Cyan
    $sw = [Diagnostics.Stopwatch]::StartNew()
    try {
        & $Step
        if ($LASTEXITCODE -ne 0) { throw "команда завершилась с кодом $LASTEXITCODE" }
        Write-Host "[OK] $Name — $([int]$sw.Elapsed.TotalSeconds) с" -ForegroundColor Green
    } catch {
        Write-Host "[ПРОВАЛ] $Name — $($_.Exception.Message)" -ForegroundColor Red
        $script:failed = $true
    }
}

Invoke-Check 'core-only: настройка' { cmake --preset core-only }
Invoke-Check 'core-only: сборка (-Werror)' { cmake --build --preset core-only -j $jobs }
if (-not $SkipTests) { Invoke-Check 'core-only: тесты' { ctest --preset core-only --output-on-failure } }

Invoke-Check 'release: настройка' { cmake --preset release }
Invoke-Check 'release: сборка (приложение + CLI + тесты)' { cmake --build --preset release -j $jobs }
if (-not $SkipTests) { Invoke-Check 'release: тесты' { ctest --preset release --output-on-failure } }

if ($Docker) {
    Invoke-Check 'CI-repro: ubuntu 24.04 + g++ 13 (Debug + Release)' {
        docker run --rm -v "${repo}:/src" -w /src ubuntu:24.04 bash /src/tools/ci-repro.sh
    }
}

if ($script:failed) {
    Write-Host "`nИтог: есть проваленные проверки — пуш не рекомендую." -ForegroundColor Red
    exit 1
}
Write-Host "`nИтог: все локальные проверки пройдены." -ForegroundColor Green