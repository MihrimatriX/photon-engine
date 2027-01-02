cmake_minimum_required(VERSION 3.20)
project(PhotonEngine VERSION 0.6.0 LANGUAGES CXX)

# ──────────────────────────────────────────────
# C++ Standard
# ──────────────────────────────────────────────
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ──────────────────────────────────────────────
# Export compile commands for IDE/tool support
# ──────────────────────────────────────────────
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# ──────────────────────────────────────────────
# Build Options
# ──────────────────────────────────────────────
option(PHOTON_BUILD_TESTS  "Build unit tests"                    ON)
option(PHOTON_BUILD_CLI    "Build photon_render command-line renderer" ON)
option(PHOTON_ENABLE_SIMD  "Enable AVX2/FMA SIMD instructions"  ON)
option(PHOTON_ENABLE_ASAN "AddressSanitizer on photon_* targets" OFF)
option(PHOTON_WARNINGS_AS_ERRORS "Treat warnings in photon_* targets as errors" ON)
# Hydra render delegesi (hdPhoton): USD görüntüleme modülleriyle derlenmiş OpenUSD bulunursa
# usdview, Houdini Solaris gibi Hydra uygulamalarına "Photon" renderer'ı olarak yüklenir.
# Eklenti paylaşımlı kitaplıktır: motorun statik kitaplıkları Linux'ta PIC derlenir.
option(PHOTON_ENABLE_HYDRA "Build the hdPhoton Hydra render delegate when OpenUSD has imaging" ON)
if(PHOTON_ENABLE_HYDRA AND NOT WIN32)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
endif()
# OIDN (Intel Open Image Denoise, Apache-2.0). Not a vcpkg port: the official
# prebuilt package goes into third_party/oidn (scripts/fetch_deps.ps1).
# ON = use it when found; OFF = never link it.
option(PHOTON_ENABLE_OIDN "Use Intel Open Image Denoise when found" ON)
set(PHOTON_OIDN_FOUND FALSE)
set(PHOTON_OIDN_DLL_DIR "")
if(PHOTON_ENABLE_OIDN)
    list(APPEND CMAKE_PREFIX_PATH "${CMAKE_SOURCE_DIR}/third_party/oidn")
    find_package(OpenImageDenoise CONFIG QUIET)
    if(OpenImageDenoise_FOUND)
        set(PHOTON_OIDN_FOUND TRUE)
        if(EXISTS "${CMAKE_SOURCE_DIR}/third_party/oidn/bin")
            set(PHOTON_OIDN_DLL_DIR "${CMAKE_SOURCE_DIR}/third_party/oidn/bin")
        endif()
        message(STATUS "OIDN: found ${OpenImageDenoise_VERSION} — denoise enabled")
    else()
        message(STATUS "OIDN: not found — run scripts/fetch_deps.ps1 (soft blur fallback only)")
    endif()
endif()

# Intel Embree 4 (Apache-2.0): resmi derlenmiş paket third_party/embree'de
# (scripts/fetch_deps.ps1). Bulunursa üretim ışın kesişimi onunla yapılır.
option(PHOTON_ENABLE_EMBREE "Use Intel Embree when found" ON)
set(PHOTON_EMBREE_DLL_DIR "")
if(PHOTON_ENABLE_EMBREE)
    list(APPEND CMAKE_PREFIX_PATH "${CMAKE_SOURCE_DIR}/third_party/embree")
    find_package(embree 4 CONFIG QUIET)
    if(embree_FOUND AND EXISTS "${CMAKE_SOURCE_DIR}/third_party/embree/bin")
        set(PHOTON_EMBREE_DLL_DIR "${CMAKE_SOURCE_DIR}/third_party/embree/bin")
    endif()
endif()

# Çalışma zamanı DLL'lerini exe'nin yanına kopyalar (Windows'ta rpath yok).
# Önce Embree, sonra OIDN: ikisi de tbb12.dll ister, OIDN'ninki daha yeni (2023.1)
# ve oneTBB ikili arayüzü geriye uyumlu olduğu için onunki kalır.
function(photon_copy_oidn_dlls target)
    if(PHOTON_EMBREE_DLL_DIR)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory "${PHOTON_EMBREE_DLL_DIR}" $<TARGET_FILE_DIR:${target}>
            COMMENT "Copying Embree DLLs for ${target}")
    endif()
    if(PHOTON_OIDN_DLL_DIR)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory "${PHOTON_OIDN_DLL_DIR}" $<TARGET_FILE_DIR:${target}>
            COMMENT "Copying OIDN DLLs for ${target}")
    endif()
endfunction()

# ──────────────────────────────────────────────
# Compiler Warnings & Flags
# ──────────────────────────────────────────────
# Process-wide definitions only. Warnings and float-model flags live on
# photon_build_flags so third-party code keeps its own settings.
if(MSVC)
    # /bigobj: googletest ve nlohmann/json yoğun test dosyaları COFF bölüm sınırını (65k) aşar.
    add_compile_options(/MP /bigobj)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX)
    # Testler derlenirken nesnelere hata ayıklama bilgisi gömülür (/Z7, kod üretimi değişmez): CI'da
    # bir test çökerse photon_tests yığını işlev adı ve satırla basar (tests/test_crash_report.cpp).
    # Yalnız /DEBUG ile bağlanan photon_tests bu bilgiyi kullanır; paketlenen exe'ler etkilenmez.
    if(PHOTON_BUILD_TESTS)
        add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:/Z7>)
    endif()
endif()

# Linked PRIVATE by every photon_* target.
add_library(photon_build_flags INTERFACE)
if(MSVC)
    target_compile_options(photon_build_flags INTERFACE /W4 /utf-8 /fp:fast)
    if(PHOTON_WARNINGS_AS_ERRORS)
        target_compile_options(photon_build_flags INTERFACE /WX)
    endif()
else()
    # Fast math, but keep NaN/Inf semantics: the sample path must be able to
    # reject non-finite radiance (see core/math/float_bits.h).
    target_compile_options(photon_build_flags INTERFACE
        -Wall -Wextra -Wpedantic -ffast-math -fno-finite-math-only)
    # MSVC /W4 flags a local that hides another local or a parameter (C4456/C4457) and /WX
    # makes it fatal; GCC's -Wshadow=local is the same check, so Linux builds catch it too.
    target_compile_options(photon_build_flags INTERFACE $<$<CXX_COMPILER_ID:GNU>:-Wshadow=local>)
    if(PHOTON_WARNINGS_AS_ERRORS)
        target_compile_options(photon_build_flags INTERFACE -Werror)
    endif()
