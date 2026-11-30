// tokens.h — hdPhoton'un kendi render ayarı anahtarları (Hydra'nın standart anahtarlarına ek).
#pragma once

#include <pxr/pxr.h>
#include <pxr/base/tf/token.h>

namespace photon::hydra {

struct SettingsTokens {
    const pxr::TfToken maxBounces{"photon:maxBounces"};
    const pxr::TfToken lightsVisibleToCamera{"photon:lightsVisibleToCamera"};
    const pxr::TfToken timeLimit{"photon:timeLimit"};
    const pxr::TfToken device{"photon:device"};
    const pxr::TfToken pixelFilter{"photon:pixelFilter"};
    const pxr::TfToken pixelFilterWidth{"photon:pixelFilterWidth"};
};

inline const SettingsTokens& settingsTokens() {
    static const SettingsTokens t;
    return t;
}

} // namespace photon::hydra
