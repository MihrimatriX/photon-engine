# samplers/CMakeLists.txt — photon_samplers kütüphanesi.
# Örnekleyiciler: bağımsız (beyaz gürültü), tabakalı, Owen-karıştırmalı Sobol ve hatayı ekran
# uzayında mavi gürültü olarak dağıtan Morton sıralı Sobol (blue_noise_sampler).
add_library(photon_samplers STATIC
    independent_sampler.cpp
    stratified_sampler.cpp
    sobol_sampler.cpp
    blue_noise_sampler.cpp
)

target_link_libraries(photon_samplers PUBLIC photon_core)
target_include_directories(photon_samplers PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_features(photon_samplers PUBLIC cxx_std_20)

target_link_libraries(photon_samplers PRIVATE photon_build_flags)