endif()

# ──────────────────────────────────────────────
# SIMD Configuration
# ──────────────────────────────────────────────
if(PHOTON_ENABLE_SIMD)
    if(MSVC)
        add_compile_options(/arch:AVX2)
    else()
        add_compile_options(-mavx2 -mfma)
    endif()
endif()

# ──────────────────────────────────────────────
# FetchContent – External Dependencies
# ──────────────────────────────────────────────
include(FetchContent)

# stb – single-file image I/O headers
# Pinned 2026-10-01 from branch master.
# SOURCE_SUBDIR points at a folder with no CMakeLists.txt: the headers are
# fetched but the projects' own library/sample targets are never configured.
FetchContent_Declare(
    stb
    GIT_REPOSITORY https://github.com/nothings/stb.git
    GIT_TAG        2c980bb59875b0d32144a71867fbdebb2f77cd20
    SOURCE_SUBDIR  photon-headers-only
)

# tinyobjloader – Wavefront OBJ loader
FetchContent_Declare(
    tinyobjloader
    GIT_REPOSITORY https://github.com/tinyobjloader/tinyobjloader.git
    GIT_TAG        v2.0.0rc13
    SOURCE_SUBDIR  photon-headers-only
)

# tinyexr – EXR image loader/writer
FetchContent_Declare(
    tinyexr
    GIT_REPOSITORY https://github.com/syoyo/tinyexr.git
    GIT_TAG        v1.0.8
    SOURCE_SUBDIR  photon-headers-only
)

FetchContent_MakeAvailable(stb tinyobjloader tinyexr)

# cgltf – single-header glTF 2.0 loader (1.15: KHR_materials_anisotropy / dispersion /
# diffuse_transmission, EXT_texture_webp ayrıştırma)
FetchContent_Declare(
    cgltf
    GIT_REPOSITORY https://github.com/jkuhlmann/cgltf.git
    GIT_TAG        v1.15
    SOURCE_SUBDIR  photon-headers-only
)
FetchContent_MakeAvailable(cgltf)

# meshoptimizer (MIT) – yalnız çözücüler: EXT_meshopt_compression (gltfpack, glTF-Transform).
# Kütüphanenin kendi CMake'i yerine üç kaynak dosyası derlenir.
FetchContent_Declare(
    meshoptimizer
    GIT_REPOSITORY https://github.com/zeux/meshoptimizer.git
    GIT_TAG        v1.3
    SOURCE_SUBDIR  photon-headers-only
)
FetchContent_MakeAvailable(meshoptimizer)
add_library(photon_meshopt STATIC
    "${meshoptimizer_SOURCE_DIR}/src/vertexcodec.cpp"
    "${meshoptimizer_SOURCE_DIR}/src/indexcodec.cpp"
    "${meshoptimizer_SOURCE_DIR}/src/vertexfilter.cpp")
