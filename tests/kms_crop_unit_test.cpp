/*
 * Host unit tests for KmsCropUtils (ComputeKmsContentRect)
 */
#include <cassert>
#include <cmath>
#include <cstdio>

#include "../src/UserlandServer/KmsCropUtils.h"

static bool approx(double a, double b, double eps = 1e-4) {
    return std::fabs(a - b) < eps;
}

int main() {
    // 1. 16:9 logical BScreen (2560x1440) inside 16:10 KMS scanout (2560x1600)
    // Expect 5% top and 5% bottom letterbox crop (y=0.05, h=0.90)
    {
        NormalizedRect r = ComputeKmsContentRect(2560, 1440, 2560, 1600);
        assert(!r.IsFullFrame());
        assert(approx(r.x, 0.0));
        assert(approx(r.y, 0.05));
        assert(approx(r.w, 1.0));
        assert(approx(r.h, 0.90));
        // Scaled onto 1920x1072 canvas -> top bar ~53.6px, content height ~964.8px
        assert(approx(r.y * 1072.0, 53.6, 0.1));
        assert(approx(r.h * 1072.0, 964.8, 0.1));
    }

    // 2. 16:9 (1920x1080) inside 16:10 (1920x1200) -> identical normalized crop
    {
        NormalizedRect r = ComputeKmsContentRect(1920, 1080, 1920, 1200);
        assert(!r.IsFullFrame());
        assert(approx(r.x, 0.0));
        assert(approx(r.y, 0.05));
        assert(approx(r.w, 1.0));
        assert(approx(r.h, 0.90));
    }

    // 3. 4:3 logical BScreen (1024x768) inside 16:9 KMS scanout (1920x1080)
    // Expect 12.5% left and 12.5% right pillarbox crop (x=0.125, w=0.75)
    {
        NormalizedRect r = ComputeKmsContentRect(1024, 768, 1920, 1080);
        assert(!r.IsFullFrame());
        assert(approx(r.x, 0.125));
        assert(approx(r.y, 0.0));
        assert(approx(r.w, 0.75));
        assert(approx(r.h, 1.0));
    }

    // 4. Matching aspect ratios -> full frame (no crop)
    {
        NormalizedRect r = ComputeKmsContentRect(1920, 1080, 2560, 1440);
        assert(r.IsFullFrame());
        assert(approx(r.x, 0.0) && approx(r.y, 0.0) && approx(r.w, 1.0) && approx(r.h, 1.0));
    }

    // 5. Nearly matching aspect ratios within 0.5% tolerance (1366x768 vs 1920x1080)
    {
        NormalizedRect r = ComputeKmsContentRect(1366, 768, 1920, 1080);
        assert(r.IsFullFrame());
    }

    // 6. Invalid / zero / negative dimensions -> full frame fallback
    {
        assert(ComputeKmsContentRect(0, 1080, 1920, 1200).IsFullFrame());
        assert(ComputeKmsContentRect(1920, 0, 1920, 1200).IsFullFrame());
        assert(ComputeKmsContentRect(1920, 1080, 0, 1200).IsFullFrame());
        assert(ComputeKmsContentRect(1920, 1080, 1920, -1).IsFullFrame());
    }

    printf("[PASS] kms_crop_unit_test\n");
    return 0;
}
