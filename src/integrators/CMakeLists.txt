# src/integrators/CMakeLists.txt — photon_integrators: ışık taşıma çözücüleri (PathTracer ve kaustik hedefleri).
# Malzeme, ışık, kamera ve örnekleyici kütüphanelerini birleştiren katmandır.
add_library(photon_integrators STATIC
    path_tracer.cpp
    path_guiding.cpp
    mnee.cpp
    caustics.cpp
)

target_link_libraries(photon_integrators PUBLIC
    photon_core
    photon_geometry
    photon_materials
    photon_lights
    photon_volumes
    photon_camera
    photon_samplers
    photon_render_scene
)

target_include_directories(photon_integrators PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_features(photon_integrators PUBLIC cxx_std_20)

target_link_libraries(photon_integrators PRIVATE photon_build_flags)
