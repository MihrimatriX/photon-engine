# Birim testleri (GoogleTest). Yeni test dosyaları buraya eklenir.
add_executable(photon_tests
    test_vec.cpp
    test_ray.cpp
    test_aabb.cpp
    test_color.cpp
    test_sampling.cpp
    test_sphere.cpp
    test_triangle.cpp
    test_bvh.cpp
    test_disney.cpp
    test_area_light.cpp
    test_shape_lights.cpp
    test_environment.cpp
    test_dielectric.cpp
    test_mesh_uv.cpp
    test_product.cpp
    test_stratified.cpp
    test_mesh_light.cpp
    test_textured_emission.cpp
    test_scene_warnings.cpp
    test_import.cpp
    test_ortho.cpp
    test_loader_limits.cpp
    test_snell.cpp
    test_opacity.cpp
    test_sobol.cpp
    test_blue_noise_sampler.cpp
    test_exposure.cpp
    test_placement.cpp
    test_user_data_dir.cpp
    test_integrator.cpp
    test_scene_edit.cpp
    test_primitives.cpp
    test_media.cpp
    test_metal.cpp
    test_lights.cpp
    test_imager.cpp
    test_bsdf_verification.cpp
    test_pixel_filter.cpp
    test_robustness.cpp
    test_light_sampler.cpp
    test_model_formats.cpp
    test_render_passes.cpp
    test_render_session.cpp
    test_camera_animation.cpp
    test_camera_light_tools.cpp
    test_realtime_scene.cpp
    test_dcc_import.cpp
    test_package.cpp
    test_render_job.cpp
    test_live_link.cpp
    test_dcc_convert.cpp
    test_texture_lod.cpp
    test_visibility_lightlink.cpp
    test_motion_blur.cpp
    test_v04_production.cpp
    test_gpu_v2.cpp
    test_realtime_v2.cpp
    test_golden_reference.cpp
    test_usd_import.cpp
    test_materialx.cpp
    test_color_management.cpp
    test_gltf_import.cpp
    test_crash_report.cpp
    test_volumes.cpp
    test_looks.cpp
    test_labels.cpp
    test_material_templates.cpp
    test_explode.cpp
    test_material_library.cpp
    test_mnee.cpp
    test_displacement.cpp
    test_hair.cpp
    test_spectral.cpp
    test_stage4_interop.cpp
    test_stage5_6.cpp
    test_texture_placement.cpp
    test_pbr_workflow.cpp
    test_arrange.cpp
    test_light_mix.cpp
    test_render_region.cpp
    test_udim.cpp
    test_mtlx_loader.cpp
    test_material_graph.cpp
    test_kernel_cache.cpp
    test_image_styles.cpp
    ${CMAKE_SOURCE_DIR}/src/app/live_link.cpp
    ${CMAKE_SOURCE_DIR}/src/app/file_watcher.cpp
)

target_link_libraries(photon_tests PRIVATE
    gtest_main
    photon_engine
    photon_scene
)
if(WIN32)
    target_link_libraries(photon_tests PRIVATE ws2_32) # canlı bağlantı soketleri
endif()
if(MSVC)
    # Çökme raporu (test_crash_report.cpp) yığını DbgHelp ile simgeler: PDB için /DEBUG, Release ile
    # aynı yerleşim için /OPT:REF /OPT:ICF.
    target_link_libraries(photon_tests PRIVATE dbghelp)
    target_link_options(photon_tests PRIVATE /DEBUG /OPT:REF /OPT:ICF /INCREMENTAL:NO)
endif()

# glTF testleri sıkıştırılmış tamponları kendileri üretir: meshoptimizer ve Draco kodlayıcısı.
target_link_libraries(photon_tests PRIVATE photon_meshopt)
if(PHOTON_DRACO_FOUND)
    target_link_libraries(photon_tests PRIVATE draco::draco)
    target_compile_definitions(photon_tests PRIVATE PHOTON_TEST_DRACO=1)
endif()

if(PHOTON_MATERIALX_FOUND)
    target_compile_definitions(photon_tests PRIVATE
        PHOTON_MTLX_SOURCE_LIBRARIES="${PHOTON_MTLX_LIBRARIES_DIR}")
endif()

# Set include directory so tests can find core/math/vec.h etc.
target_include_directories(photon_tests PRIVATE ${CMAKE_SOURCE_DIR}/src)

