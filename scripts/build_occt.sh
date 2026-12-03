#!/usr/bin/env bash
# build_occt.sh — Open CASCADE Technology'yi (OCCT, LGPL-2.1 + OCCT istisnası) kaynaktan third_party/occt
# altına kurar: STEP (.stp/.step) ve IGES (.igs/.iges) CAD içe aktarma. Linux/macOS geliştirme
# makineleri içindir; Windows karşılığı scripts/build_occt.ps1 (CI onu kullanır).
#
#   scripts/build_occt.sh        # ~20–25 dk (4 çekirdek), bir kez
#   JOBS=16 scripts/build_occt.sh
#
# LGPL olduğu için yalnız paylaşılan kitaplık olarak derlenir ve motor ona dinamik bağlanır (kural:
# docs/THIRD_PARTY.md). Kaynak değiştirilmez; sürüm etiketi sabittir. Yalnız gereken araç takımları
# (BUILD_ADDITIONAL_TOOLKITS) ve bağımlılıkları derlenir: TKDESTEP, TKDEIGES, TKXCAF (montaj ağacı, adlar,
# renkler, katmanlar) ve TKMesh (üçgenleme). TKXCAF görüntüleme araç takımlarına (TKService, TKV3d)
# bağlıdır; onlar OpenGL, FreeType, FreeImage ve Tcl/Tk olmadan derlenir. Hiçbir dış bağımlılık yok.
# Sürüm kipinde OCCT istisna denetimleri açık kalır (BUILD_RELEASE_DISABLE_EXCEPTIONS=OFF): bozuk bir
# CAD dosyası çökme yerine yakalanabilir bir Standard_Failure verir. Kurulan kitaplıklar birbirini
# kendi klasörlerinde bulur (RUNPATH $ORIGIN): motorun RUNPATH'i dolaylı bağımlılıklara uygulanmaz.
set -euo pipefail

OCCT_VERSION="V8_0_2"

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORK="${PHOTON_DEPS_WORK:-$ROOT/build/deps}"
JOBS="${JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)}"
DEST="$ROOT/third_party/occt"
mkdir -p "$WORK"

if [[ -f "$DEST/lib/cmake/opencascade/OpenCASCADEConfig.cmake" ]]; then
    echo "Open CASCADE zaten var: $DEST"
    exit 0
fi

if [[ ! -d "$WORK/occt-src/.git" ]]; then
    git clone --depth 1 --branch "$OCCT_VERSION" https://github.com/Open-Cascade-SAS/OCCT.git "$WORK/occt-src"
fi

cmake -S "$WORK/occt-src" -B "$WORK/occt-build" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DINSTALL_DIR="$DEST" \
    -DINSTALL_DIR_LAYOUT=Unix \
    '-DCMAKE_INSTALL_RPATH=$ORIGIN' \
    -DBUILD_LIBRARY_TYPE=Shared \
    -DBUILD_CPP_STANDARD=C++17 \
    -DBUILD_RELEASE_DISABLE_EXCEPTIONS=OFF \
    -DBUILD_MODULE_FoundationClasses=OFF -DBUILD_MODULE_ModelingData=OFF \
    -DBUILD_MODULE_ModelingAlgorithms=OFF -DBUILD_MODULE_Visualization=OFF \
    -DBUILD_MODULE_ApplicationFramework=OFF -DBUILD_MODULE_DataExchange=OFF -DBUILD_MODULE_Draw=OFF \
    -DBUILD_ADDITIONAL_TOOLKITS="TKDESTEP;TKDEIGES;TKXCAF;TKMesh" \
    -DBUILD_DOC_Overview=OFF -DINSTALL_TEST_CASES=OFF -DINSTALL_SAMPLES=OFF \
    -DUSE_FREETYPE=OFF -DUSE_OPENGL=OFF -DUSE_GLES2=OFF -DUSE_TK=OFF -DUSE_XLIB=OFF \
    -DUSE_FREEIMAGE=OFF -DUSE_RAPIDJSON=OFF -DUSE_DRACO=OFF -DUSE_TBB=OFF -DUSE_VTK=OFF \
    -DUSE_OPENVR=OFF -DUSE_FFMPEG=OFF -DUSE_D3D=OFF
cmake --build "$WORK/occt-build" -j "$JOBS"
cmake --install "$WORK/occt-build"

# Lisans: LGPL-2.1 metni ve OCCT istisnası (paket lisanslar/ klasörüne alınır).
cp "$WORK/occt-src/LICENSE_LGPL_21.txt" "$DEST/LICENSE_LGPL_21.txt"
cp "$WORK/occt-src/OCCT_LGPL_EXCEPTION.txt" "$DEST/OCCT_LGPL_EXCEPTION.txt"
echo "Open CASCADE $OCCT_VERSION -> $DEST"
echo "Yeniden yapılandırın: cmake --preset <ön ayar>  (Open CASCADE: found ... satırı görünmeli)"
