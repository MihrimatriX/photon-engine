# render_scene.cmake — photon_render_scene: sahne derleme ve ışın kesişimi (Scene + Embree).
# photon_integrators ile photon_engine arasındaki döngüsel bağımlılığı (F2.3) kırar.

add_library(photon_render_scene STATIC
    ${CMAKE_SOURCE_DIR}/src/engine/scene.cpp
    ${CMAKE_SOURCE_DIR}/src/engine/embree_accel.cpp
)

target_link_libraries(photon_render_scene PUBLIC
    photon_core
    photon_geometry
    photon_materials
    photon_lights
    photon_volumes
)

target_include_directories(photon_render_scene PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_compile_features(photon_render_scene PUBLIC cxx_std_20)

# Intel Embree 4 (Apache-2.0): bulunursa üretim ışın kesişimi onunla yapılır.
if(embree_FOUND)
    target_compile_definitions(photon_render_scene PUBLIC PHOTON_HAS_EMBREE)
    target_link_libraries(photon_render_scene PRIVATE embree)
    message(STATUS "Embree: found ${embree_VERSION} — production ray queries")
else()
    message(STATUS "Embree: not found — using the built-in BVH")
endif()

target_link_libraries(photon_render_scene PRIVATE photon_build_flags)