target_include_directories(photon_meshopt SYSTEM PUBLIC "${meshoptimizer_SOURCE_DIR}/src")
set_target_properties(photon_meshopt PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Draco (Google, Apache-2.0): KHR_draco_mesh_compression ile sıkıştırılmış glTF geometrisi.
# Önce kurulu paket (vcpkg "draco"), yoksa sabit sürüm kaynaktan statik derlenir: yalnız glTF bit
# akışının özellikleri (DRACO_GLTF_BITSTREAM), araçlar, testler ve kurulum kapalı.
option(PHOTON_ENABLE_DRACO "Draco-compressed glTF (KHR_draco_mesh_compression)" ON)
set(PHOTON_DRACO_FOUND FALSE)
if(PHOTON_ENABLE_DRACO)
    find_package(draco CONFIG QUIET)
    if(draco_FOUND AND TARGET draco::draco)
        set(PHOTON_DRACO_FOUND TRUE)
        message(STATUS "Draco: found ${draco_VERSION}")
    else()
        set(DRACO_GLTF_BITSTREAM ON CACHE BOOL "" FORCE)
        set(DRACO_BUILD_EXECUTABLES OFF CACHE BOOL "" FORCE)
        set(DRACO_TESTS OFF CACHE BOOL "" FORCE)
        set(DRACO_INSTALL OFF CACHE BOOL "" FORCE)
        set(DRACO_JS_GLUE OFF CACHE BOOL "" FORCE)
        # Draco BUILD_SHARED_LIBS açıkken ayrıca paylaşılan kitaplık kurar; motor statik bağlar.
        # PIC: diğer gömülü kitaplıklar gibi (ileride paylaşılan eklentiye de bağlanabilsin).
        set(_photon_shared_libs "${BUILD_SHARED_LIBS}")
        set(_photon_pic "${CMAKE_POSITION_INDEPENDENT_CODE}")
        set(BUILD_SHARED_LIBS OFF)
        set(CMAKE_POSITION_INDEPENDENT_CODE ON)
        FetchContent_Declare(draco
            GIT_REPOSITORY https://github.com/google/draco.git
            GIT_TAG        1.5.9
            GIT_SHALLOW    TRUE
            SYSTEM)
        FetchContent_MakeAvailable(draco)
        set(BUILD_SHARED_LIBS "${_photon_shared_libs}")
        set(CMAKE_POSITION_INDEPENDENT_CODE "${_photon_pic}")
        if(TARGET draco::draco)
            set(PHOTON_DRACO_FOUND TRUE)
            message(STATUS "Draco: building 1.5.9 (glTF bitstream only)")
        endif()
    endif()
endif()

# libwebp (Google, BSD-3): WebP dokular (EXT_texture_webp, glTF-Transform/gltfpack çıktıları, web
# dokuları). Yalnız çözücü kitaplık (webpdecoder) bağlanır; araçlar ve kodlayıcı derlenmez.
option(PHOTON_ENABLE_WEBP "WebP texture decoding (libwebp)" ON)
set(PHOTON_WEBP_FOUND FALSE)
if(PHOTON_ENABLE_WEBP)
    foreach(_webp_opt ANIM_UTILS CWEBP DWEBP GIF2WEBP IMG2WEBP VWEBP WEBPINFO LIBWEBPMUX WEBPMUX EXTRAS)
        set(WEBP_BUILD_${_webp_opt} OFF CACHE BOOL "" FORCE)
    endforeach()
    set(_photon_shared_libs "${BUILD_SHARED_LIBS}")
    set(_photon_pic "${CMAKE_POSITION_INDEPENDENT_CODE}")
    set(BUILD_SHARED_LIBS OFF)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    FetchContent_Declare(libwebp
        GIT_REPOSITORY https://github.com/webmproject/libwebp.git
        GIT_TAG        v1.6.0
        GIT_SHALLOW    TRUE
        SYSTEM)
    FetchContent_MakeAvailable(libwebp)
    set(BUILD_SHARED_LIBS "${_photon_shared_libs}")
    set(CMAKE_POSITION_INDEPENDENT_CODE "${_photon_pic}")
    if(TARGET webpdecoder)
        # Kodlayıcı, sharpyuv ve demux hedefleri yine tanımlanır; varsayılan derlemeye girmesinler.
        set_property(DIRECTORY "${libwebp_SOURCE_DIR}" PROPERTY EXCLUDE_FROM_ALL ON)
        # libwebp 1.6.0 + MSVC: CMake derlemesi HAVE_CONFIG_H tanımlar ve cpu.h o durumda WEBP_MSC_*
        # makrolarını vermez. MSVC __SSE2__/__SSE4_1__ tanımlamadığından SSE2/SSE4.1 çekirdekleri boş
        # taslak kalır, /arch:AVX2'nin __AVX2__'si ise AVX2 çekirdeklerini açar. AVX2 çekirdekleri satır
        # sonundaki (8'den az) pikselleri SSE2 başlatmasının doldurduğu işaretçilerle işler: NULL çağrı,
        # her WebP çözümünde erişim ihlali. Upstream dc2a7e4 (2026-11-12) korumayı kaldırdı; o düzeltmeyi
        # içeren sürüme geçilene dek makrolar burada verilir (SSE4.1/AVX2 yine çalışma anında denetlenir).
        if(MSVC)
            foreach(_webp_obj webpdecode webpdspdecode webputilsdecode)
                if(TARGET ${_webp_obj})
                    target_compile_definitions(${_webp_obj} PRIVATE WEBP_MSC_SSE2 WEBP_MSC_SSE41 WEBP_MSC_AVX2)
                endif()
            endforeach()
        endif()
        set(PHOTON_WEBP_FOUND TRUE)
        message(STATUS "WebP: building libwebp 1.6.0 (decoder only)")
    endif()
endif()

# ufbx – FBX (ikili/ASCII) yükleyici, MIT ya da kamu malı (tek .c + .h). Deponun tamamı
# (~78 MB test verisi) yerine yalnız iki dosya, sabit sürüm ve SHA-256 ile indirilir.
set(PHOTON_UFBX_VERSION v0.23.1)
set(PHOTON_UFBX_DIR "${CMAKE_BINARY_DIR}/_deps/ufbx-${PHOTON_UFBX_VERSION}")
foreach(entry
        "ufbx.h|f787be529af577efc04f3e3e735844a08556718dbb613d1211c2b313d72895dc"
        "ufbx.c|4a956c26a708e40d82ecb0aeaee54da709d5ba7c144c9642174970059bda7e1d"
        "LICENSE|0dd48ebadf52273c736256325c8f078c03c8bb4facee22a4122de0ad3f615391")
    string(REPLACE "|" ";" parts "${entry}")
    list(GET parts 0 fname)
    list(GET parts 1 fhash)
    file(DOWNLOAD "https://raw.githubusercontent.com/ufbx/ufbx/${PHOTON_UFBX_VERSION}/${fname}"
         "${PHOTON_UFBX_DIR}/${fname}" EXPECTED_HASH SHA256=${fhash} TLS_VERIFY ON)
endforeach()
enable_language(C)
add_library(photon_ufbx STATIC "${PHOTON_UFBX_DIR}/ufbx.c")
target_include_directories(photon_ufbx SYSTEM PUBLIC "${PHOTON_UFBX_DIR}")
set_target_properties(photon_ufbx PROPERTIES C_STANDARD 99 POSITION_INDEPENDENT_CODE ON)
# UFBX_UBSAN: DEFLATE açıcıdaki 64 bitten büyük kaydırmalar "& 63" ile maskelenir. Olmadan ufbx
# x64'te donanımın maskelemesine güvenir (C'de tanımsız davranış); UBSan derlemesinde açma bozuluyordu
# ("Bad DEFLATE data"). Maliyeti iç döngüde bir AND.
target_compile_definitions(photon_ufbx PRIVATE UFBX_UBSAN)

# Alembic (.abc, BSD-3) + Imath (BSD-3): Maya/Houdini/Blender/C4D önbellek (cache) biçimi.
# Önce kurulu paket (vcpkg "alembic", sistem), yoksa sabit sürümlerden derlenir (Ogawa arka
# ucu; HDF5 yok). Alembic 1.8.12'nin kendi CMake'i ≥ 3.29 ister; daha eskide kapalı kalır.
option(PHOTON_ENABLE_ALEMBIC "Alembic (.abc) import" ON)
set(PHOTON_ALEMBIC_FOUND FALSE)
if(PHOTON_ENABLE_ALEMBIC)
    find_package(Alembic CONFIG QUIET)
    if(Alembic_FOUND)
        set(PHOTON_ALEMBIC_FOUND TRUE)
        message(STATUS "Alembic: found ${Alembic_VERSION}")
    elseif(CMAKE_VERSION VERSION_LESS 3.29)
        message(STATUS "Alembic: off — bundled build needs CMake >= 3.29 (or install vcpkg 'alembic')")
    else()
        set(BUILD_SHARED_LIBS OFF)
        # IMATH_INSTALL açık kalır: Alembic'in install(EXPORT) kuralı Imath'ı bir dışa aktarım
        # kümesinde görmek ister (yalnız yapılandırma kuralı; bizim derlememiz kurulum yapmaz).
        set(IMATH_INSTALL_PKG_CONFIG OFF CACHE BOOL "" FORCE)
        set(PYTHON OFF CACHE BOOL "" FORCE)
        FetchContent_Declare(Imath
            GIT_REPOSITORY https://github.com/AcademySoftwareFoundation/Imath.git
            GIT_TAG        v3.2.3
            GIT_SHALLOW    TRUE
            SYSTEM)
        FetchContent_MakeAvailable(Imath)
        # Alembic <Imath/half.h> biçiminde içerir; Imath'ın derleme ağacı yalnız src/Imath'ı
        # verir (kurulumda include/Imath olur). Üst klasör de eklenir.
        target_include_directories(Imath SYSTEM INTERFACE "$<BUILD_INTERFACE:${imath_SOURCE_DIR}/src>")
        set(USE_TESTS OFF CACHE BOOL "" FORCE)
        set(USE_BINARIES OFF CACHE BOOL "" FORCE)
        set(USE_HDF5 OFF CACHE BOOL "" FORCE)
        set(USE_PYALEMBIC OFF CACHE BOOL "" FORCE)
        set(ALEMBIC_SHARED_LIBS OFF CACHE BOOL "" FORCE)
        set(ALEMBIC_DEBUG_WARNINGS_AS_ERRORS OFF CACHE BOOL "" FORCE)
        FetchContent_Declare(alembic
            GIT_REPOSITORY https://github.com/alembic/alembic.git
            GIT_TAG        1.8.12
            GIT_SHALLOW    TRUE
            SYSTEM)
        FetchContent_MakeAvailable(alembic)
        if(TARGET Alembic::Alembic OR TARGET Alembic)
            set(PHOTON_ALEMBIC_FOUND TRUE)
            message(STATUS "Alembic: building 1.8.12 (Imath 3.2.3)")
        endif()
    endif()
endif()

# OpenUSD (Pixar, TOST-1.0: Apache-2.0'nin marka maddesi değiştirilmiş hali): .usd/.usda/.usdc/
# .usdz içe aktarma. Hazır derlenmiş C++ paketi olmadığı için kaynaktan bir kez derlenir
# (scripts/build_usd.ps1 ya da build_usd.sh → third_party/usd; Python'suz, görüntüleme kapalı, tek
# paylaşılan kitaplık usd_ms). oneTBB (Apache-2.0, OIDN'ninkiyle aynı 2023.1) third_party/tbb'de.
option(PHOTON_ENABLE_USD "OpenUSD (.usd, .usda, .usdc, .usdz) import when found" ON)
set(PHOTON_USD_FOUND FALSE)
set(PHOTON_MATERIALX_FOUND FALSE)
set(PHOTON_USD_DIR "")
if(PHOTON_ENABLE_USD)
    list(APPEND CMAKE_PREFIX_PATH "${CMAKE_SOURCE_DIR}/third_party/tbb" "${CMAKE_SOURCE_DIR}/third_party/usd")
    # USD MaterialX desteğiyle derlendiyse pxrConfig MaterialX'i arar; klasör taşınmış olabilir.
    if(NOT DEFINED MaterialX_DIR AND EXISTS "${CMAKE_SOURCE_DIR}/third_party/materialx/lib/cmake/MaterialX")
        set(MaterialX_DIR "${CMAKE_SOURCE_DIR}/third_party/materialx/lib/cmake/MaterialX")
    endif()
    # Görüntüleme modülleriyle (Hydra) derlenmiş USD'nin pxrConfig'i OpenSubdiv paketini arar; kitaplık
    # usd_ms'in içine statik girdiği için yalnız yapılandırma dosyaları gerekir.
    if(NOT OpenSubdiv_DIR AND EXISTS "${CMAKE_SOURCE_DIR}/third_party/opensubdiv/lib/cmake/OpenSubdiv")
        set(OpenSubdiv_DIR "${CMAKE_SOURCE_DIR}/third_party/opensubdiv/lib/cmake/OpenSubdiv")
    endif()
    find_package(pxr CONFIG QUIET)
    if(pxr_FOUND AND TARGET usd_m)
        set(PHOTON_USD_FOUND TRUE)
        set(PHOTON_USD_DIR "${PXR_CMAKE_DIR}")
        message(STATUS "OpenUSD: found 0.${PXR_MINOR_VERSION}.${PXR_PATCH_VERSION} (${PHOTON_USD_DIR})")
        # MaterialX (Apache-2.0): .mtlx dosyaları ve düğüm grafikleri. USD'nin usdMtlx eklentisi
        # .mtlx'i UsdShade'e çevirir; standart kütüphanenin alt grafikleri (place2d, colorcorrect, ...)
        # io/mtlx_library.cpp'de MaterialXCore/Format ile okunur. Kütüphane statik ve USD'nin
        # kendi kopyası usd_ms'in dışına sembol vermez, çakışma olmaz.
        if(TARGET MaterialXCore AND TARGET MaterialXFormat)
            set(PHOTON_MATERIALX_FOUND TRUE)
            message(STATUS "MaterialX: found ${MaterialX_VERSION} (${MaterialX_DIR})")
        else()
            message(STATUS "MaterialX: not found — USD built without MaterialX (node graphs fall back to defaults)")
        endif()
    else()
        message(STATUS "OpenUSD: not found — run scripts/build_usd.ps1 / build_usd.sh (USD import off)")
    endif()
endif()

# MaterialX (Apache-2.0), OpenUSD olmadan: .mtlx malzemeleri doğrudan okunur (io/mtlx_loader). Yalnız Core ve
# Format derlenir (belge modeli + XML; pugixml MIT, kaynağın içinde); üreteçler, görüntüleyici ve Python yok.
# USD'li derlemede aynı sürüm third_party/materialx'ten gelir (yukarıda).
option(PHOTON_ENABLE_MATERIALX "MaterialX (.mtlx) material import" ON)
set(PHOTON_MTLX_LIBRARIES_DIR "${CMAKE_SOURCE_DIR}/third_party/materialx/libraries")
if(PHOTON_ENABLE_MATERIALX AND NOT PHOTON_MATERIALX_FOUND)
    set(MATERIALX_MAJOR_VERSION 1)
    set(MATERIALX_MINOR_VERSION 39)
    set(MATERIALX_BUILD_VERSION 5)
    set(MATERIALX_NAMESPACE "MaterialX_v${MATERIALX_MAJOR_VERSION}_${MATERIALX_MINOR_VERSION}_${MATERIALX_BUILD_VERSION}")
    FetchContent_Declare(
        materialx
        GIT_REPOSITORY https://github.com/AcademySoftwareFoundation/MaterialX.git
        GIT_TAG        v${MATERIALX_MAJOR_VERSION}.${MATERIALX_MINOR_VERSION}.${MATERIALX_BUILD_VERSION}
        GIT_SHALLOW    TRUE
        GIT_SUBMODULES ""
        SOURCE_SUBDIR  photon-headers-only
    )
    FetchContent_MakeAvailable(materialx)
    file(GLOB _mtlx_sources CONFIGURE_DEPENDS
        "${materialx_SOURCE_DIR}/source/MaterialXCore/*.cpp"
        "${materialx_SOURCE_DIR}/source/MaterialXFormat/*.cpp")
    configure_file("${materialx_SOURCE_DIR}/source/MaterialXCore/Generated.h.in"
                   "${CMAKE_BINARY_DIR}/materialx/MaterialXCore/Generated.h")
    add_library(photon_materialx STATIC ${_mtlx_sources}
        "${materialx_SOURCE_DIR}/source/MaterialXFormat/External/PugiXML/pugixml.cpp")
    target_include_directories(photon_materialx SYSTEM PUBLIC
        "${materialx_SOURCE_DIR}/source" "${CMAKE_BINARY_DIR}/materialx")
    target_link_libraries(photon_materialx PRIVATE ${CMAKE_DL_LIBS})
    set_target_properties(photon_materialx PROPERTIES POSITION_INDEPENDENT_CODE ON)
    set(PHOTON_MTLX_LIBRARIES_DIR "${materialx_SOURCE_DIR}/libraries")
    set(PHOTON_MATERIALX_FOUND TRUE)
    message(STATUS "MaterialX: building ${MATERIALX_MAJOR_VERSION}.${MATERIALX_MINOR_VERSION}.${MATERIALX_BUILD_VERSION} (Core + Format)")
endif()

# MaterialX standart kütüphanesi exe'nin yanına (materialx/libraries). Yalnız tanımlar ve düğüm grafikleri;
# gen* klasörleri gölgelendirici üreteçlerinindir, motor okumaz.
if(PHOTON_MATERIALX_FOUND AND EXISTS "${PHOTON_MTLX_LIBRARIES_DIR}")
    file(COPY "${PHOTON_MTLX_LIBRARIES_DIR}" DESTINATION "${CMAKE_BINARY_DIR}/materialx"
         FILES_MATCHING PATTERN "*.mtlx" PATTERN "gen*" EXCLUDE)
endif()
function(photon_copy_mtlx_libraries target)
    if(EXISTS "${CMAKE_BINARY_DIR}/materialx/libraries")
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_BINARY_DIR}/materialx/libraries" $<TARGET_FILE_DIR:${target}>/materialx/libraries
            COMMENT "Copying MaterialX standard library for ${target}")
    endif()