# Gerçek DCC dışa aktarımları (Blender 2.79/2.93, 3ds Max 2009): ufbx'in test verisinden, sabit
# sürüm ve SHA-256 ile; yalnız testler derlenirken indirilir.
set(PHOTON_FBX_TESTDATA "${CMAKE_BINARY_DIR}/testdata/fbx")
foreach(entry
        "blender_279_default_7400_binary.fbx|db93866edd663ccc2e68469db6ec65c040e77786b0b128bfc522a7a860d2035c"
        "blender_293_instancing_7400_binary.fbx|825abc205df1c0b9cb118128e3b45b4c5c1d8e6bf5a62a6034b1e0ebb78939a7"
        "blender_suzanne_multimaterial_7400_binary.fbx|503bdf6683b7473bbd40e2220c9f7ab91b03598f06bf39692379afe020b1a3c6"
        "max2009_cube_texture_6100_ascii.fbx|a0503fd77e56d7c09d94fbc7dbc1ae2a0265b0c142232f31cf7b742a98d4bb9d"
        "blender_279_nested_meshes_7400_binary.fbx|7adab361044b68170aaf3d460137ef004483ffd08c76ea73172cc449cb6348a9")
    string(REPLACE "|" ";" parts "${entry}")
    list(GET parts 0 fname)
    list(GET parts 1 fhash)
    file(DOWNLOAD "https://raw.githubusercontent.com/ufbx/ufbx/${PHOTON_UFBX_VERSION}/data/${fname}"
         "${PHOTON_FBX_TESTDATA}/${fname}" EXPECTED_HASH SHA256=${fhash} TLS_VERIFY ON)
endforeach()
target_compile_definitions(photon_tests PRIVATE PHOTON_FBX_TESTDATA="${PHOTON_FBX_TESTDATA}")
if(PHOTON_ALEMBIC_FOUND)
    # Test, Alembic arşivini kendisi yazar (OPolyMesh) ve içe aktarıcıyla geri okur.
    if(TARGET Alembic::Alembic)
        target_link_libraries(photon_tests PRIVATE Alembic::Alembic)
    else()
        target_link_libraries(photon_tests PRIVATE Alembic)
    endif()
endif()
if(PHOTON_OCCT_FOUND)
    # CAD testleri STEP/IGES dosyalarını OCCT'nin XCAF yazıcısıyla kendileri üretir.
    target_sources(photon_tests PRIVATE test_cad_import.cpp)
    target_compile_definitions(photon_tests PRIVATE PHOTON_TEST_OCCT=1) # Rhino NURBS testleri (test_rhino_import.cpp)
    target_link_libraries(photon_tests PRIVATE TKDESTEP TKDEIGES TKXCAF TKXSBase TKDE TKLCAF TKCAF TKCDF TKPrim
                                               TKTopAlgo TKBRep TKGeomBase TKG3d TKMath TKernel)
    if(MSVC)
        set_source_files_properties(test_cad_import.cpp PROPERTIES COMPILE_OPTIONS "/wd4244;/wd4267;/wd4100;/wd4127;/wd4458")
    endif()
endif()
if(TARGET photon_rhino)
    # Rhino testleri: .3dm dosyalarını yazan yardımcı ayrı hedefte (openNURBS tanımları ona kapalı),
    # openNURBS deposundaki gerçek Rhino 7/8 örnekleri de okunur.
    target_sources(photon_tests PRIVATE test_rhino_import.cpp)
    target_link_libraries(photon_tests PRIVATE photon_rhino photon_rhino_testkit)
    target_compile_definitions(photon_tests PRIVATE PHOTON_TEST_RHINO_EXAMPLES="${opennurbs_SOURCE_DIR}/example_files")
endif()
target_compile_definitions(photon_tests PRIVATE PHOTON_ASSETS_DIR="${CMAKE_SOURCE_DIR}/assets"
                                               PHOTON_TEST_DATA="${CMAKE_SOURCE_DIR}/tests/data")

if(PHOTON_HYDRA_FOUND)
    # Hydra golden testleri hdPhoton eklentisini PlugRegistry ile yükler (photon_render --hydra gibi).
    target_sources(photon_tests PRIVATE test_hydra.cpp)
    target_link_libraries(photon_tests PRIVATE photon_hydra_driver)
    photon_copy_hydra_plugin(photon_tests)
endif()

if(PHOTON_BUILD_CLI)
    # Komut satırı testleri gerçek photon_render'ı çalıştırır (hedef kök CMakeLists.txt'te).
    target_sources(photon_tests PRIVATE test_cli.cpp)
    target_compile_definitions(photon_tests PRIVATE PHOTON_RENDER_EXE="$<TARGET_FILE:photon_render>")
    add_dependencies(photon_tests photon_render)
endif()

photon_copy_usd_runtime(photon_tests)
photon_copy_ocio_runtime(photon_tests)
photon_copy_openvdb_runtime(photon_tests)
photon_copy_occt_runtime(photon_tests)
photon_copy_oidn_dlls(photon_tests)

# Komut satırı testleri süreç başlatır (yavaş): ayrı girdi, kendi süre sınırıyla. photon_tests'te duvar
# saatini ölçen testler var (RenderSession.TimeLimit...): ctest -j yanında başka render çalıştırmasın.
add_test(NAME photon_tests COMMAND photon_tests --gtest_filter=-Cli.*)
set_tests_properties(photon_tests PROPERTIES RUN_SERIAL TRUE)
if(PHOTON_BUILD_CLI)
    add_test(NAME photon_cli COMMAND photon_tests --gtest_filter=Cli.*)
endif()
