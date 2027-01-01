# Düzenlenebilir sahne katmanı: sahne ağacı, malzeme kütüphanesi, belge (ışık/ortam),
# model içe aktarma ve proje dosyaları. Masaüstü uygulaması kapalıyken de testler kullanır.
add_library(photon_scene STATIC
    scene_graph.cpp
    material_library.cpp
    texture_set.cpp
    texture_slots.cpp
    material_starters.cpp
    material_graph.cpp
    material_graph_bake.cpp
    material_graph_templates.cpp
    material_package.cpp
    document.cpp
    model_import.cpp
    project_io.cpp
    look.cpp
    placement.cpp
    arrange.cpp
    light_mix.cpp
    image_styles.cpp
    material_template.cpp
    explode.cpp
    camera_animation.cpp
    orbit_camera.cpp
    project_camera.cpp
    render_job.cpp
    transform_animation.cpp
    mesh_binary.cpp
    package.cpp
    dcc_convert.cpp
    primitives.cpp
    realtime_scene.cpp
    ltc_lut.cpp
    usd_exporter.cpp
)

target_link_libraries(photon_scene PUBLIC
    photon_engine
    photon_io
    nlohmann_json::nlohmann_json
)

target_include_directories(photon_scene PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_features(photon_scene PUBLIC cxx_std_20)

target_link_libraries(photon_scene PRIVATE photon_build_flags)

# Proje ve pakete "yazan sürüm" olarak girer; tek kaynak kök CMakeLists'teki project(VERSION).
set_source_files_properties(project_io.cpp PROPERTIES COMPILE_DEFINITIONS PHOTON_VERSION="${PROJECT_VERSION}")

# Rhino .3dm (openNURBS): model_import.cpp RhinoLoader'ı çağırır.
if(TARGET photon_rhino)
    target_link_libraries(photon_scene PRIVATE photon_rhino)
endif()
