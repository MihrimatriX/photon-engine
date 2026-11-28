#!/usr/bin/env bash
# build_ocio.sh — OpenColorIO'yu (ASWF, BSD-3) kaynaktan third_party/ocio altına kurar.
# Linux/macOS geliştirme makineleri içindir; Windows karşılığı scripts/build_ocio.ps1 (CI onu kullanır).
#
#   scripts/build_ocio.sh           # ~3–5 dk (4 çekirdek), bir kez
#   JOBS=16 scripts/build_ocio.sh
#
# Paylaşılan kitaplık olarak derlenir: OCIO'nun kendi bağımlılıkları (yaml-cpp, expat, pystring, Imath,
# minizip-ng, zlib; hepsi MIT/BSD/zlib lisanslı) OCIO_INSTALL_EXT_PACKAGES=ALL ile sabit sürümlerinden
# indirilip kitaplığın içine statik gömülür, motora ayrıca bağlanmaz ve sistemdekilerle çakışmaz.
# Uygulamalar, Python, testler ve GPU testleri kapalı. Yerleşik ACES 2 yapılandırmaları kitaplığın
# içindedir (ocio://cg-config-latest), ayrıca dosya gerekmez.
set -euo pipefail

OCIO_VERSION="v2.6.0"

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORK="${PHOTON_DEPS_WORK:-$ROOT/build/deps}"
JOBS="${JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)}"
DEST="$ROOT/third_party/ocio"
mkdir -p "$WORK"

if [[ -f "$DEST/lib/cmake/OpenColorIO/OpenColorIOConfig.cmake" || -f "$DEST/lib64/cmake/OpenColorIO/OpenColorIOConfig.cmake" ]]; then
    echo "OpenColorIO zaten var: $DEST"
    exit 0
fi

if [[ ! -d "$WORK/ocio-src/.git" ]]; then
    git clone --depth 1 --branch "$OCIO_VERSION" https://github.com/AcademySoftwareFoundation/OpenColorIO.git "$WORK/ocio-src"
fi
cmake -S "$WORK/ocio-src" -B "$WORK/ocio-build" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$DEST" \
    -DCMAKE_INSTALL_LIBDIR=lib \
    -DBUILD_SHARED_LIBS=ON \
    -DOCIO_INSTALL_EXT_PACKAGES=ALL \
    -DOCIO_BUILD_APPS=OFF \
    -DOCIO_BUILD_TESTS=OFF \
    -DOCIO_BUILD_GPU_TESTS=OFF \
    -DOCIO_BUILD_PYTHON=OFF \
    -DOCIO_BUILD_DOCS=OFF \
    -DOCIO_BUILD_OPENFX=OFF \
    -DOCIO_BUILD_JAVA=OFF \
    -DOCIO_BUILD_NUKE=OFF
cmake --build "$WORK/ocio-build" -j "$JOBS"
cmake --install "$WORK/ocio-build"
cp "$WORK/ocio-src/LICENSE" "$DEST/LICENSE"
# DLL'e/kitaplığa gömülen bağımlılıkların lisans metinleri (paket lisanslar/ klasörüne alır).
LIC="$DEST/licenses"
mkdir -p "$LIC"
for pkg in Imath libexpat libminizip-ng pystring yaml-cpp zlib; do
    f="$(find "$WORK/ocio-build/ext/build/$pkg" -maxdepth 4 \( -name 'LICENSE*' -o -name 'COPYING*' \) -not -path '*/test*/*' | head -1)"
    if [[ -n "$f" ]]; then cp "$f" "$LIC/${pkg#lib}.txt"; fi
done
sed -n '1,/\*\//p' "$WORK/ocio-src/ext/xxHash/src/include/xxhash.h" > "$LIC/xxhash.txt"
sed -n '1,/^\*\//p' "$WORK/ocio-src/ext/sampleicc/src/include/iccProfileReader.h" > "$LIC/sampleicc.txt"
echo "OpenColorIO $OCIO_VERSION -> $DEST"
