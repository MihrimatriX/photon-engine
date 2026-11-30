# build_usd.ps1 — OpenUSD'yi (Pixar, TOST-1.0 / Apache-2.0 tabanlı) kaynaktan third_party\usd altına,
# oneTBB'yi (Apache-2.0) third_party\tbb altına, MaterialX'i (ASWF, Apache-2.0) third_party\materialx
# altına, OpenSubdiv'i (Pixar, TOST-1.0 / Apache-2.0 tabanlı) third_party\opensubdiv altına kurar. CMake
# bunları bulunca OpenUSD içe aktarma (.usd, .usda, .usdc, .usdz), MaterialX (.mtlx, düğüm grafikleri)
# ve Hydra render delegesi (hdPhoton) açılır; bulunmazsa motor USD'siz derlenir.
#
#   MSVC geliştirici kabuğunda (scripts\devshell.ps1 ya da "x64 Native Tools"):
#   powershell -ExecutionPolicy Bypass -File scripts\build_usd.ps1 [-Work C:\pxu] [-Jobs 8]
#
# Tek DLL (usd_ms.dll, lib\ altına kurulur): çekirdek + Hydra (hd, hdsi, hdMtlx) + UsdImaging; Python,
# OpenGL, Storm, usdview, araçlar ve testler kapalı. Hydra'nın pxOsd'si OpenSubdiv ister: yalnız CPU,
# statik derlenip usd_ms.dll'in içine girer. USD'nin derlendiği TBB başlıkları motorun bağlandığı TBB ile
# aynı sürüm olmalı (tbb::detail::dN ad alanı ABI'nin parçası): oneTBB burada sabitlenir, sürümü
# OIDN'nin paketlediği tbb12.dll ile aynıdır (2023.1.0). Derleme klasörü kısa bir yolda tutulur
# (Windows MAX_PATH: USD'nin nesne dosyası yolları uzun). CI bu betiğin özetiyle önbellekler.
#
# MaterialX yalnız çekirdek + dosya biçimi (Core, Format), statik: usd_ms.dll'in içine girer, böylece
# usdMtlx eklentisi .mtlx dosyalarını UsdShade'e çevirir. Standart kütüphane (stdlib .mtlx tanımları)
# USD eklenti kaynaklarına kopyalanır (pakette usd\usdMtlx\resources\libraries). Sürüm, OpenUSD
# 26.11'in kendi build_usd.py'sinin sabitlediği sürümdür. Linux karşılığı scripts/build_usd.sh.
param(
    [string]$Work = (Join-Path $env:SystemDrive 'pxu'),
    [int]$Jobs = [Environment]::ProcessorCount
)

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path
$usdVersion = 'v26.11.1'
$mtlxVersion = 'v1.39.5'
$tbbVersion = '2023.1.0'
$tbbSha256 = 'cf6ee0c600fcb5c3a9b65e3e6e4781669d06f1bb1e37970d145fcde08eed8da9'
$osdVersion = 'v3_6_1'
$tbbDest = Join-Path $repo 'third_party\tbb'
$osdDest = Join-Path $repo 'third_party\opensubdiv'
$usdDest = Join-Path $repo 'third_party\usd'
$mtlxDest = Join-Path $repo 'third_party\materialx'
New-Item -ItemType Directory -Force -Path $Work | Out-Null

function Invoke-Native([string]$exe, [string[]]$argv) {
    & $exe @argv
    if ($LASTEXITCODE -ne 0) { throw "$exe çıkış kodu $LASTEXITCODE" }
}

# 1. oneTBB (derlenmiş paket; CMake yapılandırması redist\ ve lib\ yollarını kendisi bulur)
if (-not (Test-Path (Join-Path $tbbDest 'lib\cmake\tbb\TBBConfig.cmake'))) {
    $zip = Join-Path $Work "oneapi-tbb-$tbbVersion-win.zip"
    $url = "https://github.com/oneapi-src/oneTBB/releases/download/v$tbbVersion/oneapi-tbb-$tbbVersion-win.zip"
    Write-Host "Downloading $url"
    Invoke-WebRequest -Uri $url -OutFile $zip
    $hash = (Get-FileHash $zip -Algorithm SHA256).Hash.ToLower()
    if ($hash -ne $tbbSha256) { throw "oneTBB SHA-256 uyuşmuyor: $hash" }
    $unz = Join-Path $Work 'tbb-x'
    if (Test-Path $unz) { Remove-Item -Recurse -Force $unz }
    Expand-Archive -Path $zip -DestinationPath $unz -Force
    if (Test-Path $tbbDest) { Remove-Item -Recurse -Force $tbbDest }
    Move-Item (Join-Path $unz "oneapi-tbb-$tbbVersion") $tbbDest
    Write-Host "oneTBB $tbbVersion -> $tbbDest"
} else {
    Write-Host "oneTBB already present in $tbbDest"
}

