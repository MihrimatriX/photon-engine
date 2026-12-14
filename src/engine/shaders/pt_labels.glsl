// pt_labels.glsl — Etiket/çıkartma (Label/Decal) izdüşümü (düzlemsel, silindirik, küresel) ve
// stokastik "over" katmanlaması. CPU materials/labeled_material.cpp'nin GLSL karşılığı.
// Doğrudan SSBO okuma ile düşük register baskısı hedeflenir.

float labelHashPoint(vec3 p) {
    uint h = floatBitsToUint(p.x) * 0x9E3779B1u;
    h ^= floatBitsToUint(p.y) + 0x7F4A7C15u + (h << 6u) + (h >> 2u);
    h ^= floatBitsToUint(p.z) + 0x94D049BBu + (h << 6u) + (h >> 2u);
    h ^= h >> 16u;
    h *= 0x85EBCA6Bu;
    h ^= h >> 13u;
    h *= 0xC2B2AE35u;
    h ^= h >> 16u;
    return float(h >> 8u) * (1.0 / 16777216.0);
}

float labelCoverage(uint idx, vec3 p, vec3 ng, vec3 n, out vec2 uvOut) {
    uvOut = vec2(0.0);
    uint flags = floatBitsToUint(labels[idx].rightU_flags.w);
    uint mode = flags & 3u;
    bool flip = (flags & 4u) != 0u;
    bool twoSided = (flags & 8u) != 0u;
    vec3 geomN = dot(ng, ng) > 0.0 ? ng : n;

    float s = 0.0;
    float t = 0.0;
    if (mode == 0u) {
        vec3 d = p - labels[idx].origin_width.xyz;
        s = dot(d, labels[idx].axisU_height.xyz) + 0.5;
        t = dot(d, labels[idx].axisV_radius.xyz) + 0.5;
        if (!(s >= 0.0 && s <= 1.0 && t >= 0.0 && t <= 1.0)) return 0.0;
        if (abs(dot(d, labels[idx].normal_opacity.xyz)) > 1.0) return 0.0;
        if (!twoSided && dot(geomN, labels[idx].normal_opacity.xyz) <= 0.0) return 0.0;
    } else {
        float wRadius = labels[idx].axisV_radius.w;
        vec3 rightU = labels[idx].rightU_flags.xyz;
        vec3 upU = labels[idx].upU_rough.xyz;
        vec3 normU = labels[idx].normU_tex.xyz;
        vec3 q = p - (labels[idx].origin_width.xyz - normU * wRadius);
        float qr = dot(q, rightU);
        float qn = dot(q, normU);
        float qu = dot(q, upU);
        if (mode == 1u) {
            float rho = sqrt(qr * qr + qn * qn);
            if (rho < 1e-6 || abs(rho - wRadius) > wRadius * 0.85) return 0.0;
            s = (wRadius * atan(qr, qn)) / labels[idx].origin_width.w + 0.5;
            t = qu / labels[idx].axisU_height.w + 0.5;
            if (!(s >= 0.0 && s <= 1.0 && t >= 0.0 && t <= 1.0)) return 0.0;
            if (!twoSided && dot(geomN, rightU * qr + normU * qn) <= 0.0) return 0.0;
        } else {
            float rLen = length(q);
            if (rLen < 1e-6 || abs(rLen - wRadius) > wRadius * 0.85) return 0.0;
            s = (wRadius * atan(qr, qn)) / labels[idx].origin_width.w + 0.5;
            t = (wRadius * asin(clamp(qu / rLen, -1.0, 1.0))) / labels[idx].axisU_height.w + 0.5;
            if (!(s >= 0.0 && s <= 1.0 && t >= 0.0 && t <= 1.0)) return 0.0;
            if (!twoSided && dot(geomN, q) <= 0.0) return 0.0;
        }
    }

    vec2 uv = vec2(flip ? (1.0 - s) : s, 1.0 - t);
    vec2 halfTex = labels[idx].surf_halfTex.zw;
    uv = clamp(uv, halfTex, vec2(1.0) - halfTex);
    float a = labels[idx].normal_opacity.w;
    uint texPack = floatBitsToUint(labels[idx].normU_tex.w);
    int alphaTex = int((texPack >> 16u) & 0xFFFFu) - 1;
    if (alphaTex >= 0) {
        a *= clamp(sampleTexture(alphaTex, uv).r, 0.0, 1.0);
    }
    uvOut = uv;
    return a;
}

bool tryResolveLabel(uint firstLabel, uint labelCount, SurfHit sh, inout ResolvedMat rm) {
    float xi = -1.0;
    float remaining = 1.0;
    for (int k = int(labelCount) - 1; k >= 0; --k) {
        uint idx = firstLabel + uint(k);
        vec2 uv;
        float a = labelCoverage(idx, sh.p, sh.ng, sh.n, uv);
        if (a <= 0.0) continue;
        bool take = a >= 1.0;
        if (!take) {
            if (xi < 0.0) xi = labelHashPoint(sh.p);
            float w = a * remaining;
            take = xi < w;
            if (!take) {
                xi -= w;
                remaining -= w;
            }
        }
        if (take) {
            uint texPack = floatBitsToUint(labels[idx].normU_tex.w);
            int colorTex = int(texPack & 0xFFFFu) - 1;
            rm.type = 0u;
            rm.baseColor = (colorTex >= 0) ? sampleTexture(colorTex, uv).rgb : vec3(1.0);
            rm.metallic = labels[idx].surf_halfTex.x;
            rm.roughness = labels[idx].upU_rough.w;
            rm.specular = labels[idx].surf_halfTex.y;
            rm.ior = 1.5;
            rm.specTrans = 0.0;
            rm.coat = 0.0;
            rm.coatRough = 0.0;
            rm.coatIor = 1.5;
            rm.coatTint = vec3(1.0);
            rm.sheen = 0.0;
            rm.sheenColor = vec3(0.0);
            rm.emission = vec3(0.0);
            rm.opacity = 1.0;
            rm.thinWalled = false;
            rm.edgeTint = vec3(1.0);
            rm.diffuseRoughness = 0.0;
            rm.sheenRoughness = 0.5;
            rm.diffuseTransmission = 0.0;
            rm.customSheenColor = false;
            rm.anisotropy = 0.0;
            rm.thinFilmThickness = 0.0;
            rm.thinFilmIor = 1.5;
            rm.subsurface = 0.0;
            rm.inFlake = false;
            rm.flakeNormal = sh.n;
            return true;
        }
    }
    return false;
}
