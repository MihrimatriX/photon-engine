# src/hydra — hdPhoton: OpenUSD Hydra render delegesi (paylaşımlı eklenti) ve başsız sürücü.
#
# hdPhoton bir Hydra eklentisidir: plugInfo.json ile birlikte bir klasöre konur ve PlugRegistry
# (usdview, Houdini Solaris, photon_render --hydra) onu "Photon" adıyla yükler. Motorun statik
# kitaplıklarını içine alır; Linux'ta sembolleri dışa vermez (--exclude-libs), böylece aynı süreçteki
# başka bir Photon kopyasıyla çakışmaz.

set(_hydra_warn_off)
set(_hydra_defs)
if(MSVC)
    # USD başlıkları /W4'te çok sayıda uyarı verir (usd_loader.cpp ile aynı liste).
    set(_hydra_warn_off "/wd4244;/wd4305;/wd4267;/wd4100;/wd4127")
    # hd/dataSource.h shared_ptr için std::atomic_load/store kullanır; MSVC STL bunu C++20'de kullanımdan
    # kalkmış sayar (STL4029, C4996) ve /WX hatası olur. Başlık USD'nin, uyarı yalnız bu yüzden susturulur.
    set(_hydra_defs "_SILENCE_CXX20_OLD_SHARED_PTR_ATOMIC_SUPPORT_DEPRECATION_WARNING")
else()
    # TfHashMap eski <ext/hash_map> başlığını içerir (GCC "#warning" verir).
    set(_hydra_warn_off "-Wno-deprecated")
endif()

# USD 26.11 retainedDataSource.h C++20'de derlenmez (yapıcıda şablon kimliği, DR 2237): eklenti kaydı
# (renderer_plugin.cpp) motor başlıkları içermez ve USD'nin kendi standardıyla, C++17'yle derlenir
# (bkz. delegate_factory.h). Ayrı nesne kitaplığı: derleyiciye çakışan /std bayrağı gitmez.
add_library(hdPhoton_plugin OBJECT renderer_plugin.cpp)
target_link_libraries(hdPhoton_plugin PRIVATE usd_m)
target_include_directories(hdPhoton_plugin PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_options(hdPhoton_plugin PRIVATE ${_hydra_warn_off} $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
# TF_REGISTRY_FUNCTION kayıtları kitaplık adıyla gruplanır (USD'nin pxr_plugin'i de böyle tanımlar).
target_compile_definitions(hdPhoton_plugin PRIVATE MFB_PACKAGE_NAME=hdPhoton MFB_ALT_PACKAGE_NAME=hdPhoton)
set_target_properties(hdPhoton_plugin PROPERTIES
    CXX_STANDARD 17
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)

add_library(hdPhoton SHARED
    scene_state.cpp
    prims.cpp
    render_pass.cpp
    render_delegate.cpp
    $<TARGET_OBJECTS:hdPhoton_plugin>
)
target_link_libraries(hdPhoton PRIVATE photon_scene photon_engine photon_io usd_m photon_build_flags)
target_include_directories(hdPhoton PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_options(hdPhoton PRIVATE ${_hydra_warn_off})
target_compile_definitions(hdPhoton PRIVATE ${_hydra_defs})
set_target_properties(hdPhoton PROPERTIES
    PREFIX ""                       # her platformda hdPhoton.so / hdPhoton.dll
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
if(NOT WIN32 AND NOT APPLE)
    target_link_options(hdPhoton PRIVATE "LINKER:--exclude-libs,ALL")
endif()

set(PHOTON_HYDRA_LIBRARY "hdPhoton${CMAKE_SHARED_LIBRARY_SUFFIX}")
configure_file(plugInfo.json.in "${CMAKE_CURRENT_BINARY_DIR}/plugInfo.json" @ONLY)

# Başsız sürücü (photon_render --hydra, testler): eklentiyi PlugRegistry ile yükler.
add_library(photon_hydra_driver STATIC hydra_driver.cpp)
target_link_libraries(photon_hydra_driver PUBLIC photon_core PRIVATE photon_io usd_m photon_build_flags)
target_include_directories(photon_hydra_driver PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_definitions(photon_hydra_driver PUBLIC PHOTON_HAS_HYDRA=1)
target_compile_options(photon_hydra_driver PRIVATE ${_hydra_warn_off})
target_compile_definitions(photon_hydra_driver PRIVATE ${_hydra_defs})
add_dependencies(photon_hydra_driver hdPhoton)

# Eklentiyi ve plugInfo.json'u hedefin yanındaki hydra/ klasörüne kopyalar (sürücünün varsayılan yolu).
function(photon_copy_hydra_plugin target)
    # Ayrı hedef: hdPhoton yeniden derlenip ${target} yeniden bağlanmadığında da kopya güncellenir
    # (POST_BUILD yalnız bağlamada çalışır).
    add_custom_target(${target}_hydra_plugin
        COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:${target}>/hydra
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:hdPhoton> $<TARGET_FILE_DIR:${target}>/hydra
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_BINARY_DIR}/src/hydra/plugInfo.json"
                $<TARGET_FILE_DIR:${target}>/hydra/plugInfo.json
        DEPENDS hdPhoton
        COMMENT "Copying hdPhoton Hydra plugin for ${target}"
        VERBATIM)
    add_dependencies(${target} ${target}_hydra_plugin)
endfunction()