# MaterialX desteğiyle kurulmuş USD'de usdMtlx eklentisi, Hydra'lı kurulumda UsdImaging başlıkları vardır;
# eski (MaterialX'siz ya da Hydra'sız) kurulum yeniden derlenir.
$usdMtlx = Join-Path $usdDest 'lib\usd\usdMtlx\resources\plugInfo.json'
$usdImaging = Join-Path $usdDest 'include\pxr\usdImaging\usdImaging\sceneIndex.h'
$mtlxConfig = Join-Path $mtlxDest 'lib\cmake\MaterialX\MaterialXConfig.cmake'
$osdConfig = Join-Path $osdDest 'lib\cmake\OpenSubdiv\OpenSubdivConfig.cmake'
if ((Test-Path (Join-Path $usdDest 'pxrConfig.cmake')) -and (Test-Path $usdMtlx) -and (Test-Path $usdImaging) -and
    (Test-Path $mtlxConfig) -and (Test-Path $osdConfig)) {
    Write-Host "OpenUSD + MaterialX + Hydra already present in $usdDest"
    exit 0
}
if (-not (Get-Command cl -ErrorAction SilentlyContinue)) {
    throw 'cl.exe bulunamadı: betiği MSVC geliştirici kabuğunda çalıştırın (scripts\devshell.ps1).'
}

