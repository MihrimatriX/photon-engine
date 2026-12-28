# package.ps1 — Release derlemesinden taşınabilir (kurulum gerektirmeyen) bir paket üretir:
#   dist\PhotonEngine-<sürüm>-win64\  ve  dist\PhotonEngine-<sürüm>-win64.zip
# İçerik: iki exe, DLL'ler, VC++ çalışma zamanı (uygulama yanına, kurulum gerekmez),
# assets\, örnek proje, 3ds Max / Maya / Blender eklentileri (integrations\), kullanım
# kılavuzu ve bağımlılık lisansları. Hem vcpkg'li (release) hem vcpkg'siz (fetch-release,
# CI) derlemeyle çalışır; dağıtılan her bileşenin lisans metni bulunamazsa durur.
#   powershell -ExecutionPolicy Bypass -File scripts\package.ps1 [-Build build\fetch-release]
param([string]$Build = 'build\release')

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path
$build = Join-Path $repo $Build
$app = Join-Path $build 'src\app'

$version = ([regex]'project\(PhotonEngine VERSION ([\d.]+)').Match((Get-Content -Raw (Join-Path $repo 'CMakeLists.txt'))).Groups[1].Value
$name = "PhotonEngine-$version-win64"
$out = Join-Path $repo "dist\$name"
foreach ($f in (Join-Path $app 'photon_app.exe'), (Join-Path $build 'photon_render.exe')) {
    if (-not (Test-Path $f)) { throw "$f yok — önce: cmake --build --preset release" }
}

if (Test-Path $out) { Remove-Item -Recurse -Force $out }
New-Item -ItemType Directory -Force -Path $out, "$out\ornekler", "$out\lisanslar" | Out-Null

# Programlar ve DLL'ler (photon_app'in yanındakiler: Embree, OIDN, TBB, GLFW, OpenUSD, OpenColorIO, OpenVDB,
# Open CASCADE TK*.dll).
Copy-Item (Join-Path $app 'photon_app.exe'), (Join-Path $build 'photon_render.exe') $out
Copy-Item (Join-Path $app '*.dll') $out
Copy-Item -Recurse (Join-Path $app 'assets') $out
# OpenUSD eklenti tanımları (plugInfo.json, şemalar): usd_ms.dll'in yanında usd\ ve plugin\usd\.
$hasUsd = Test-Path (Join-Path $app 'usd_ms.dll')
if ($hasUsd) {
    Copy-Item -Recurse (Join-Path $app 'usd') $out
    New-Item -ItemType Directory -Force -Path "$out\plugin" | Out-Null
    Copy-Item -Recurse (Join-Path $app 'plugin\usd') "$out\plugin"
}
# MaterialX standart kütüphanesi (düğüm tanımları): .mtlx malzemeleri bununla okunur.
$hasMtlx = Test-Path (Join-Path $app 'materialx\libraries')
if ($hasMtlx) {
    New-Item -ItemType Directory -Force -Path "$out\materialx" | Out-Null
    Copy-Item -Recurse (Join-Path $app 'materialx\libraries') "$out\materialx"
}
# Hydra render delegesi (hdPhoton.dll + plugInfo.json): photon_render --hydra bunu exe'nin yanındaki
# hydra\ klasöründen yükler; usdview gibi aynı USD derlemesini kullanan uygulamalar PXR_PLUGINPATH_NAME ile.
$hydraDir = Join-Path $build 'hydra'
if ($hasUsd -and (Test-Path (Join-Path $hydraDir 'plugInfo.json'))) {
    New-Item -ItemType Directory -Force -Path "$out\hydra" | Out-Null
    Copy-Item (Join-Path $hydraDir 'hdPhoton.dll'), (Join-Path $hydraDir 'plugInfo.json') "$out\hydra"
}

# VC++ çalışma zamanı: Microsoft "app-local" dağıtıma izin verir; böylece hedef
# makinede vc_redist kurulu olmasa (ya da eski sürüm olsa) da çalışır. Geliştirici
# kabuğundaysak derleyicinin kendi redist klasörü, değilse en yeni kurulu sürüm.
$crt = $null
if ($env:VCToolsRedistDir) {
    $crt = Get-ChildItem (Join-Path $env:VCToolsRedistDir 'x64') -Directory -Filter 'Microsoft.VC*.CRT' -ErrorAction SilentlyContinue |
        Select-Object -First 1
}
if (-not $crt) {
    $crt = Get-ChildItem 'C:\Program Files\Microsoft Visual Studio\*\*\VC\Redist\MSVC\*\x64\Microsoft.VC*.CRT' -Directory |
        Sort-Object FullName -Descending | Select-Object -First 1
}
if (-not $crt) { throw 'VC++ Redist klasörü bulunamadı (Visual Studio kurulu mu?)' }
foreach ($dll in 'msvcp140.dll', 'vcruntime140.dll', 'vcruntime140_1.dll') { Copy-Item (Join-Path $crt.FullName $dll) $out }

