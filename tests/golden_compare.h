// golden_compare.h — Altın görüntü karşılaştırması (test_golden_reference.cpp ve test_hydra.cpp ortak):
// kanal ortalaması oranı ve 8×8 blok göreli farkının medyanı ile %95'liği.
#pragma once

#include <gtest/gtest.h>

#include "core/image/image.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace photon::golden {

struct GoldenCase {
    const char* name;
    int spp;
    double meanTol;     ///< kanal ortalaması göreli toleransı
    double blockMedian; ///< 8×8 blok |göreli fark| medyanı üst sınırı
    double blockP95;    ///< 8×8 blok |göreli fark| %95'lik üst sınırı
    double expectedMean = 1.0; ///< beklenen Photon/Mitsuba ortalama oranı (bilinen model farkı)
};

inline double luminanceMean(const Image& img, int x0, int y0, int w, int h) {
    double s = 0.0;
    for (int y = y0; y < y0 + h; ++y)
        for (int x = x0; x < x0 + w; ++x) {
            const Color3f p = img.getPixel(x, y);
            s += (p.r + p.g + p.b) / 3.0;
        }
    return s / (w * h);
}

/// @p img'i referansla karşılaştırır; sapmalar gtest başarısızlığı olarak raporlanır.
inline void compareToReference(const Image& img, const Image& ref, const GoldenCase& gc, const std::string& label) {
    ASSERT_EQ(img.width(), ref.width());
    ASSERT_EQ(img.height(), ref.height());

    // 1. Kanal ortalamaları.
    double sa[3] = {0, 0, 0}, sr[3] = {0, 0, 0};
    for (int y = 0; y < img.height(); ++y)
        for (int x = 0; x < img.width(); ++x)
            for (int c = 0; c < 3; ++c) {
                sa[c] += img.getPixel(x, y)[c];
                sr[c] += ref.getPixel(x, y)[c];
            }
    for (int c = 0; c < 3; ++c) {
        ASSERT_GT(sr[c], 0.0);
        EXPECT_NEAR(sa[c] / sr[c], gc.expectedMean, gc.meanTol) << label << " kanal " << c;
    }

    // 2. 8×8 blok göreli farkı (neredeyse siyah bloklar hariç).
    constexpr int B = 8;
    std::vector<double> rel;
    double maxRef = 0.0;
    for (int by = 0; by + B <= img.height(); by += B)
        for (int bx = 0; bx + B <= img.width(); bx += B) maxRef = std::max(maxRef, luminanceMean(ref, bx, by, B, B));
    for (int by = 0; by + B <= img.height(); by += B)
        for (int bx = 0; bx + B <= img.width(); bx += B) {
            const double r = luminanceMean(ref, bx, by, B, B);
            if (r < 0.02 * maxRef) continue;
            rel.push_back(std::abs(luminanceMean(img, bx, by, B, B) - r) / r);
        }
    ASSERT_FALSE(rel.empty());
    std::sort(rel.begin(), rel.end());
    const double median = rel[rel.size() / 2];
    const double p95 = rel[std::min(rel.size() - 1, static_cast<size_t>(0.95 * static_cast<double>(rel.size())))];
    EXPECT_LT(median, gc.blockMedian) << label;
    EXPECT_LT(p95, gc.blockP95) << label;
    std::printf("[golden] %s: ortalama oranı %.4f %.4f %.4f, blok medyan %.4f, p95 %.4f\n", label.c_str(),
                sa[0] / sr[0], sa[1] / sr[1], sa[2] / sr[2], median, p95);
}

} // namespace photon::golden
