# core/CMakeLists.txt — photon_core statik kütüphanesi: matematik, renk, görüntü/film,
# iş parçacığı havuzu ve bellek yardımcıları. Diğer tüm modüller buna bağlıdır.
# Başlıkların çoğu yalnızca-başlık (header-only); burada sadece .cpp'ler listelenir.
# PhotonEngine Core Library
# Contains math, image processing, threading, and memory utilities.

add_library(photon_core STATIC)

target_sources(photon_core PRIVATE
    math/vec.cpp
    math/transform.cpp
    math/quat.cpp
    color/transfer.cpp
    color/color_management.cpp
    color/spectral.cpp
    image/film.cpp
    image/histogram.cpp
    image/image.cpp
    image/image_io.cpp
    image/tiff_reader.cpp
    image/udim.cpp
    image/cryptomatte.cpp
    image/tone_mapping.cpp
    image/imager.cpp
    image/pixel_filter.cpp
    image/uv_checker.cpp
    threading/thread_pool.cpp
    memory/arena_allocator.cpp
    platform/path.cpp
    platform/process.cpp
    profiling/profiler.cpp
    io/video_mp4.cpp
    io/zip.cpp
)

# Public include directory — parent src/ folder so includes look like:
#   #include "core/math/vec.h"
target_include_directories(photon_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/..
)

# Require C++20
target_compile_features(photon_core PUBLIC cxx_std_20)

# Private include dirs for third-party header-only libraries
# stb ve tinyexr'in uygulaması image_io.cpp içinde derlenir; SYSTEM bayrağı onların
# uyarılarını bastırır, PRIVATE ise bu başlıkların diğer modüllere sızmasını engeller.
target_include_directories(photon_core SYSTEM
    PRIVATE
        ${stb_SOURCE_DIR}
        ${tinyexr_SOURCE_DIR}
)

target_link_libraries(photon_core PRIVATE photon_build_flags)
if(WIN32)
    target_link_libraries(photon_core PRIVATE windowscodecs ole32 mfuuid) # TIFF çözücüsü ve MP4 kodlayıcısı Windows'un
endif()

if(PHOTON_WEBP_FOUND)
    target_link_libraries(photon_core PRIVATE webpdecoder)
    # Çözücünün başlıkları kaynak ağacında src/webp/ altında (kurulumdaki <webp/decode.h> düzeni).
    target_include_directories(photon_core SYSTEM PRIVATE "${libwebp_SOURCE_DIR}/src")
    target_compile_definitions(photon_core PRIVATE PHOTON_HAS_WEBP=1)
endif()

if(PHOTON_OCIO_FOUND)
    target_link_libraries(photon_core PRIVATE OpenColorIO::OpenColorIO)
    target_compile_definitions(photon_core PUBLIC PHOTON_HAS_OCIO=1)
endif()
