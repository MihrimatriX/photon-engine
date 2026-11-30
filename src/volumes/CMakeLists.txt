# photon_volumes — heterojen hacimler: VDB ızgaraları (NanoVDB), majorant + DDA, delta/oran izleme.
# OpenVDB yalnız vdb_file.cpp'de (dosya okuma/yazma); bulunmazsa o dosya boş gerçeklemeye düşer.
add_library(photon_volumes STATIC
    volume_grid.cpp
    grid_volume.cpp
    volume_set.cpp
    vdb_file.cpp
)
target_link_libraries(photon_volumes PUBLIC photon_core)
target_include_directories(photon_volumes PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_features(photon_volumes PUBLIC cxx_std_20)
target_link_libraries(photon_volumes PRIVATE photon_build_flags)
if(PHOTON_OPENVDB_FOUND)
    target_link_libraries(photon_volumes PRIVATE OpenVDB::nanovdb OpenVDB::openvdb)
    target_compile_definitions(photon_volumes PUBLIC PHOTON_HAS_OPENVDB=1)
    if(MSVC)
        # NanoVDB'nin if-constexpr zincirleri (NanoVDB.h toGridType vb.) iyileştiricide C4702 "erişilemez
        # kod" verir. Arka uç uyarısı /external:W0'a uymaz ve /WX derlemeyi kırar; yalnız bu dosyada kapalı.
        set_source_files_properties(vdb_file.cpp PROPERTIES COMPILE_OPTIONS "/wd4702")
    endif()
endif()
