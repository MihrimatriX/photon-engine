#!/usr/bin/env bash
# build_usd.sh — OpenUSD'yi (Pixar, TOST-1.0 / Apache-2.0 tabanlı) kaynaktan third_party/usd altına,
# oneTBB'yi (Apache-2.0) third_party/tbb altına, MaterialX'i (ASWF, Apache-2.0) third_party/materialx
# altına kurar. Linux/macOS geliştirme makineleri içindir;
# Windows karşılığı scripts/build_usd.ps1 (CI onu kullanır).
#
#   scripts/build_usd.sh            # ~10–15 dk (4 çekirdek), bir kez
#   JOBS=16 scripts/build_usd.sh
#
# Tek paylaşılan kitaplık (usd_ms): çekirdek + Hydra (hd, hdsi, hdMtlx) + UsdImaging; Python, OpenGL,
# Storm (hdSt/hdx), usdview, araçlar ve testler kapalı. Yükleyici sahne birleştirme, UsdGeom/UsdShade/
# UsdLux okur; hdPhoton (src/hydra) Hydra render delegesi olarak UsdImaging sahne indeksinden beslenir.
# Hydra'nın pxOsd'si OpenSubdiv ister: yalnız CPU, statik ve PIC derlenip usd_ms'in içine girer.
# USD'nin TBB başlıkları ile motorun bağlandığı TBB aynı sürüm olmalı (tbb::detail::dN ad alanı
# ABI'nin parçası): bu yüzden oneTBB burada sabitlenir ve USD ona karşı derlenir. Sürüm, OIDN'nin
# paketlediğiyle aynıdır (2023.1.0, libtbb 12.19); Embree 4.4'ün istediği 12.17'den yenidir.
# MaterialX yalnız çekirdek + dosya biçimi (Core, Format), statik ve PIC: usd_ms'in içine girer, böylece
# usdMtlx eklentisi .mtlx dosyalarını UsdShade'e çevirir (USD sahnesindeki @x.mtlx@ başvuruları ve tek
# başına .mtlx). Standart kütüphane (stdlib .mtlx tanımları) USD eklenti kaynaklarına kopyalanır.
# Sürüm, OpenUSD 26.11'in kendi build_usd.py'sinin sabitlediği sürümdür.
set -euo pipefail

USD_VERSION="v26.11.1"
MATERIALX_VERSION="v1.39.5"
OPENSUBDIV_VERSION="v3_6_1"
TBB_VERSION="2023.1.0"
TBB_SHA256_LINUX="349d0e8b08cae4a5ab2668d54ff4e90b0fa012a332de6fb156961ddc119cd617"

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORK="${PHOTON_DEPS_WORK:-$ROOT/build/deps}"
JOBS="${JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)}"
TBB_DEST="$ROOT/third_party/tbb"
USD_DEST="$ROOT/third_party/usd"
MTLX_DEST="$ROOT/third_party/materialx"
OSD_DEST="$ROOT/third_party/opensubdiv"   # statik, usd_ms'e gömülür; pxrConfig paketi arar
mkdir -p "$WORK"

if [[ "$(uname -s)" != "Linux" ]]; then
    echo "Bu betik Linux içindir; macOS'ta oneTBB'yi Homebrew'dan kurup TBB_DIR'i ona yönlendirin." >&2
fi

# 1. oneTBB (derlenmiş paket, CMake yapılandırma dosyalarıyla)
if [[ ! -f "$TBB_DEST/lib/cmake/tbb/TBBConfig.cmake" ]]; then
    tgz="$WORK/oneapi-tbb-$TBB_VERSION-lin.tgz"
    curl -fsSL -o "$tgz" "https://github.com/oneapi-src/oneTBB/releases/download/v$TBB_VERSION/oneapi-tbb-$TBB_VERSION-lin.tgz"
    echo "$TBB_SHA256_LINUX  $tgz" | sha256sum -c -
    rm -rf "$WORK/tbb-x" && mkdir -p "$WORK/tbb-x"
    tar -xzf "$tgz" -C "$WORK/tbb-x"
    rm -rf "$TBB_DEST"
    mv "$WORK/tbb-x/oneapi-tbb-$TBB_VERSION" "$TBB_DEST"
    echo "oneTBB $TBB_VERSION -> $TBB_DEST"
else
    echo "oneTBB zaten var: $TBB_DEST"
fi

# 2. MaterialX (sabit etiket): Core + Format, statik, PIC; üreteçler, görüntüleyici, Python kapalı.
if [[ ! -f "$MTLX_DEST/lib/cmake/MaterialX/MaterialXConfig.cmake" || ! -d "$MTLX_DEST/libraries/stdlib" ]]; then
    if [[ ! -d "$WORK/mtlx-src/.git" ]]; then
        git clone --depth 1 --branch "$MATERIALX_VERSION" https://github.com/AcademySoftwareFoundation/MaterialX.git "$WORK/mtlx-src"
    fi
    cmake -S "$WORK/mtlx-src" -B "$WORK/mtlx-build" -G Ninja \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_INSTALL_PREFIX="$MTLX_DEST" \
        -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
        -DMATERIALX_BUILD_SHARED_LIBS=OFF \
        -DMATERIALX_BUILD_PYTHON=OFF \
        -DMATERIALX_BUILD_VIEWER=OFF \
        -DMATERIALX_BUILD_GRAPH_EDITOR=OFF \
        -DMATERIALX_BUILD_DOCS=OFF \
        -DMATERIALX_BUILD_TESTS=OFF \
        -DMATERIALX_BUILD_RENDER=OFF \
        -DMATERIALX_BUILD_GEN_GLSL=OFF \
        -DMATERIALX_BUILD_GEN_OSL=OFF \
        -DMATERIALX_BUILD_GEN_MDL=OFF \
        -DMATERIALX_BUILD_GEN_MSL=OFF \
        -DMATERIALX_BUILD_GEN_SLANG=OFF
    cmake --build "$WORK/mtlx-build" --target install -j "$JOBS"
    # Üreteçler kapalıyken MaterialX standart kütüphaneyi kurmaz; usdMtlx yalnız .mtlx tanımlarını okur.
    (cd "$WORK/mtlx-src/libraries" && find . -name '*.mtlx' -exec install -D -m 644 {} "$MTLX_DEST/libraries/{}" \;)
    # Kurulan MaterialXConfig.cmake Linux'ta render kapalıyken de X11/Xt arar; o kitaplıklar hiç kullanılmaz.
    sed -i 's/^\(\s*\)find_dependency(X11 REQUIRED COMPONENTS Xt)/\1# (Photon) X11 yalnız MaterialXRender için gerekir/' \
        "$MTLX_DEST/lib/cmake/MaterialX/MaterialXConfig.cmake"
    cp "$WORK/mtlx-src/LICENSE" "$MTLX_DEST/LICENSE"
    echo "MaterialX $MATERIALX_VERSION -> $MTLX_DEST"
