// delegate_factory.h — RenderDelegate'i motor başlıkları olmadan oluşturur. renderer_plugin.cpp,
// USD 26.11'in retainedDataSource.h'si C++20'de derlenmediği için (bool özelleştirmesinin şablon-kimlikli
// yapıcısı, DR 2237) C++17 ile derlenir ve motorun C++20 başlıklarını içeremez.
#pragma once

#include <pxr/pxr.h>
#include <pxr/imaging/hd/renderDelegate.h>

namespace photon::hydra {

/// @p settings boşsa varsayılan ayarlar.
pxr::HdRenderDelegate* createRenderDelegate(const pxr::HdRenderSettingsMap* settings);

} // namespace photon::hydra