endfunction()

# Hydra: USD görüntüleme (hd, hdsi, usdImaging) ile derlenmişse. scripts/build_usd.* bunları açar.
set(PHOTON_HYDRA_FOUND FALSE)
if(PHOTON_ENABLE_HYDRA AND PHOTON_USD_FOUND)
    if(EXISTS "${PHOTON_USD_DIR}/include/pxr/imaging/hd/renderDelegate.h" AND
       EXISTS "${PHOTON_USD_DIR}/include/pxr/usdImaging/usdImaging/sceneIndex.h")
        set(PHOTON_HYDRA_FOUND TRUE)
        message(STATUS "Hydra: found (hdPhoton render delegate will be built)")
    else()
        message(STATUS "Hydra: not found — OpenUSD built without imaging; rerun scripts/build_usd.ps1 / build_usd.sh")
    endif()
endif()

# USD çalışma zamanı: usd_ms + eklenti tanımları (plugInfo.json) exe'nin yanına. USD eklentilerini
# kitaplığın bulunduğu klasöre göre "usd/" ve "plugin/usd/" altında arar (bkz. usd_loader.cpp).
function(photon_copy_usd_runtime target)
    if(NOT PHOTON_USD_FOUND)
        return()
    endif()
    if(WIN32)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${PHOTON_USD_DIR}/lib/usd_ms.dll" $<TARGET_FILE_DIR:${target}>
            COMMAND ${CMAKE_COMMAND} -E copy_directory "${PHOTON_USD_DIR}/lib/usd" $<TARGET_FILE_DIR:${target}>/usd
            COMMAND ${CMAKE_COMMAND} -E copy_directory "${PHOTON_USD_DIR}/plugin/usd" $<TARGET_FILE_DIR:${target}>/plugin/usd
            COMMENT "Copying OpenUSD runtime for ${target}")
        # oneTBB (OIDN'nin tbb12.dll'iyle aynı sürüm; Embree tbbmalloc.dll'i zaten getirir).
        set(_tbb_redist "${CMAKE_SOURCE_DIR}/third_party/tbb/redist/intel64/vc14")
        if(EXISTS "${_tbb_redist}/tbb12.dll")
            add_custom_command(TARGET ${target} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_tbb_redist}/tbb12.dll" $<TARGET_FILE_DIR:${target}>
                COMMENT "Copying oneTBB for ${target}")
        endif()
    endif()
