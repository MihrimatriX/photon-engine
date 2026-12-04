# photon_rhino: Rhino .3dm yükleyicisi (../rhino_loader.cpp), openNURBS'e statik bağlı.
#
# Ayrı klasör, derleme bayraklarını yalnız bu hedef için değiştirmek içindir: openNURBS (Windows)
# x64'te WIN32 tanımını kabul etmez (CMake'in MSVC varsayılanı /DWIN32 verir) ve kendi WIN64, UNICODE
# tanımlarını bağlanan hedefe geçirir. Bu tanımlar photon_io'ya ve motorun geri kalanına yayılmaz
# (OpenNURBS PRIVATE bağlanır).
if(MSVC)
    string(REPLACE "/DWIN32" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
endif()

add_library(photon_rhino STATIC ${CMAKE_CURRENT_SOURCE_DIR}/../rhino_loader.cpp)
target_link_libraries(photon_rhino PUBLIC photon_io)
target_link_libraries(photon_rhino PRIVATE photon_build_flags OpenNURBS)
target_compile_definitions(photon_rhino PUBLIC PHOTON_HAS_OPENNURBS=1)
target_compile_features(photon_rhino PUBLIC cxx_std_20)
if(WIN32)
    # UuidCreate (openNURBS kimlikleri) ve yol yardımcıları.
    target_link_libraries(photon_rhino PRIVATE rpcrt4 shlwapi)
endif()
if(MSVC)
    # openNURBS başlıkları SYSTEM (/external:W0); şablon örneklemelerinden kalan /W4 uyarıları kapatılır.
    target_compile_options(photon_rhino PRIVATE /wd4244 /wd4267 /wd4100 /wd4127 /wd4458 /wd4251)
endif()

# Testler .3dm dosyalarını openNURBS yazıcısıyla üretir; yazıcı da aynı tanımlarla bu klasörde derlenir.
if(PHOTON_BUILD_TESTS)
    add_library(photon_rhino_testkit STATIC ${CMAKE_SOURCE_DIR}/tests/rhino_testkit.cpp)
    target_link_libraries(photon_rhino_testkit PRIVATE OpenNURBS)
    target_compile_features(photon_rhino_testkit PRIVATE cxx_std_20)
    if(MSVC)
        # Katman ve nesne adları Türkçe geniş dizgeler (L"Gövde"); kaynak UTF-8 okunmalı.
        target_compile_options(photon_rhino_testkit PRIVATE /utf-8)
    endif()
    if(WIN32)
        target_link_libraries(photon_rhino_testkit PRIVATE rpcrt4 shlwapi)
    endif()
endif()
