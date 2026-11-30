# build_ocio.ps1 — OpenColorIO'yu (ASWF, BSD-3) kaynaktan third_party\ocio altına kurar. CMake onu
# bulunca renk yönetimi açılır: ACES 2.0 görünüm dönüşümü (yerleşik ACES 2.1 yapılandırması
# kitaplığın içinde), stüdyo .ocio yapılandırmaları ve doku renk uzayları (acescg, Display P3, ...).
# Bulunmazsa motor OCIO'suz derlenir (ACES 2.0 seçeneği ACES 1 eğrisine düşer).
#
#   MSVC geliştirici kabuğunda (scripts\devshell.ps1 ya da "x64 Native Tools"):
#   powershell -ExecutionPolicy Bypass -File scripts\build_ocio.ps1 [-Work C:\ocw] [-Jobs 8]
#
# Paylaşılan kitaplık (OpenColorIO_2_6.dll, bin\ altına kurulur). OCIO'nun kendi bağımlılıkları
# (yaml-cpp, expat, pystring, Imath, minizip-ng, zlib; MIT/BSD/zlib lisanslı) OCIO_INSTALL_EXT_PACKAGES=ALL
# ile sabit sürümlerinden indirilip DLL'in içine statik gömülür. Uygulamalar, Python, testler kapalı.
# CI bu betiğin özetiyle önbellekler. Linux karşılığı scripts/build_ocio.sh.
param(
    [string]$Work = (Join-Path $env:SystemDrive 'ocw'),
    [int]$Jobs = [Environment]::ProcessorCount
)

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path
$ocioVersion = 'v2.6.0'
$dest = Join-Path $repo 'third_party\ocio'
New-Item -ItemType Directory -Force -Path $Work | Out-Null

function Invoke-Native([string]$exe, [string[]]$argv) {
    & $exe @argv
    if ($LASTEXITCODE -ne 0) { throw "$exe çıkış kodu $LASTEXITCODE" }
}

if (Test-Path (Join-Path $dest 'lib\cmake\OpenColorIO\OpenColorIOConfig.cmake')) {
    Write-Host "OpenColorIO already present in $dest"
    exit 0
}
if (-not (Get-Command cl -ErrorAction SilentlyContinue)) {
    throw 'cl.exe bulunamadı: betiği MSVC geliştirici kabuğunda çalıştırın (scripts\devshell.ps1).'
}

$src = Join-Path $Work 's'
if (-not (Test-Path (Join-Path $src '.git'))) {
    Invoke-Native git @('clone', '--depth', '1', '--branch', $ocioVersion, 'https://github.com/AcademySoftwareFoundation/OpenColorIO.git', $src)
}
$bld = Join-Path $Work 'b'
Invoke-Native cmake @('-S', $src, '-B', $bld, '-G', 'Ninja',
    '-DCMAKE_BUILD_TYPE=Release',
    "-DCMAKE_INSTALL_PREFIX=$($dest -replace '\\', '/')",
    '-DCMAKE_INSTALL_LIBDIR=lib',
    '-DBUILD_SHARED_LIBS=ON',
    '-DOCIO_INSTALL_EXT_PACKAGES=ALL',
    '-DOCIO_BUILD_APPS=OFF',
    '-DOCIO_BUILD_TESTS=OFF',
    '-DOCIO_BUILD_GPU_TESTS=OFF',
    '-DOCIO_BUILD_PYTHON=OFF',
    '-DOCIO_BUILD_DOCS=OFF',
    '-DOCIO_BUILD_OPENFX=OFF',
    '-DOCIO_BUILD_JAVA=OFF',
    '-DOCIO_BUILD_NUKE=OFF')
Invoke-Native cmake @('--build', $bld, '--parallel', "$Jobs")
Invoke-Native cmake @('--install', $bld)
Copy-Item (Join-Path $src 'LICENSE') (Join-Path $dest 'LICENSE') -Force
# DLL'e gömülen bağımlılıkların lisans metinleri (paket lisanslar\ klasörüne alır).
$lic = Join-Path $dest 'licenses'
New-Item -ItemType Directory -Force -Path $lic | Out-Null
foreach ($pkg in 'Imath', 'libexpat', 'libminizip-ng', 'pystring', 'yaml-cpp', 'zlib') {
    $f = Get-ChildItem (Join-Path $bld "ext\build\$pkg") -Recurse -Depth 4 -File -ErrorAction SilentlyContinue |
        Where-Object { ($_.Name -like 'LICENSE*' -or $_.Name -like 'COPYING*') -and $_.FullName -notmatch '\\tests?\\' } |
        Select-Object -First 1
    if ($f) { Copy-Item $f.FullName (Join-Path $lic (($pkg -replace '^lib', '') + '.txt')) }
}
# xxHash ve SampleICC (OCIO'nun ext\ klasöründe) lisanslarını kaynak başlığında taşır: ilk yorum bloğu.
function Save-HeaderLicense([string]$header, [string]$name) {
    $lines = Get-Content $header
    $end = 0
    for ($i = 0; $i -lt $lines.Count; $i++) { if ($lines[$i] -match '\*/') { $end = $i; break } }
    $lines[0..$end] | Set-Content (Join-Path $lic "$name.txt")
}
Save-HeaderLicense (Join-Path $src 'ext\xxHash\src\include\xxhash.h') 'xxhash'
Save-HeaderLicense (Join-Path $src 'ext\sampleicc\src\include\iccProfileReader.h') 'sampleicc'
if (-not (Get-ChildItem (Join-Path $dest 'bin') -Filter 'OpenColorIO*.dll' -ErrorAction SilentlyContinue)) {
    throw "OpenColorIO DLL'i kurulmadı: $dest\bin"
}
Write-Host "OpenColorIO $ocioVersion -> $dest"
