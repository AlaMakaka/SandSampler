# Сборка установщика SandSampler.
#
# Зачем скрипт, а не одна команда: makensis не умеет узнавать размер файла,
# а установщику нужен точный ожидаемый размер, чтобы проверить копирование.
# Скрипт копирует собранный плагин в dist, считает размер и передаёт его
# в .nsi через /D — так номер версии и содержимое не расходятся.
#
# Пример:
#   pwsh -File installer\build.ps1 `
#        -PluginBinary D:\pesochnica\toolchain\bin\SandSampler.vst3\Contents\x86_64-win\SandSampler.vst3 `
#        -NsisPath D:\pesochnica\toolchain\nsis

[CmdletBinding()]
param(
    # Готовый бинарник плагина (результат сборки DPF).
    [Parameter(Mandatory = $true)]
    [string]$PluginBinary,

    # Каталог распакованного NSIS (там, где Bin\makensis.exe).
    [Parameter(Mandatory = $true)]
    [string]$NsisPath,

    # Куда положить установщик и промежуточные файлы.
    # Значение по умолчанию вычисляется в теле скрипта: в Windows PowerShell 5.1
    # $PSScriptRoot в блоке param ещё пуст, и Join-Path здесь падает.
    [string]$DistDir = '',

    # Версия продукта: должна совпадать с PRODUCT_VERSION в SandSampler.nsi.
    [string]$Version = '1.0.0'
)

$ErrorActionPreference = 'Stop'

# Корень скрипта: $PSScriptRoot есть не во всех режимах запуска PS 5.1.
$ScriptDir = if ($PSScriptRoot) { $PSScriptRoot } else { Split-Path -Parent $MyInvocation.MyCommand.Definition }
if (-not $DistDir) { $DistDir = Join-Path $ScriptDir '..\dist' }

function Assert-Path([string]$Path, [string]$What) {
    if (-not (Test-Path -LiteralPath $Path)) {
        throw "$What не найден: $Path"
    }
}

Assert-Path $PluginBinary 'Бинарник плагина'
Assert-Path (Join-Path $NsisPath 'Bin\makensis.exe') 'makensis'

$DistDir = [System.IO.Path]::GetFullPath($DistDir)
New-Item -ItemType Directory -Force -Path $DistDir | Out-Null

# Копия плагина рядом со скриптом: установщик берёт файл по относительному
# пути "..\dist\SandSampler.vst3", поэтому dist обязан существовать заранее.
$pluginCopy = Join-Path $DistDir 'SandSampler.vst3'
Copy-Item -LiteralPath $PluginBinary -Destination $pluginCopy -Force

$size = (Get-Item -LiteralPath $pluginCopy).Length
$sha256 = (Get-FileHash -LiteralPath $pluginCopy -Algorithm SHA256).Hash

Write-Host ("плагин: {0} ({1:N0} байт)" -f $pluginCopy, $size)
Write-Host ("sha256: {0}" -f $sha256)

$nsiPath = Join-Path $ScriptDir 'SandSampler.nsi'
Assert-Path $nsiPath 'Скрипт установщика'

# Оценка размера установленного комплекта для «Программ и компонентов»:
# сам плагин + превью + документация + запас на удалятор NSIS (~200 КБ).
# Считаем здесь, чтобы значение не расходилось с содержимым сборки.
$installBytes = $size
foreach ($extra in @((Join-Path $ScriptDir 'assets\preview.png'))) {
    if (Test-Path -LiteralPath $extra) { $installBytes += (Get-Item -LiteralPath $extra).Length }
}
$docsDir = Join-Path $ScriptDir 'docs'
if (Test-Path -LiteralPath $docsDir) {
    $installBytes += (Get-ChildItem -LiteralPath $docsDir -File | Measure-Object -Property Length -Sum).Sum
}
$estimatedKb = [int][Math]::Ceiling(($installBytes + 200000) / 1024)

# /V3 — обычная подробность вывода; ошибки и предупреждения ловим по коду возврата.
& (Join-Path $NsisPath 'Bin\makensis.exe') /V3 "/DPLUGIN_FILE=$pluginCopy" "/DPLUGIN_SIZE=$size" "/DESTIMATED_KB=$estimatedKb" $nsiPath
$code = $LASTEXITCODE

if ($code -ne 0) {
    throw "makensis завершился с кодом $code"
}

$setup = Join-Path $DistDir "SandSampler-$Version-Setup.exe"
Assert-Path $setup 'Собранный установщик'

$setupSize = (Get-Item -LiteralPath $setup).Length
$setupHash = (Get-FileHash -LiteralPath $setup -Algorithm SHA256).Hash

Write-Host ("установщик: {0} ({1:N0} байт)" -f $setup, $setupSize)
Write-Host ("sha256: {0}" -f $setupHash)

# Контрольные суммы кладём рядом: их удобно приложить к релизу на GitHub.
$sums = @(
    "$setupHash  SandSampler-$Version-Setup.exe",
    "$sha256  SandSampler.vst3"
) -join "`n"
Set-Content -LiteralPath (Join-Path $DistDir 'SHA256SUMS.txt') -Value $sums -Encoding ASCII

Write-Host 'готово'
