// photon_c.h — PhotonEngine için kararlı C99/C++ ABI arayüzü (Python ctypes / dış betikler).
// Tüm fonksiyonlar extern "C" bağlantısı kullanır ve C++ istisnalarını sınırda yakalar.
// Hata durumunda 0 (veya NULL) döner; ayrıntı photon_last_error() ile okunur.
#pragma once

#include <stdint.h>

#if defined(_WIN32) || defined(__CYGWIN__)
#  ifdef PHOTON_C_EXPORTS
#    define PHOTON_C_API __declspec(dllexport)
#  else
#    define PHOTON_C_API __declspec(dllimport)
#  endif
#else
#  define PHOTON_C_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct PhotonScene PhotonScene;

/// Motor sürüm dizesi (ör. "0.5.0").
PHOTON_C_API const char* photon_version(void);

/// Geçerli iş parçacığındaki son hata iletisi (hata yoksa boş dize "").
PHOTON_C_API const char* photon_last_error(void);

/// Yeni boş bir sahne oluşturur.
PHOTON_C_API PhotonScene* photon_scene_create(void);

/// Sahneyi ve tüm kaynaklarını serbest bırakır (NULL güvenlidir).
PHOTON_C_API void photon_scene_destroy(PhotonScene* scene);

/// .photon proje, .photonpack paket veya desteklenen 3B model dosyasını (.obj/.gltf/.glb/.fbx/.3dm/.usd) yükler.
/// Başarılıysa 1, hata durumunda 0 döner.
PHOTON_C_API int photon_scene_load_file(PhotonScene* scene, const char* path);

/// Sahneye analitik küre (Disney BSDF malzemeli) ekler.
PHOTON_C_API int photon_scene_add_sphere(PhotonScene* scene,
                                         float cx, float cy, float cz, float radius,
                                         float r, float g, float b,
                                         float metallic, float roughness);

/// Sahneye yatay y = @p y düzlemi (2*halfSize × 2*halfSize iki üçgen) ekler.
PHOTON_C_API int photon_scene_add_plane(PhotonScene* scene,
                                        float y, float halfSize,
                                        float r, float g, float b,
                                        float metallic, float roughness);

/// Sahneye dikdörtgen alan ışığı ekler (köşe p, kenarlar u ve v, radyans RGB).
PHOTON_C_API int photon_scene_add_area_light(PhotonScene* scene,
                                             float px, float py, float pz,
                                             float ux, float uy, float uz,
                                             float vx, float vy, float vz,
                                             float r, float g, float b,
                                             int twoSided);

/// Sahneye düz renkli ortam ışığı atar.
PHOTON_C_API int photon_scene_set_environment(PhotonScene* scene,
                                              float r, float g, float b, float intensity);

/// Sahneye HDR/EXR ortam haritası atar.
PHOTON_C_API int photon_scene_set_environment_hdr(PhotonScene* scene,
                                                  const char* hdrPath,
                                                  float rotationDeg,
                                                  float intensity);

/// Perspektif kamerayı ayarlar.
PHOTON_C_API int photon_scene_set_camera(PhotonScene* scene,
                                         float ex, float ey, float ez,
                                         float tx, float ty, float tz,
                                         float ux, float uy, float uz,
                                         float fovDeg);

/// Sahneyi render edip 8-bit ton haritalanmış PNG dosyasına yazar.
PHOTON_C_API int photon_render_to_png(PhotonScene* scene, const char* path,
                                      int width, int height, int spp, int maxBounces,
                                      float exposure, int denoise);

/// Sahneyi render edip doğrusal HDR OpenEXR dosyasına yazar.
PHOTON_C_API int photon_render_to_exr(PhotonScene* scene, const char* path,
                                      int width, int height, int spp, int maxBounces,
                                      int denoise);

/// Sahneyi render edip doğrusal HDR float RGB tamponuna (3 * width * height float, satır öncelikli) yazar.
/// @p exposure != 0 ise pozlama ölçeği 2^exposure uygulanır (ton haritalama uygulanmaz).
PHOTON_C_API int photon_render_to_rgb_buffer(PhotonScene* scene,
                                             int width, int height, int spp, int maxBounces,
                                             float exposure, int denoise,
                                             float* outRgb);

#ifdef __cplusplus
}
#endif