endfunction()

# OpenColorIO (ASWF, BSD-3): renk yönetimi. ACES 2.0 görünüm dönüşümü (yerleşik ACES 2.1 yapılandırması
# kitaplığın içinde), stüdyo yapılandırmalarından ekran/görünüm/look ve doku renk uzayları
# (acescg, Display P3, AdobeRGB, ...). Paylaşılan kitaplık; kendi bağımlılıkları (yaml-cpp, expat,
# pystring, Imath, minizip-ng, zlib) içine gömülü. scripts/build_ocio.ps1 / build_ocio.sh → third_party/ocio.
option(PHOTON_ENABLE_OCIO "OpenColorIO color management (ACES 2) when found" ON)
set(PHOTON_OCIO_FOUND FALSE)
if(PHOTON_ENABLE_OCIO)
    if(NOT DEFINED OpenColorIO_DIR AND EXISTS "${CMAKE_SOURCE_DIR}/third_party/ocio/lib/cmake/OpenColorIO")
        set(OpenColorIO_DIR "${CMAKE_SOURCE_DIR}/third_party/ocio/lib/cmake/OpenColorIO")
    endif()
    find_package(OpenColorIO 2.6 CONFIG QUIET)
    if(OpenColorIO_FOUND AND TARGET OpenColorIO::OpenColorIO)
        set(PHOTON_OCIO_FOUND TRUE)
        message(STATUS "OpenColorIO: found ${OpenColorIO_VERSION} (${OpenColorIO_DIR})")
    else()
        message(STATUS "OpenColorIO: not found — run scripts/build_ocio.ps1 / build_ocio.sh (ACES 2 falls back to ACES 1 curve)")
    endif()
