# build_openvdb.ps1 — OpenVDB'yi (ASWF, Apache-2.0) ve NanoVDB başlıklarını kaynaktan third_party\openvdb
# altına kurar. CMake onu bulunca .vdb hacimleri (duman, bulut, ateş) açılır; bulunmazsa motor
# hacimsiz derlenir ve .vdb dosyaları bir uyarıyla atlanır.
#
#   MSVC geliştirici kabuğunda (scripts\devshell.ps1 ya da "x64 Native Tools"), build_usd.ps1'den sonra:
#   powershell -ExecutionPolicy Bypass -File scripts\build_openvdb.ps1 [-Work C:\vdw] [-Jobs 8]
#
# Paylaşılan kitaplık (openvdb.dll, bin\ altına kurulur). OpenVDB 14'ün kendi bağımlılıkları: oneTBB
# (USD ile aynı sabit sürüm, third_party\tbb), zlib (zlib lisansı) ve Zstd (BSD-3). İkisi sabit
# sürümlerinden statik derlenip DLL'in içine gömülür. Blosc, LZ4, FastLZ ve Imath Half'in bir kopyası
# OpenVDB çekirdeğinin içinde gelir. Komut satırı araçları, Python ve AX kapalı. NanoVDB yalnız başlık
# olarak kurulur. CI bu betiğin özetiyle önbellekler. Linux karşılığı scripts/build_openvdb.sh.
param(
    [string]$Work = (Join-Path $env:SystemDrive 'vdw'),
    [int]$Jobs = [Environment]::ProcessorCount
)

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path
$openvdbVersion = 'v14.0.0'
$zlibVersion = 'v1.3.1'
$zstdVersion = 'v1.5.7'
$dest = Join-Path $repo 'third_party\openvdb'
$tbbDir = Join-Path $repo 'third_party\tbb\lib\cmake\tbb'
$deps = Join-Path $Work 'deps'
New-Item -ItemType Directory -Force -Path $Work | Out-Null

function Invoke-Native([string]$exe, [string[]]$argv) {
    & $exe @argv
    if ($LASTEXITCODE -ne 0) { throw "$exe çıkış kodu $LASTEXITCODE" }
}
function Get-Source([string]$url, [string]$version, [string]$dir) {
    if (-not (Test-Path (Join-Path $dir '.git'))) {
        Invoke-Native git @('clone', '--depth', '1', '--branch', $version, $url, $dir)
    }
}
function To-Cmake([string]$p) { $p -replace '\\', '/' }

if (Test-Path (Join-Path $dest 'lib\cmake\OpenVDB\OpenVDBConfig.cmake')) {
    Write-Host "OpenVDB already present in $dest"
    exit 0
}
if (-not (Get-Command cl -ErrorAction SilentlyContinue)) {
    throw 'cl.exe bulunamadı: betiği MSVC geliştirici kabuğunda çalıştırın (scripts\devshell.ps1).'
}
if (-not (Test-Path (Join-Path $tbbDir 'TBBConfig.cmake'))) {
    throw "oneTBB bulunamadı ($tbbDir): önce scripts\build_usd.ps1 çalıştırın."
}

# 1. zlib ve Zstd: statik (/MD), DLL'in içine gömülür.
$zlibSrc = Join-Path $Work 'zs'
Get-Source 'https://github.com/madler/zlib.git' $zlibVersion $zlibSrc
$zlibBld = Join-Path $Work 'zb'
Invoke-Native cmake @('-S', $zlibSrc, '-B', $zlibBld, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
    "-DCMAKE_INSTALL_PREFIX=$(To-Cmake $deps)", '-DZLIB_BUILD_EXAMPLES=OFF')
Invoke-Native cmake @('--build', $zlibBld, '--parallel', "$Jobs")
Invoke-Native cmake @('--install', $zlibBld)
# Yalnız statik kalsın (zlibstatic.lib): DLL ve içe aktarma kitaplığı silinir.
Remove-Item -Force -ErrorAction SilentlyContinue (Join-Path $deps 'lib\zlib.lib'), (Join-Path $deps 'bin\zlib.dll')

$zstdSrc = Join-Path $Work 'ss'
Get-Source 'https://github.com/facebook/zstd.git' $zstdVersion $zstdSrc
$zstdBld = Join-Path $Work 'sb'
Invoke-Native cmake @('-S', (Join-Path $zstdSrc 'build\cmake'), '-B', $zstdBld, '-G', 'Ninja',
    '-DCMAKE_BUILD_TYPE=Release', "-DCMAKE_INSTALL_PREFIX=$(To-Cmake $deps)", '-DCMAKE_INSTALL_LIBDIR=lib',
    '-DZSTD_BUILD_PROGRAMS=OFF', '-DZSTD_BUILD_SHARED=OFF', '-DZSTD_BUILD_STATIC=ON', '-DZSTD_BUILD_TESTS=OFF',
    '-DZSTD_LEGACY_SUPPORT=OFF')
