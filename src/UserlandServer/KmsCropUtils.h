/*
 * KmsCropUtils.h
 * Computes the active Haiku BScreen sub-rectangle inside a KMS physical scanout
 * when the logical BScreen aspect ratio differs from the physical scanout aspect
 * ratio (e.g. a 16:9 BScreen letterboxed inside a 16:10 eDP panel).
 */
#ifndef KMS_CROP_UTILS_H
#define KMS_CROP_UTILS_H

#include <cmath>
#include <cstdint>

struct NormalizedRect {
    double x;
    double y;
    double w;
    double h;

    bool IsFullFrame(double eps = 1e-4) const {
        return std::fabs(x) < eps && std::fabs(y) < eps
            && std::fabs(w - 1.0) < eps && std::fabs(h - 1.0) < eps;
    }
};

inline NormalizedRect
ComputeKmsContentRect(int32_t screenWidth, int32_t screenHeight,
                      int32_t scanoutWidth, int32_t scanoutHeight) {
    const NormalizedRect full = {0.0, 0.0, 1.0, 1.0};
    if (screenWidth <= 0 || screenHeight <= 0 ||
        scanoutWidth <= 0 || scanoutHeight <= 0) {
        return full;
    }

    const double screenAspect = (double)screenWidth / (double)screenHeight;
    const double scanoutAspect = (double)scanoutWidth / (double)scanoutHeight;
    const double relDiff = std::fabs(screenAspect - scanoutAspect) / scanoutAspect;
    if (relDiff < 0.005) {
        return full;
    }

    if (screenAspect > scanoutAspect) {
        // Wider logical screen centered inside taller physical scanout (top/bottom black bars)
        const double h = scanoutAspect / screenAspect;
        const double y = (1.0 - h) * 0.5;
        return {0.0, y, 1.0, h};
    } else {
        // Taller logical screen centered inside wider physical scanout (left/right black bars)
        const double w = screenAspect / scanoutAspect;
        const double x = (1.0 - w) * 0.5;
        return {x, 0.0, w, 1.0};
    }
}

#endif // KMS_CROP_UTILS_H
