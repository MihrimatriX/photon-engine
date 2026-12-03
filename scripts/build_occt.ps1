# build_occt.ps1 — Open CASCADE Technology'yi (OCCT, LGPL-2.1 + OCCT istisnası) kaynaktan third_party\occt
# altına kurar: STEP (.stp/.step) ve IGES (.igs/.iges) CAD içe aktarma. CMake onu bulunca CAD içe aktarma
# açılır; bulunmazsa motor CAD'siz derlenir ve bu dosyalar desteklenmez.
#
#   MSVC geliştirici kabuğunda (scripts\devshell.ps1 ya da "x64 Native Tools"):
#   powershell -ExecutionPolicy Bypass -File scripts\build_occt.ps1 [-Work C:\occ] [-Jobs 8]
#
# LGPL olduğu için yalnız DLL olarak derlenir (bin\TK*.dll) ve motor ona dinamik bağlanır. Kaynak
# değiştirilmez; sürüm etiketi sabittir. Yalnız gereken araç takımları ve bağımlılıkları derlenir:
# TKDESTEP, TKDEIGES, TKXCAF (montaj ağacı, adlar, renkler, katmanlar) ve TKMesh (üçgenleme). TKXCAF
# görüntüleme araç takımlarına (TKService, TKV3d) bağlıdır; onlar OpenGL, Direct3D, FreeType, FreeImage
# ve Tcl/Tk olmadan derlenir. Dış bağımlılık yok. Sürüm kipinde OCCT istisna denetimleri açık kalır:
# bozuk bir CAD dosyası çökme yerine yakalanabilir bir Standard_Failure verir. MSVC'de önderlenmiş
# başlıklar (BUILD_USE_PCH) derlemeyi belirgin kısaltır. Unix dizin düzeni (bin\,
# lib\, lib\cmake\opencascade) iki platformda da aynı yolları verir. CI bu betiğin özetiyle önbellekler.
# Linux karşılığı scripts/build_occt.sh.
param(
    [string]$Work = (Join-Path $env:SystemDrive 'occ'),
    [int]$Jobs = [Environment]::ProcessorCount
)

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path
$occtVersion = 'V8_0_2'
$dest = Join-Path $repo 'third_party\occt'
New-Item -ItemType Directory -Force -Path $Work | Out-Null

function Invoke-Native([string]$exe, [string[]]$argv) {
    & $exe @argv
    if ($LASTEXITCODE -ne 0) { throw "$exe çıkış kodu $LASTEXITCODE" }
}
function To-Cmake([string]$p) { $p -replace '\\', '/' }

if (Test-Path (Join-Path $dest 'lib\cmake\opencascade\OpenCASCADEConfig.cmake')) {
    Write-Host "Open CASCADE already present in $dest"
    exit 0
}
if (-not (Get-Command cl -ErrorAction SilentlyContinue)) {
    throw 'cl.exe bulunamadı: betiği MSVC geliştirici kabuğunda çalıştırın (scripts\devshell.ps1).'
}

# Derleme klasörü kısa bir yolda tutulur (Windows MAX_PATH).
$src = Join-Path $Work 's'
if (-not (Test-Path (Join-Path $src '.git'))) {
    Invoke-Native git @('clone', '--depth', '1', '--branch', $occtVersion, 'https://github.com/Open-Cascade-SAS/OCCT.git', $src)
}
$bld = Join-Path $Work 'b'
Invoke-Native cmake @('-S', $src, '-B', $bld, '-G', 'Ninja',
    '-DCMAKE_BUILD_TYPE=Release',
    "-DINSTALL_DIR=$(To-Cmake $dest)",
    '-DINSTALL_DIR_LAYOUT=Unix',
    '-DBUILD_LIBRARY_TYPE=Shared',
    '-DBUILD_CPP_STANDARD=C++17',
    '-DBUILD_RELEASE_DISABLE_EXCEPTIONS=OFF',
    '-DBUILD_USE_PCH=ON',
    '-DBUILD_MODULE_FoundationClasses=OFF', '-DBUILD_MODULE_ModelingData=OFF',
    '-DBUILD_MODULE_ModelingAlgorithms=OFF', '-DBUILD_MODULE_Visualization=OFF',
    '-DBUILD_MODULE_ApplicationFramework=OFF', '-DBUILD_MODULE_DataExchange=OFF', '-DBUILD_MODULE_Draw=OFF',
    '-DBUILD_ADDITIONAL_TOOLKITS=TKDESTEP;TKDEIGES;TKXCAF;TKMesh',
    '-DBUILD_DOC_Overview=OFF', '-DINSTALL_TEST_CASES=OFF', '-DINSTALL_SAMPLES=OFF',
    '-DUSE_FREETYPE=OFF', '-DUSE_OPENGL=OFF', '-DUSE_GLES2=OFF', '-DUSE_TK=OFF', '-DUSE_XLIB=OFF',
    '-DUSE_FREEIMAGE=OFF', '-DUSE_RAPIDJSON=OFF', '-DUSE_DRACO=OFF', '-DUSE_TBB=OFF', '-DUSE_VTK=OFF',
    '-DUSE_OPENVR=OFF', '-DUSE_FFMPEG=OFF', '-DUSE_D3D=OFF')
Invoke-Native cmake @('--build', $bld, '--parallel', "$Jobs")
Invoke-Native cmake @('--install', $bld)

# Lisans: LGPL-2.1 metni ve OCCT istisnası (paket lisanslar\ klasörüne alır).
Copy-Item -Force (Join-Path $src 'LICENSE_LGPL_21.txt') (Join-Path $dest 'LICENSE_LGPL_21.txt')
Copy-Item -Force (Join-Path $src 'OCCT_LGPL_EXCEPTION.txt') (Join-Path $dest 'OCCT_LGPL_EXCEPTION.txt')
if (-not (Test-Path (Join-Path $dest 'bin\TKDESTEP.dll'))) { throw "TKDESTEP.dll kurulmadı: $dest\bin" }
Write-Host "Open CASCADE $occtVersion -> $dest"