# 2. MaterialX (sabit etiket): Core + Format, statik; üreteçler, görüntüleyici, Python kapalı.
if (-not ((Test-Path $mtlxConfig) -and (Test-Path (Join-Path $mtlxDest 'libraries\stdlib')))) {
    $msrc = Join-Path $Work 'm'
    if (-not (Test-Path (Join-Path $msrc '.git'))) {
        Invoke-Native git @('clone', '--depth', '1', '--branch', $mtlxVersion, 'https://github.com/AcademySoftwareFoundation/MaterialX.git', $msrc)
    }
    $mbld = Join-Path $Work 'mb'
    Invoke-Native cmake @('-S', $msrc, '-B', $mbld, '-G', 'Ninja',
        '-DCMAKE_BUILD_TYPE=Release',
        "-DCMAKE_INSTALL_PREFIX=$($mtlxDest -replace '\\', '/')",
        '-DMATERIALX_BUILD_SHARED_LIBS=OFF',
        '-DMATERIALX_BUILD_PYTHON=OFF',
        '-DMATERIALX_BUILD_VIEWER=OFF',
        '-DMATERIALX_BUILD_GRAPH_EDITOR=OFF',
        '-DMATERIALX_BUILD_DOCS=OFF',
        '-DMATERIALX_BUILD_TESTS=OFF',
        '-DMATERIALX_BUILD_RENDER=OFF',
        '-DMATERIALX_BUILD_GEN_GLSL=OFF',
        '-DMATERIALX_BUILD_GEN_OSL=OFF',
        '-DMATERIALX_BUILD_GEN_MDL=OFF',
        '-DMATERIALX_BUILD_GEN_MSL=OFF',
        '-DMATERIALX_BUILD_GEN_SLANG=OFF')
    Invoke-Native cmake @('--build', $mbld, '--target', 'install', '-j', "$Jobs")
    # Üreteçler kapalıyken MaterialX standart kütüphaneyi kurmaz; usdMtlx yalnız .mtlx tanımlarını okur.
    $libSrc = Join-Path $msrc 'libraries'
    Get-ChildItem -Path $libSrc -Recurse -Filter '*.mtlx' | ForEach-Object {
        $rel = $_.FullName.Substring($libSrc.Length).TrimStart('\')
        $dst = Join-Path (Join-Path $mtlxDest 'libraries') $rel
        New-Item -ItemType Directory -Force -Path (Split-Path $dst) | Out-Null
        Copy-Item -Force $_.FullName $dst
    }
    Copy-Item -Force (Join-Path $msrc 'LICENSE') (Join-Path $mtlxDest 'LICENSE')
    Write-Host "MaterialX $mtlxVersion -> $mtlxDest"
} else {
    Write-Host "MaterialX already present in $mtlxDest"
}

# 3. OpenSubdiv (sabit etiket; USD 26.11'in build_usd.py'siyle aynı): yalnız CPU çekirdeği (osdCPU),
#    statik; OpenGL, DirectX, CUDA, OpenCL, TBB, OpenMP ve örnekler kapalı.
if (-not (Test-Path $osdConfig)) {
    $osrc = Join-Path $Work 'o'
    if (-not (Test-Path (Join-Path $osrc '.git'))) {
        Invoke-Native git @('clone', '--depth', '1', '--branch', $osdVersion, 'https://github.com/PixarAnimationStudios/OpenSubdiv.git', $osrc)
    }
    $obld = Join-Path $Work 'ob'
    Invoke-Native cmake @('-S', $osrc, '-B', $obld, '-G', 'Ninja',
        '-DCMAKE_BUILD_TYPE=Release',
        "-DCMAKE_INSTALL_PREFIX=$($osdDest -replace '\\', '/')",
        '-DBUILD_SHARED_LIBS=OFF',
        '-DNO_EXAMPLES=ON', '-DNO_TUTORIALS=ON', '-DNO_REGRESSION=ON', '-DNO_DOC=ON', '-DNO_TESTS=ON',
        '-DNO_OMP=ON', '-DNO_TBB=ON', '-DNO_CUDA=ON', '-DNO_OPENCL=ON', '-DNO_CLEW=ON', '-DNO_DX=ON', '-DNO_METAL=ON',
        '-DNO_OPENGL=ON', '-DNO_GLEW=ON', '-DNO_GLFW=ON', '-DNO_PTEX=ON')
    Invoke-Native cmake @('--build', $obld, '--target', 'install', '-j', "$Jobs")
    Copy-Item -Force (Join-Path $osrc 'LICENSE.txt') (Join-Path $osdDest 'LICENSE.txt')
    Write-Host "OpenSubdiv $osdVersion -> $osdDest"
} else {
    Write-Host "OpenSubdiv already present in $osdDest"
}

# 4. OpenUSD kaynağı (sabit etiket)
$src = Join-Path $Work 'src'
if (-not (Test-Path (Join-Path $src '.git'))) {
    Invoke-Native git @('clone', '--depth', '1', '--branch', $usdVersion, 'https://github.com/PixarAnimationStudios/OpenUSD.git', $src)
}

# 5. Yapılandır, derle, kur
$bld = Join-Path $Work 'b'
$tbbCmake = (Join-Path $tbbDest 'lib\cmake\tbb') -replace '\\', '/'
$mtlxCmake = (Join-Path $mtlxDest 'lib\cmake\MaterialX') -replace '\\', '/'
$osdCmake = (Join-Path $osdDest 'lib\cmake\OpenSubdiv') -replace '\\', '/'
Invoke-Native cmake @('-S', $src, '-B', $bld, '-G', 'Ninja',
    '-DCMAKE_BUILD_TYPE=Release',
    "-DCMAKE_INSTALL_PREFIX=$($usdDest -replace '\\', '/')",
    "-DTBB_DIR=$tbbCmake",
    "-DMaterialX_DIR=$mtlxCmake",
    "-DOpenSubdiv_DIR=$osdCmake",
    '-DBUILD_SHARED_LIBS=ON',
    '-DPXR_BUILD_MONOLITHIC=ON',
    '-DPXR_ENABLE_PYTHON_SUPPORT=OFF',
    '-DPXR_BUILD_IMAGING=ON',
    '-DPXR_BUILD_USD_IMAGING=ON',
    '-DPXR_BUILD_USDVIEW=OFF',
    '-DPXR_BUILD_USD_TOOLS=OFF',
    '-DPXR_BUILD_USD_VALIDATION=OFF',
    '-DPXR_BUILD_EXEC=OFF',
    '-DPXR_BUILD_TESTS=OFF',
    '-DPXR_BUILD_EXAMPLES=OFF',
    '-DPXR_BUILD_TUTORIALS=OFF',
    '-DPXR_BUILD_DOCUMENTATION=OFF',
    '-DPXR_BUILD_HTML_DOCUMENTATION=OFF',
    '-DPXR_ENABLE_GL_SUPPORT=OFF',
    '-DPXR_ENABLE_MATERIALX_SUPPORT=ON',
    '-DPXR_ENABLE_OPENVDB_SUPPORT=OFF',
    '-DPXR_ENABLE_PTEX_SUPPORT=OFF',
    '-DPXR_ENABLE_OSL_SUPPORT=OFF',
    '-DPXR_BUILD_ALEMBIC_PLUGIN=OFF',
    '-DPXR_BUILD_DRACO_PLUGIN=OFF')
Invoke-Native cmake @('--build', $bld, '--target', 'install', '-j', "$Jobs")
Copy-Item -Force (Join-Path $src 'LICENSE.txt') (Join-Path $usdDest 'LICENSE.txt')
Copy-Item -Force (Join-Path $osdDest 'LICENSE.txt') (Join-Path $usdDest 'LICENSE-opensubdiv.txt')
if (-not (Test-Path (Join-Path $usdDest 'lib\usd_ms.dll'))) { throw 'usd_ms.dll kurulmadı' }
if (-not (Test-Path $usdMtlx)) { throw 'usdMtlx eklentisi kurulmadı (MaterialX desteği)' }
if (-not (Test-Path $usdImaging)) { throw 'UsdImaging kurulmadı (Hydra desteği)' }
Write-Host "OpenUSD $usdVersion -> $usdDest"
Write-Host "Reconfigure: cmake --preset fetch-release"