else
    echo "MaterialX zaten var: $MTLX_DEST"
fi

# 3. OpenSubdiv (sabit etiket; USD 26.11'in build_usd.py'siyle aynı): yalnız CPU çekirdeği (osdCPU),
#    statik + PIC; OpenGL, CUDA, OpenCL, TBB, OpenMP ve örnekler kapalı.
if [[ ! -f "$OSD_DEST/lib/cmake/OpenSubdiv/OpenSubdivConfig.cmake" ]]; then
    if [[ ! -d "$WORK/osd-src/.git" ]]; then
        git clone --depth 1 --branch "$OPENSUBDIV_VERSION" https://github.com/PixarAnimationStudios/OpenSubdiv.git "$WORK/osd-src"
    fi
    cmake -S "$WORK/osd-src" -B "$WORK/osd-build" -G Ninja \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_INSTALL_PREFIX="$OSD_DEST" \
        -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
        -DBUILD_SHARED_LIBS=OFF \
        -DNO_EXAMPLES=ON -DNO_TUTORIALS=ON -DNO_REGRESSION=ON -DNO_DOC=ON -DNO_TESTS=ON \
        -DNO_OMP=ON -DNO_TBB=ON -DNO_CUDA=ON -DNO_OPENCL=ON -DNO_CLEW=ON -DNO_DX=ON -DNO_METAL=ON \
        -DNO_OPENGL=ON -DNO_GLEW=ON -DNO_GLFW=ON -DNO_PTEX=ON
    cmake --build "$WORK/osd-build" --target install -j "$JOBS"
    cp "$WORK/osd-src/LICENSE.txt" "$OSD_DEST/LICENSE.txt"
    echo "OpenSubdiv $OPENSUBDIV_VERSION -> $OSD_DEST"
else
    echo "OpenSubdiv zaten var: $OSD_DEST"
fi

# 4. OpenUSD kaynağı (sabit etiket)
if [[ ! -d "$WORK/usd-src/.git" ]]; then
    git clone --depth 1 --branch "$USD_VERSION" https://github.com/PixarAnimationStudios/OpenUSD.git "$WORK/usd-src"
fi

# 5. Yapılandır, derle, kur
cmake -S "$WORK/usd-src" -B "$WORK/usd-build" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$USD_DEST" \
    -DTBB_DIR="$TBB_DEST/lib/cmake/tbb" \
    -DMaterialX_DIR="$MTLX_DEST/lib/cmake/MaterialX" \
    -DOpenSubdiv_DIR="$OSD_DEST/lib/cmake/OpenSubdiv" \
    -DBUILD_SHARED_LIBS=ON \
    -DPXR_BUILD_MONOLITHIC=ON \
    -DPXR_ENABLE_PYTHON_SUPPORT=OFF \
    -DPXR_BUILD_IMAGING=ON \
    -DPXR_BUILD_USD_IMAGING=ON \
    -DPXR_BUILD_USDVIEW=OFF \
    -DPXR_BUILD_USD_TOOLS=OFF \
    -DPXR_BUILD_USD_VALIDATION=OFF \
    -DPXR_BUILD_EXEC=OFF \
    -DPXR_BUILD_TESTS=OFF \
    -DPXR_BUILD_EXAMPLES=OFF \
    -DPXR_BUILD_TUTORIALS=OFF \
    -DPXR_BUILD_DOCUMENTATION=OFF \
    -DPXR_BUILD_HTML_DOCUMENTATION=OFF \
    -DPXR_ENABLE_GL_SUPPORT=OFF \
    -DPXR_ENABLE_MATERIALX_SUPPORT=ON \
    -DPXR_ENABLE_OPENVDB_SUPPORT=OFF \
    -DPXR_ENABLE_PTEX_SUPPORT=OFF \
    -DPXR_ENABLE_OSL_SUPPORT=OFF \
    -DPXR_BUILD_ALEMBIC_PLUGIN=OFF \
    -DPXR_BUILD_DRACO_PLUGIN=OFF
cmake --build "$WORK/usd-build" --target install -j "$JOBS"
cp "$WORK/usd-src/LICENSE.txt" "$USD_DEST/LICENSE.txt"
cp "$OSD_DEST/LICENSE.txt" "$USD_DEST/LICENSE-opensubdiv.txt"
echo "OpenUSD $USD_VERSION -> $USD_DEST"
echo "Yeniden yapılandırın: cmake --preset <ön ayar>  (OpenUSD: found ... satırı görünmeli)"