Invoke-Native cmake @('--build', $zstdBld, '--parallel', "$Jobs")
Invoke-Native cmake @('--install', $zstdBld)

# 2. OpenVDB çekirdeği (paylaşılan) + NanoVDB başlıkları.
$src = Join-Path $Work 's'
Get-Source 'https://github.com/AcademySoftwareFoundation/openvdb.git' $openvdbVersion $src
# zlib çekirdeğin özel bağımlılığıdır (hiçbir genel başlık zlib.h içermez), ama 14.0.0 onu paylaşılan
# hedefin genel bağlantı arayüzüne de yazar: tüketen proje ZLIB::ZLIB bulamazsa yapılandırma durur.
# Genel listeden çıkarılır; özel bağlantı (OPENVDB_CORE_PRIVATE_DEPENDENT_LIBS) kalır.
$coreCmake = Join-Path $src 'openvdb\openvdb\CMakeLists.txt'
$text = [IO.File]::ReadAllText($coreCmake)
$text = $text -replace '(?m)^  list\(APPEND OPENVDB_CORE_DEPENDENT_LIBS ZLIB::ZLIB\)\r?$', '  # photon: zlib yalniz ozel bagimlilik'
[IO.File]::WriteAllText($coreCmake, $text)
$bld = Join-Path $Work 'b'
Invoke-Native cmake @('-S', $src, '-B', $bld, '-G', 'Ninja',
    '-DCMAKE_BUILD_TYPE=Release',
    "-DCMAKE_INSTALL_PREFIX=$(To-Cmake $dest)",
    '-DCMAKE_INSTALL_LIBDIR=lib',
    "-DTBB_DIR=$(To-Cmake $tbbDir)",
    "-DZLIB_ROOT=$(To-Cmake $deps)", '-DZLIB_USE_STATIC_LIBS=ON',
    "-DZstd_ROOT=$(To-Cmake $deps)", '-DZSTD_USE_STATIC_LIBS=ON',
    '-DOPENVDB_CORE_SHARED=ON', '-DOPENVDB_CORE_STATIC=OFF',
    '-DOPENVDB_BUILD_BINARIES=OFF', '-DOPENVDB_BUILD_PYTHON_MODULE=OFF', '-DOPENVDB_BUILD_UNITTESTS=OFF',
    '-DOPENVDB_BUILD_DOCS=OFF', '-DOPENVDB_BUILD_AX=OFF', '-DUSE_EXR=OFF', '-DUSE_PNG=OFF', '-DUSE_CCACHE=OFF',
    '-DOPENVDB_BUILD_NANOVDB=ON', '-DUSE_NANOVDB=ON', '-DNANOVDB_BUILD_TOOLS=OFF', '-DNANOVDB_USE_OPENVDB=ON',
    '-DNANOVDB_USE_ZLIB=OFF', '-DNANOVDB_USE_BLOSC=OFF',
    '-DOPENVDB_FUTURE_DEPRECATION=OFF')
Invoke-Native cmake @('--build', $bld, '--parallel', "$Jobs")
Invoke-Native cmake @('--install', $bld)

# Lisanslar (paket lisanslar\ klasörüne alır): OpenVDB, DLL'e gömülen zlib/Zstd ve çekirdeğin içindeki
# kopyalar (Blosc, LZ4, FastLZ, Imath Half; ext\THIRD-PARTY.md hepsinin tam metnini taşır).
Copy-Item (Join-Path $src 'LICENSE') (Join-Path $dest 'LICENSE') -Force
$lic = Join-Path $dest 'licenses'
New-Item -ItemType Directory -Force -Path $lic | Out-Null
Copy-Item (Join-Path $src 'ext\THIRD-PARTY.md') (Join-Path $lic 'openvdb-third-party.txt')
Copy-Item (Join-Path $zlibSrc 'LICENSE') (Join-Path $lic 'zlib.txt')
Copy-Item (Join-Path $zstdSrc 'LICENSE') (Join-Path $lic 'zstd.txt')
if (-not (Get-ChildItem (Join-Path $dest 'bin') -Filter 'openvdb*.dll' -ErrorAction SilentlyContinue)) {
    throw "OpenVDB DLL'i kurulmadı: $dest\bin"
}
Write-Host "OpenVDB $openvdbVersion -> $dest"
