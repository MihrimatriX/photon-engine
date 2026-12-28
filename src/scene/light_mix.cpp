// light_mix.cpp — Işık karışımının kanalları, nötr sahne kopyası ve kazançların ışıklara işlenmesi.
#include "scene/light_mix.h"

#include <algorithm>

namespace photon {

namespace {

bool isOne(const Color3f& c) { return c.r == 1.0f && c.g == 1.0f && c.b == 1.0f; }

} // namespace

std::vector<LightMixChannel> lightMixChannels(const std::vector<LightDesc>& lights, const EnvironmentDesc& env) {
    std::vector<LightMixChannel> out;
    if (env.intensity > 0.0f) {
        LightMixChannel ch;
        ch.name = "Ortam";
        ch.group = "Env";
        ch.environment = true;
        out.push_back(std::move(ch));
    }
    const size_t firstLight = out.size();
    for (int i = 0; i < static_cast<int>(lights.size()); ++i) {
        const LightDesc& l = lights[static_cast<size_t>(i)];
        if (!l.enabled || l.intensity <= 0.0f) continue;
        if (!l.lightGroup.empty()) {
            const auto it = std::find_if(out.begin() + static_cast<std::ptrdiff_t>(firstLight), out.end(), [&](const LightMixChannel& c) {
                return !c.lights.empty() && lights[static_cast<size_t>(c.lights.front())].lightGroup == l.lightGroup;
            });
            if (it != out.end()) {
                it->lights.push_back(i);
                continue;
            }
        }
        if (static_cast<int>(out.size()) >= kMaxLightMixChannels) {
            out.back().lights.push_back(i);
            out.back().name = "Kalan ışıklar";
            continue;
        }
        LightMixChannel ch;
        ch.name = l.lightGroup.empty() ? l.name : l.lightGroup;
        ch.group = "Mix" + std::to_string(i); // ışık adları tekrarlanabilir; grup adı tek olmalı
        ch.lights.push_back(i);
        out.push_back(std::move(ch));
    }
    return out;
}

float lightMixGain(const LightMixChannel& ch, const std::vector<LightDesc>& lights, const EnvironmentDesc& env) {
    if (ch.environment) return env.mixGain;
    return ch.lights.empty() ? 1.0f : lights[static_cast<size_t>(ch.lights.front())].mixGain;
}

Color3f lightMixTint(const LightMixChannel& ch, const std::vector<LightDesc>& lights) {
    return ch.lights.empty() ? Color3f(1.0f) : lights[static_cast<size_t>(ch.lights.front())].mixTint;
}

void setLightMixGain(const LightMixChannel& ch, float gain, std::vector<LightDesc>& lights, EnvironmentDesc& env) {
    gain = std::max(0.0f, gain);
    if (ch.environment) env.mixGain = gain;
    for (int i : ch.lights) lights[static_cast<size_t>(i)].mixGain = gain;
}

void setLightMixTint(const LightMixChannel& ch, const Color3f& tint, std::vector<LightDesc>& lights) {
    for (int i : ch.lights) lights[static_cast<size_t>(i)].mixTint = tint;
}

LightMixScene lightMixScene(const std::vector<LightDesc>& lights, const EnvironmentDesc& env) {
    LightMixScene s{lights, env, {"Default"}};
    for (const LightMixChannel& ch : lightMixChannels(lights, env)) {
        s.groups.push_back(ch.group);
        for (int i : ch.lights) s.lights[static_cast<size_t>(i)].lightGroup = ch.group;
    }
    resetLightMix(s.lights, s.environment);
    return s;
}

std::vector<Color3f> lightMixGains(const std::vector<LightMixChannel>& channels, const std::vector<LightDesc>& lights,
                                   const EnvironmentDesc& env, int solo) {
    std::vector<Color3f> out{Color3f(solo >= 0 ? 0.0f : 1.0f)};
    for (int c = 0; c < static_cast<int>(channels.size()); ++c) {
        const LightMixChannel& ch = channels[static_cast<size_t>(c)];
        // Solo, kısılmış ışığı da duyurmaz: kanal kendi kazancıyla görünür (0 ise 1 ile).
        const float g = lightMixGain(ch, lights, env);
        const Color3f k = lightMixTint(ch, lights) * (solo == c && g <= 0.0f ? 1.0f : g);
        out.push_back(solo >= 0 && solo != c ? Color3f(0.0f) : k);
    }
    return out;
}

bool lightMixActive(const std::vector<LightDesc>& lights, const EnvironmentDesc& env) {
    return env.mixGain != 1.0f || std::any_of(lights.begin(), lights.end(), [](const LightDesc& l) {
               return l.mixGain != 1.0f || !isOne(l.mixTint);
           });
}

void resetLightMix(std::vector<LightDesc>& lights, EnvironmentDesc& env) {
    env.mixGain = 1.0f;
    for (LightDesc& l : lights) {
        l.mixGain = 1.0f;
        l.mixTint = Color3f(1.0f);
    }
}

void bakeLightMix(std::vector<LightDesc>& lights, EnvironmentDesc& env) {
    env.intensity *= env.mixGain;
    for (LightDesc& l : lights) {
        if (l.mixGain <= 0.0f) l.enabled = false;
        else l.intensity *= l.mixGain;
        if (isOne(l.mixTint)) continue;
        // Kelvin'li ışığın boyanmış rengi artık bir sıcaklık değildir: serbest renge döner.
        l.color = (l.temperatureK > 0.0f ? temperatureColor(l.temperatureK) : l.color) * l.mixTint;
        l.temperatureK = 0.0f;
    }
    resetLightMix(lights, env);
}

} // namespace photon
