add_library(photon_engine STATIC
    renderer.cpp
    render_device.cpp
    render_session.cpp
    gpu_probe.cpp
    vulkan_device.cpp
    vulkan_kernel_cache.cpp
    hybrid_device.cpp
    denoiser.cpp
)

target_link_libraries(photon_engine PUBLIC
    photon_core
    photon_geometry
    photon_materials
    photon_lights
    photon_volumes
    photon_camera
    photon_samplers
    photon_render_scene
    photon_integrators
    photon_io
)

target_include_directories(photon_engine PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_features(photon_engine PUBLIC cxx_std_20)
# GPU sorgusu CUDA sürücüsünü çalışma zamanında yükler (dlopen); derlemede CUDA gerekmez.
target_link_libraries(photon_engine PRIVATE ${CMAKE_DL_LIBS})

if(PHOTON_OIDN_FOUND)
    target_compile_definitions(photon_engine PUBLIC PHOTON_ENABLE_OIDN)
    if(TARGET OpenImageDenoise::OpenImageDenoise)
        target_link_libraries(photon_engine PUBLIC OpenImageDenoise::OpenImageDenoise)
    else()
        target_link_libraries(photon_engine PUBLIC OpenImageDenoise)
    endif()
endif()

target_link_libraries(photon_engine PRIVATE photon_build_flags)