# Örnek proje: bench sahnesi, yolları paketteki assets\'e göre düzeltilmiş.
# (.NET ile okunur/yazılır: Windows PowerShell 5.1'in varsayılan ANSI kodlaması Türkçe düğüm adlarını bozar.)
$proj = [IO.File]::ReadAllText((Join-Path $repo 'bench\scenes\showcase.photon')).Replace('../../assets/', '../assets/')
[IO.File]::WriteAllText("$out\ornekler\vitrin.photon", $proj, (New-Object Text.UTF8Encoding $false))

Copy-Item (Join-Path $repo 'packaging\KULLANIM.txt') $out

# DCC eklentileri (canlı bağlantı betikleri): Python önbellekleri hariç.
Copy-Item -Recurse (Join-Path $repo 'integrations') $out
Get-ChildItem "$out\integrations" -Recurse -Directory -Filter '__pycache__' | Remove-Item -Recurse -Force

# Lisanslar: dağıttığımız her bileşenin metni.
Copy-Item (Join-Path $repo 'docs\THIRD_PARTY.md') "$out\lisanslar"
Copy-Item (Join-Path $repo 'third_party\oidn\LICENSE.txt') "$out\lisanslar\oidn.txt"
Copy-Item (Join-Path $repo 'third_party\embree\LICENSE.txt') "$out\lisanslar\embree.txt"
# oneTBB (tbb12.dll) USD'siz derlemede OIDN paketinden gelir; lisansı Embree'ninkiyle aynı Apache-2.0 metnidir.
if (-not $hasUsd -and (Test-Path "$out\tbb12.dll")) { Copy-Item (Join-Path $repo 'third_party\embree\LICENSE.txt') "$out\lisanslar\onetbb.txt" }
if ($hasUsd) {
    Copy-Item (Join-Path $repo 'third_party\usd\LICENSE.txt') "$out\lisanslar\openusd.txt"
    Copy-Item (Join-Path $repo 'third_party\tbb\LICENSE.txt') "$out\lisanslar\onetbb.txt"
    # OpenSubdiv usd_ms.dll'in içine statik bağlanır (Hydra'lı USD derlemesi).
    $osdLicense = Join-Path $repo 'third_party\usd\LICENSE-opensubdiv.txt'
    if (Test-Path $osdLicense) { Copy-Item $osdLicense "$out\lisanslar\opensubdiv.txt" }
}
# OpenColorIO ve DLL'ine gömülü bağımlılıkları (yaml-cpp, expat, pystring, Imath, minizip-ng, zlib,
# xxHash, SampleICC).
$ocioLicense = Join-Path $repo 'third_party\ocio\LICENSE'
if (Test-Path $ocioLicense) {
    Copy-Item $ocioLicense "$out\lisanslar\opencolorio.txt"
    Get-ChildItem (Join-Path $repo 'third_party\ocio\licenses') -Filter '*.txt' -ErrorAction SilentlyContinue |
        ForEach-Object { Copy-Item $_.FullName "$out\lisanslar\ocio-$($_.Name)" }
}
# OpenVDB ve DLL'ine gömülü/içindeki bağımlılıkları (zlib, Zstd; Blosc, LZ4, FastLZ, Imath Half).
$vdbLicense = Join-Path $repo 'third_party\openvdb\LICENSE'
if (Test-Path $vdbLicense) {
    Copy-Item $vdbLicense "$out\lisanslar\openvdb.txt"
    Get-ChildItem (Join-Path $repo 'third_party\openvdb\licenses') -Filter '*.txt' -ErrorAction SilentlyContinue |
        ForEach-Object { Copy-Item $_.FullName "$out\lisanslar\openvdb-$($_.Name)" }
}
# Open CASCADE (LGPL-2.1 + OCCT istisnası): lisans metinleri ve kaynak bildirimi. Kitaplık değiştirilmeden,
# yalnız DLL olarak dağıtılır; kullanıcı TK*.dll'leri aynı sürümün kendi derlemesiyle değiştirebilir.
$occtDir = Join-Path $repo 'third_party\occt'
if (Test-Path (Join-Path $occtDir 'LICENSE_LGPL_21.txt')) {
    Copy-Item (Join-Path $occtDir 'LICENSE_LGPL_21.txt') "$out\lisanslar\opencascade-LGPL-2.1.txt"
    Copy-Item (Join-Path $occtDir 'OCCT_LGPL_EXCEPTION.txt') "$out\lisanslar\opencascade-LGPL-istisnasi.txt"
    @(
        'Open CASCADE Technology 8.0.2 (https://dev.opencascade.org)',
        'Kaynak: https://github.com/Open-Cascade-SAS/OCCT etiket V8_0_2, değiştirilmeden derlendi',
        '(PhotonEngine deposu: scripts/build_occt.ps1). TK*.dll dosyaları LGPL-2.1 kapsamındadır ve',
        'aynı arayüzle derlenmiş başka bir sürümle değiştirilebilir.'
    ) | Out-File "$out\lisanslar\opencascade-KAYNAK.txt" -Encoding utf8
}
# Her bileşen: vcpkg'nin copyright dosyası ya da FetchContent kaynağındaki LICENSE.
function Copy-License([string]$name, [string[]]$vcpkgNames, [string[]]$fetchDirs) {
    foreach ($v in $vcpkgNames) {
        $f = Join-Path $build "vcpkg_installed\x64-windows\share\$v\copyright"
        if (Test-Path $f) { Copy-Item $f "$out\lisanslar\$name.txt"; return }
    }
    foreach ($d in $fetchDirs) {
        $dir = Join-Path $build "_deps\$d"
        if (-not (Test-Path $dir)) { continue }
        $lic = Get-ChildItem $dir -File | Where-Object Name -match '^(LICENSE|COPYING)' | Select-Object -First 1
        if ($lic) { Copy-Item $lic.FullName "$out\lisanslar\$name.txt"; return }
    }
    throw "$name lisans metni bulunamadı (dağıtılan bileşenin lisansı pakete girmeli)"
}
Copy-License 'glfw' @('glfw3') @('glfw-src')
if ($hasMtlx) {
    # MaterialX (Apache-2.0) ve içindeki pugixml (MIT; metni başlığın sonunda).
    $mtlxLicense = Join-Path $repo 'third_party\materialx\LICENSE'
    if (Test-Path $mtlxLicense) { Copy-Item $mtlxLicense "$out\lisanslar\materialx.txt" }
    else { Copy-License 'materialx' @() @('materialx-src') }
    $pugi = Join-Path $build '_deps\materialx-src\source\MaterialXFormat\External\PugiXML\pugixml.hpp'
    if (Test-Path $pugi) {
        $text = [IO.File]::ReadAllText($pugi)
        $at = $text.LastIndexOf('/**')
        if ($at -lt 0 -or $text.IndexOf('Permission is hereby granted', $at) -lt 0) { throw 'pugixml lisans metni bulunamadı' }
        [IO.File]::WriteAllText("$out\lisanslar\pugixml.txt", $text.Substring($at))
    }
}
Copy-License 'imgui' @('imgui') @('imgui_fc-src')
Copy-License 'imguizmo' @('imguizmo') @('imguizmo_fc-src')
Copy-License 'nlohmann-json' @('nlohmann-json') @('nlohmann_json-src')
Copy-License 'cgltf' @() @('cgltf-src')
Copy-License 'stb' @() @('stb-src')
Copy-License 'tinyobjloader' @() @('tinyobjloader-src')
Copy-License 'ufbx' @() @((Get-ChildItem (Join-Path $build '_deps') -Directory -Filter 'ufbx-*' | Select-Object -First 1).Name)
if (Test-Path (Join-Path $build '_deps\alembic-src')) {
    Copy-License 'alembic' @() @('alembic-src')
    Copy-License 'imath' @() @('imath-src')
}
# Rhino .3dm (openNURBS, statik): LICENSE gömülü zlib'in lisansını da içerir; Windows'ta FreeType ve
# uuid derlenmez.
if (Test-Path (Join-Path $build '_deps\opennurbs-src')) { Copy-License 'opennurbs' @() @('opennurbs-src') }
# glTF sıkıştırması ve WebP dokular.
Copy-License 'meshoptimizer' @() @('meshoptimizer-src')
if (Test-Path (Join-Path $build '_deps\draco-src')) { Copy-License 'draco' @() @('draco-src') }
if (Test-Path (Join-Path $build '_deps\libwebp-src')) {
    Copy-License 'libwebp' @() @('libwebp-src')
    Copy-Item (Join-Path $build '_deps\libwebp-src\PATENTS') "$out\lisanslar\libwebp-patents.txt"
}
# tinyexr'in BSD-3 metni ayrı dosyada değil, başlığın en üstündeki yorum bloğunda.
$h = Get-Content (Join-Path $build '_deps\tinyexr-src\tinyexr.h') -TotalCount 120
$end = 3; while ($end -lt $h.Count -and $h[$end] -notmatch '^\s*#') { $end++ }
$h[2..($end - 1)] | Set-Content "$out\lisanslar\tinyexr.txt"

$zip = "$out.zip"
if (Test-Path $zip) { Remove-Item -Force $zip }
Compress-Archive -Path $out -DestinationPath $zip -CompressionLevel Optimal
$mb = [math]::Round((Get-Item $zip).Length / 1MB, 1)
Write-Host "$zip ($mb MB)"