endif()

# OCIO çalışma zamanı (Windows: DLL exe'nin yanına; Linux'ta rpath yeter).
function(photon_copy_ocio_runtime target)
    if(PHOTON_OCIO_FOUND AND WIN32)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:OpenColorIO::OpenColorIO> $<TARGET_FILE_DIR:${target}>
            COMMENT "Copying OpenColorIO runtime for ${target}")
    endif()
endfunction()

# OpenVDB (ASWF, Apache-2.0) + NanoVDB: .vdb hacimleri (duman, bulut, ateş). OpenVDB yalnız dosyayı
# okur; ızgaralar NanoVDB'ye çevrilip render'da onunla örneklenir (GPU yolu aynı veriyi kullanacak).
# Paylaşılan kitaplık; zlib ve Zstd içine gömülü, oneTBB USD ile ortak (third_party/tbb).
# scripts/build_openvdb.ps1 / build_openvdb.sh → third_party/openvdb. Bulunmazsa .vdb dosyaları
# bir uyarıyla atlanır; hacim izleme kodu (src/volumes) her durumda derlenir.
option(PHOTON_ENABLE_OPENVDB "OpenVDB volumes (.vdb) when found" ON)
set(PHOTON_OPENVDB_FOUND FALSE)
if(PHOTON_ENABLE_OPENVDB)
    if(NOT DEFINED OpenVDB_DIR AND EXISTS "${CMAKE_SOURCE_DIR}/third_party/openvdb/lib/cmake/OpenVDB")
        set(OpenVDB_DIR "${CMAKE_SOURCE_DIR}/third_party/openvdb/lib/cmake/OpenVDB")
    endif()
    if(NOT DEFINED TBB_DIR AND EXISTS "${CMAKE_SOURCE_DIR}/third_party/tbb/lib/cmake/tbb")
        set(TBB_DIR "${CMAKE_SOURCE_DIR}/third_party/tbb/lib/cmake/tbb")
    endif()
    find_package(OpenVDB 14 CONFIG QUIET COMPONENTS nanovdb)
    if(OpenVDB_FOUND AND TARGET OpenVDB::openvdb AND TARGET OpenVDB::nanovdb)
        set(PHOTON_OPENVDB_FOUND TRUE)
        # NanoVDB dil sürümünü __cplusplus ile seçer (GridBuilder.h: C++17+ → invoke_result, değilse
        # C++20'de kaldırılmış result_of). MSVC /Zc:__cplusplus olmadan 199711L bildirir, başlık
        # derlenmez. Bayrak yalnız başlık içi seçimleri değiştirir; openvdb.dll ABI'si etkilenmez.
        if(MSVC)
            set_property(TARGET OpenVDB::nanovdb APPEND PROPERTY INTERFACE_COMPILE_OPTIONS
                $<$<COMPILE_LANGUAGE:CXX>:/Zc:__cplusplus>)
        endif()
        message(STATUS "OpenVDB: found ${OpenVDB_VERSION} (${OpenVDB_DIR})")
    else()
        message(STATUS "OpenVDB: not found — run scripts/build_openvdb.ps1 / build_openvdb.sh (.vdb volumes off)")
    endif()
endif()

# OpenVDB çalışma zamanı (Windows: openvdb.dll ve oneTBB exe'nin yanına; Linux'ta rpath yeter).
function(photon_copy_openvdb_runtime target)
    if(PHOTON_OPENVDB_FOUND AND WIN32)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:OpenVDB::openvdb_shared> $<TARGET_FILE_DIR:${target}>
            COMMENT "Copying OpenVDB runtime for ${target}")
        set(_tbb_redist "${CMAKE_SOURCE_DIR}/third_party/tbb/redist/intel64/vc14")
        if(EXISTS "${_tbb_redist}/tbb12.dll")
            add_custom_command(TARGET ${target} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_tbb_redist}/tbb12.dll" $<TARGET_FILE_DIR:${target}>
                COMMENT "Copying oneTBB for ${target}")
        endif()
    endif()
endfunction()

# Open CASCADE Technology (LGPL-2.1 + OCCT istisnası): STEP (.stp/.step) ve IGES (.igs/.iges) CAD içe
# aktarma. LGPL olduğu için yalnız paylaşılan kitaplık olarak ve değiştirilmeden kullanılır (motor ona
# dinamik bağlanır; kullanıcı DLL'leri kendi derlemesiyle değiştirebilir). scripts/build_occt.ps1 /
# build_occt.sh → third_party/occt (yalnız TKDESTEP, TKDEIGES, TKXCAF, TKMesh ve bağımlılıkları).
# Bulunmazsa CAD dosyaları desteklenmez.
option(PHOTON_ENABLE_CAD "STEP/IGES CAD import via Open CASCADE when found" ON)
set(PHOTON_OCCT_FOUND FALSE)
if(PHOTON_ENABLE_CAD)
    if(NOT DEFINED OpenCASCADE_DIR AND EXISTS "${CMAKE_SOURCE_DIR}/third_party/occt/lib/cmake/opencascade")
        set(OpenCASCADE_DIR "${CMAKE_SOURCE_DIR}/third_party/occt/lib/cmake/opencascade")
    endif()
    find_package(OpenCASCADE CONFIG QUIET)
    if(OpenCASCADE_FOUND AND TARGET TKDESTEP AND TARGET TKDEIGES AND TARGET TKXCAF AND TARGET TKMesh)
        set(PHOTON_OCCT_FOUND TRUE)
        message(STATUS "Open CASCADE: found ${OpenCASCADE_MAJOR_VERSION}.${OpenCASCADE_MINOR_VERSION}.${OpenCASCADE_MAINTENANCE_VERSION} (${OpenCASCADE_DIR})")
    else()
        message(STATUS "Open CASCADE: not found — run scripts/build_occt.ps1 / build_occt.sh (STEP/IGES import off)")
    endif()
