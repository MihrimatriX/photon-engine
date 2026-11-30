#!/usr/bin/env bash
# build_openvdb.sh — OpenVDB'yi (ASWF, Apache-2.0) ve NanoVDB başlıklarını kaynaktan third_party/openvdb
# altına kurar. Linux/macOS geliştirme makineleri içindir; Windows karşılığı scripts/build_openvdb.ps1
# (CI onu kullanır).
#
#   scripts/build_openvdb.sh        # ~10–15 dk (4 çekirdek), bir kez
#   JOBS=16 scripts/build_openvdb.sh
#
# Paylaşılan kitaplık olarak derlenir. OpenVDB 14'ün kendi bağımlılıkları: oneTBB (USD ile aynı sabit
# sürüm, third_party/tbb — önce scripts/build_usd.sh), zlib (zlib lisansı) ve Zstd (BSD-3). İkisi sabit
# sürümlerinden statik derlenip kitaplığın içine gömülür; motora ayrıca bağlanmaz. Blosc, LZ4, FastLZ
# ve Imath Half'in birer kopyası OpenVDB çekirdeğinin içinde gelir (BSD-3 / BSD-2 / MIT). Komut satırı
# araçları, Python ve AX kapalı. NanoVDB yalnız başlık olarak kurulur (motor OpenVDB ızgaralarını
# NanoVDB'ye çevirir; GPU yolu aynı veriyi kullanacak).
set -euo pipefail

OPENVDB_VERSION="v14.0.0"
ZLIB_VERSION="v1.3.1"
ZSTD_VERSION="v1.5.7"

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORK="${PHOTON_DEPS_WORK:-$ROOT/build/deps}"
JOBS="${JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)}"
DEST="$ROOT/third_party/openvdb"
TBB_DIR="$ROOT/third_party/tbb/lib/cmake/tbb"
DEPS="$WORK/openvdb-deps"
mkdir -p "$WORK"

if [[ -f "$DEST/lib/cmake/OpenVDB/OpenVDBConfig.cmake" ]]; then
    echo "OpenVDB zaten var: $DEST"
    exit 0
fi
if [[ ! -f "$TBB_DIR/TBBConfig.cmake" ]]; then
    echo "oneTBB bulunamadı ($TBB_DIR): önce scripts/build_usd.sh çalıştırın." >&2
    exit 1
fi

clone() { # url sürüm klasör
    if [[ ! -d "$3/.git" ]]; then git clone --depth 1 --branch "$2" "$1" "$3"; fi
}

# 1. zlib ve Zstd: statik, PIC (paylaşılan OpenVDB'nin içine gömülür).
clone https://github.com/madler/zlib.git "$ZLIB_VERSION" "$WORK/zlib-src"
cmake -S "$WORK/zlib-src" -B "$WORK/zlib-build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$DEPS" -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DZLIB_BUILD_EXAMPLES=OFF
cmake --build "$WORK/zlib-build" -j "$JOBS"
cmake --install "$WORK/zlib-build"
rm -f "$DEPS"/lib/libz.so*   # yalnız statik kalsın

clone https://github.com/facebook/zstd.git "$ZSTD_VERSION" "$WORK/zstd-src"
cmake -S "$WORK/zstd-src/build/cmake" -B "$WORK/zstd-build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$DEPS" -DCMAKE_INSTALL_LIBDIR=lib -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
    -DZSTD_BUILD_PROGRAMS=OFF -DZSTD_BUILD_SHARED=OFF -DZSTD_BUILD_STATIC=ON -DZSTD_BUILD_TESTS=OFF \
    -DZSTD_LEGACY_SUPPORT=OFF
cmake --build "$WORK/zstd-build" -j "$JOBS"
cmake --install "$WORK/zstd-build"

# 2. OpenVDB çekirdeği (paylaşılan) + NanoVDB başlıkları.
clone https://github.com/AcademySoftwareFoundation/openvdb.git "$OPENVDB_VERSION" "$WORK/openvdb-src"
# zlib çekirdeğin özel bağımlılığıdır (hiçbir genel başlık zlib.h içermez), ama 14.0.0 onu paylaşılan
# hedefin genel bağlantı arayüzüne de yazar: tüketen proje ZLIB::ZLIB bulamazsa yapılandırma durur.
# Genel listeden çıkarılır; özel bağlantı (OPENVDB_CORE_PRIVATE_DEPENDENT_LIBS) kalır.
sed -i.orig 's/^  list(APPEND OPENVDB_CORE_DEPENDENT_LIBS ZLIB::ZLIB)$/  # photon: zlib yalnız özel bağımlılık/' \
    "$WORK/openvdb-src/openvdb/openvdb/CMakeLists.txt"
cmake -S "$WORK/openvdb-src" -B "$WORK/openvdb-build" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$DEST" \
    -DCMAKE_INSTALL_LIBDIR=lib \
    -DTBB_DIR="$TBB_DIR" \
    -DZLIB_ROOT="$DEPS" -DZLIB_USE_STATIC_LIBS=ON \
    -DZstd_ROOT="$DEPS" -DZSTD_USE_STATIC_LIBS=ON \
    -DOPENVDB_CORE_SHARED=ON -DOPENVDB_CORE_STATIC=OFF \
    -DOPENVDB_BUILD_BINARIES=OFF -DOPENVDB_BUILD_PYTHON_MODULE=OFF -DOPENVDB_BUILD_UNITTESTS=OFF \
    -DOPENVDB_BUILD_DOCS=OFF -DOPENVDB_BUILD_AX=OFF -DUSE_EXR=OFF -DUSE_PNG=OFF -DUSE_CCACHE=OFF \
    -DOPENVDB_BUILD_NANOVDB=ON -DUSE_NANOVDB=ON -DNANOVDB_BUILD_TOOLS=OFF -DNANOVDB_USE_OPENVDB=ON \
    -DNANOVDB_USE_ZLIB=OFF -DNANOVDB_USE_BLOSC=OFF \
    -DOPENVDB_FUTURE_DEPRECATION=OFF
cmake --build "$WORK/openvdb-build" -j "$JOBS"
cmake --install "$WORK/openvdb-build"

# Lisanslar (paket lisanslar/ klasörüne alınır): OpenVDB, içine gömülen zlib/Zstd ve çekirdeğin
# içindeki kopyalar (Blosc, LZ4, FastLZ, Imath Half; ext/THIRD-PARTY.md hepsinin tam metnini taşır).
cp "$WORK/openvdb-src/LICENSE" "$DEST/LICENSE"
LIC="$DEST/licenses"
mkdir -p "$LIC"
cp "$WORK/openvdb-src/ext/THIRD-PARTY.md" "$LIC/openvdb-third-party.txt"
cp "$WORK/zlib-src/LICENSE" "$LIC/zlib.txt"
cp "$WORK/zstd-src/LICENSE" "$LIC/zstd.txt"
echo "OpenVDB $OPENVDB_VERSION -> $DEST"