endif()

# openNURBS (McNeel, MIT benzeri izin; içindeki zlib: zlib lisansı, Linux'ta FreeType 2.6.3: FTL ve
# libuuid: BSD): Rhino .3dm içe aktarma. Sabit sürüm kaynaktan statik derlenir (~1 dk); yalnız bağlanan
# hedefler (OpenNURBS, zlib, Linux'ta freetype ve uuid) derlenir. NURBS yüzeylerini yeniden üçgenlemek
# için Open CASCADE de gerekir; o yoksa dosyadaki Rhino render meshleri kullanılır.
option(PHOTON_ENABLE_RHINO "Rhino .3dm import via openNURBS" ON)
set(PHOTON_OPENNURBS_FOUND FALSE)
if(PHOTON_ENABLE_RHINO)
    set(OPENNURBS_BUILD_STATIC ON CACHE BOOL "" FORCE)
    if(MSVC)
        # openNURBS'ün CMake'i MSVC'de Rhino SDK ağacındaki bir hata ayıklayıcı görselleştiricisini
        # (../rhino4/SDK/Visualizers/opennurbs.natvis) kaynak olarak ister; açık kaynak dağıtımda yok.
        # Kaynak klasörün yanına boş ama geçerli bir natvis yazılır.
        if(DEFINED FETCHCONTENT_SOURCE_DIR_OPENNURBS)
            get_filename_component(_on_parent "${FETCHCONTENT_SOURCE_DIR_OPENNURBS}" DIRECTORY)
        else()
            set(_on_parent "${FETCHCONTENT_BASE_DIR}")
        endif()
        set(_on_natvis "${_on_parent}/rhino4/SDK/Visualizers/opennurbs.natvis")
        if(NOT EXISTS "${_on_natvis}")
            file(WRITE "${_on_natvis}"
                "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
                "<AutoVisualizer xmlns=\"http://schemas.microsoft.com/vstudio/debugger/natvis/2010\"/>\n")
        endif()
    endif()
    FetchContent_Declare(opennurbs
        GIT_REPOSITORY https://github.com/mcneel/opennurbs.git
        GIT_TAG        v9.1.26314.09001
        GIT_SHALLOW    TRUE
        SYSTEM)
    FetchContent_MakeAvailable(opennurbs)
    if(TARGET OpenNURBS)
        set_property(DIRECTORY "${opennurbs_SOURCE_DIR}" PROPERTY EXCLUDE_FROM_ALL ON)
        # Gömülü zlib, bellek ayırıcısını (z_zcalloc) OpenNURBS'ten alır: statik kitaplıklar arasında
        # döngü. CMake döngüyü görünce bağlayıcı satırında ikisini yineler (GNU ld sırayı önemser).
        set_property(TARGET zlib APPEND PROPERTY INTERFACE_LINK_LIBRARIES OpenNURBS)
        set(PHOTON_OPENNURBS_FOUND TRUE)
        message(STATUS "openNURBS: building v9.1.26314.09001 (Rhino .3dm import)")
    endif()
endif()

# Open CASCADE çalışma zamanı (Windows: TK*.dll exe'nin yanına; Linux'ta rpath yeter).
function(photon_copy_occt_runtime target)
    if(PHOTON_OCCT_FOUND AND WIN32)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory "${OpenCASCADE_BINARY_DIR}" $<TARGET_FILE_DIR:${target}>
            COMMENT "Copying Open CASCADE runtime for ${target}")
    endif()
endfunction()

# nlohmann/json – project files, material and studio presets (MIT)
find_package(nlohmann_json CONFIG QUIET)
if(NOT nlohmann_json_FOUND)
    FetchContent_Declare(
        nlohmann_json
        URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
    )
    FetchContent_MakeAvailable(nlohmann_json)
endif()

# Google Test (conditional)
if(PHOTON_BUILD_TESTS)
    FetchContent_Declare(
        googletest
        GIT_REPOSITORY https://github.com/google/googletest.git
        GIT_TAG        v1.14.0
    )
    # Prevent gtest from overriding parent project's compiler/linker settings on Windows
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(googletest)
    enable_testing()
endif()

# ──────────────────────────────────────────────
# Subdirectories – Engine Modules
# ──────────────────────────────────────────────
add_subdirectory(src/core)
add_subdirectory(src/geometry)
add_subdirectory(src/materials)
add_subdirectory(src/lights)
add_subdirectory(src/volumes)
add_subdirectory(src/camera)
include(src/engine/render_scene.cmake)
add_subdirectory(src/integrators)
add_subdirectory(src/samplers)
add_subdirectory(src/io)
add_subdirectory(src/engine)

# Scene graph is CPU-only. Tests use it with the desktop app off.
add_subdirectory(src/scene)

if(PHOTON_HYDRA_FOUND)
    add_subdirectory(src/hydra)
endif()

# Desktop UI application (GLFW + ImGui)
option(PHOTON_BUILD_APP "Build photon_app desktop UI" ON)
if(PHOTON_BUILD_APP)
    find_package(glfw3 CONFIG QUIET)
    find_package(imgui CONFIG QUIET)

    if(NOT glfw3_FOUND)
        FetchContent_Declare(
            glfw
            GIT_REPOSITORY https://github.com/glfw/glfw.git
            GIT_TAG        3.4
        )
        set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
        set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
        set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
        FetchContent_MakeAvailable(glfw)
    endif()

    if(NOT imgui_FOUND)
        FetchContent_Declare(
            imgui_fc
            GIT_REPOSITORY https://github.com/ocornut/imgui.git
            # Pinned 2026-10-01 from branch docking.
            GIT_TAG        64944b4520b30772de8dbf0b37d0311746477a32
        )
        FetchContent_MakeAvailable(imgui_fc)
        add_library(imgui_app STATIC
            ${imgui_fc_SOURCE_DIR}/imgui.cpp
            ${imgui_fc_SOURCE_DIR}/imgui_draw.cpp
            ${imgui_fc_SOURCE_DIR}/imgui_tables.cpp
            ${imgui_fc_SOURCE_DIR}/imgui_widgets.cpp
            ${imgui_fc_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
            ${imgui_fc_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp
            ${imgui_fc_SOURCE_DIR}/misc/cpp/imgui_stdlib.cpp
        )
        # misc/cpp: InputText(std::string*) — vcpkg's imgui port ships it too.
        target_include_directories(imgui_app SYSTEM PUBLIC
            ${imgui_fc_SOURCE_DIR}
            ${imgui_fc_SOURCE_DIR}/backends
            ${imgui_fc_SOURCE_DIR}/misc/cpp
        )
        target_link_libraries(imgui_app PUBLIC glfw)
        add_library(imgui::imgui ALIAS imgui_app)
    endif()

    # ImGuizmo – translate/rotate/scale gizmo (MIT)
    find_package(imguizmo CONFIG QUIET)
    if(NOT imguizmo_FOUND)
        FetchContent_Declare(
            imguizmo_fc
            GIT_REPOSITORY https://github.com/CedricGuillemet/ImGuizmo.git
            # Pinned 2026-10-24 from branch master ("1.91.3" is vcpkg's port
            # version, not a git tag: the fallback failed to clone).
            GIT_TAG        105e4fde45e4e74aae8973d98750820ef7aca7e2
            SOURCE_SUBDIR  photon-headers-only
        )
        FetchContent_MakeAvailable(imguizmo_fc)
        # Newer upstream moved the sources under src/.
        set(_imguizmo_dir ${imguizmo_fc_SOURCE_DIR})
        if(EXISTS ${imguizmo_fc_SOURCE_DIR}/src/ImGuizmo.cpp)
            set(_imguizmo_dir ${imguizmo_fc_SOURCE_DIR}/src)
        endif()
        add_library(imguizmo_app STATIC ${_imguizmo_dir}/ImGuizmo.cpp)
        target_include_directories(imguizmo_app SYSTEM PUBLIC ${_imguizmo_dir})
        target_link_libraries(imguizmo_app PUBLIC imgui::imgui)
        add_library(imguizmo::imguizmo ALIAS imguizmo_app)
    endif()

    find_package(OpenGL REQUIRED)
    add_subdirectory(src/ui)
    add_subdirectory(src/app)
endif()

# Tests (optional)
if(PHOTON_BUILD_TESTS)
    add_subdirectory(tests)
endif()

# ──────────────────────────────────────────────
# CLI Executable (dev only, OFF by default)
# ──────────────────────────────────────────────
if(PHOTON_BUILD_CLI)
    add_executable(photon_render src/main.cpp)
    target_link_libraries(photon_render PRIVATE photon_scene photon_engine photon_build_flags)
    if(PHOTON_HYDRA_FOUND)
        target_link_libraries(photon_render PRIVATE photon_hydra_driver)
        photon_copy_hydra_plugin(photon_render)
    endif()
    photon_copy_usd_runtime(photon_render)
    photon_copy_mtlx_libraries(photon_render)
    photon_copy_ocio_runtime(photon_render)
    photon_copy_openvdb_runtime(photon_render)
    photon_copy_occt_runtime(photon_render)
    photon_copy_oidn_dlls(photon_render)
endif()

# ──────────────────────────────────────────────
# C ABI Shared Library (Python ctypes / dış betikler)
# ──────────────────────────────────────────────
option(PHOTON_BUILD_PYTHON_C "Build photon_c C ABI shared library for Python bindings" ON)
if(PHOTON_BUILD_PYTHON_C)
    add_library(photon_c SHARED src/python/photon_c.cpp)
    target_include_directories(photon_c PUBLIC "${CMAKE_SOURCE_DIR}/src")
    target_link_libraries(photon_c PRIVATE photon_scene photon_engine photon_core photon_build_flags)
    target_compile_definitions(photon_c PRIVATE PHOTON_VERSION="${PROJECT_VERSION}")
    photon_copy_oidn_dlls(photon_c)
endif()

# ponytail: ASan instruments photon_* only. vcpkg and FetchContent stay
# uninstrumented. Upgrade: an ASan vcpkg triplet if those libs must be checked.
if(PHOTON_ENABLE_ASAN)
    function(_photon_apply_asan dir)
        get_property(_targets DIRECTORY "${dir}" PROPERTY BUILDSYSTEM_TARGETS)
        foreach(_t IN LISTS _targets)
            if(NOT _t MATCHES "^photon_")
                continue()
            endif()
            get_target_property(_kind "${_t}" TYPE)
            if(_kind STREQUAL "INTERFACE_LIBRARY" OR _kind STREQUAL "UTILITY")
                continue()
            endif()
            if(MSVC)
                # /RTC1 (Debug default) is incompatible with /fsanitize=address.
                target_compile_options("${_t}" PRIVATE /fsanitize=address /RTC1-)
                if(_kind STREQUAL "EXECUTABLE" OR _kind STREQUAL "SHARED_LIBRARY")
                    target_link_options("${_t}" PRIVATE /INCREMENTAL:NO)
                endif()
            else()
                target_compile_options("${_t}" PRIVATE
                    -fsanitize=address,undefined -fno-omit-frame-pointer)
                if(_kind STREQUAL "EXECUTABLE" OR _kind STREQUAL "SHARED_LIBRARY")
                    target_link_options("${_t}" PRIVATE -fsanitize=address,undefined)
                endif()
            endif()
        endforeach()
        get_property(_subs DIRECTORY "${dir}" PROPERTY SUBDIRECTORIES)
        foreach(_sub IN LISTS _subs)
            _photon_apply_asan("${_sub}")
        endforeach()
    endfunction()
    _photon_apply_asan("${CMAKE_SOURCE_DIR}")
endif()
