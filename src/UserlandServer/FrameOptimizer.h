#ifndef FRAME_OPTIMIZER_H
#define FRAME_OPTIMIZER_H

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

// Detects byte-exact framebuffer changes row-by-row (ignoring stride padding).
// Allows skipping RGB->YUV420 conversion, video encoding, and network sends
// whenever the captured desktop is identical to the previous encoded frame.
class FrameChangeDetector {
public:
    FrameChangeDetector()
        : fWidth(0), fHeight(0), fHasPrev(false) {}

    void Reset() {
        fHasPrev = false;
    }

    bool HasChangedAndUpdate(const uint8_t *bits, int32_t width, int32_t height,
                             int32_t stride, bool forceUpdate) {
        if (!bits || width <= 0 || height <= 0)
            return true;

        const size_t rowBytes = static_cast<size_t>(width) * 4U;
        if (stride < static_cast<int32_t>(rowBytes))
            return true;

        const size_t totalBytes = rowBytes * static_cast<size_t>(height);
        const bool dimChanged = (!fHasPrev || width != fWidth || height != fHeight
                                 || fPrevFrame.size() != totalBytes);

        if (dimChanged || forceUpdate) {
            fWidth = width;
            fHeight = height;
            fPrevFrame.resize(totalBytes);
            _CopyRows(bits, stride, rowBytes, 0, height);
            fHasPrev = true;
            return true;
        }

        const size_t strideU = static_cast<size_t>(stride);
        if (strideU == rowBytes) {
            if (memcmp(fPrevFrame.data(), bits, totalBytes) == 0)
                return false;
            memcpy(fPrevFrame.data(), bits, totalBytes);
            return true;
        }

        for (int32_t y = 0; y < height; y++) {
            const uint8_t *srcRow = bits + static_cast<size_t>(y) * strideU;
            uint8_t *dstRow = fPrevFrame.data() + static_cast<size_t>(y) * rowBytes;
            if (memcmp(dstRow, srcRow, rowBytes) != 0) {
                _CopyRows(bits, stride, rowBytes, y, height);
                return true;
            }
        }

        return false;
    }

private:
    void _CopyRows(const uint8_t *bits, int32_t stride, size_t rowBytes,
                   int32_t startY, int32_t height) {
        const size_t strideU = static_cast<size_t>(stride);
        if (strideU == rowBytes) {
            const size_t offset = static_cast<size_t>(startY) * rowBytes;
            const size_t bytes = static_cast<size_t>(height - startY) * rowBytes;
            memcpy(fPrevFrame.data() + offset, bits + offset, bytes);
            return;
        }
        for (int32_t y = startY; y < height; y++) {
            memcpy(fPrevFrame.data() + static_cast<size_t>(y) * rowBytes,
                   bits + static_cast<size_t>(y) * strideU,
                   rowBytes);
        }
    }

    std::vector<uint8_t> fPrevFrame;
    int32_t fWidth;
    int32_t fHeight;
    bool fHasPrev;
};

// Adaptive capture pacer: runs at full requested FPS while the screen is
// changing or input is active, then smoothly backs off up to 250ms (4 FPS)
// when the desktop is completely static to cut app_server ReadBitmap CPU.
class AdaptiveFramePacer {
public:
    static constexpr int64_t kMaxIdleWaitUs = 250000; // 4 FPS idle floor

    AdaptiveFramePacer()
        : fIdleFrames(0), fIdleBackedOff(false) {}

    void Reset() {
        fIdleFrames = 0;
        fIdleBackedOff = false;
    }

    void OnInputActivity() {
        fIdleFrames = 0;
        fIdleBackedOff = false;
    }

    bool IsIdleBackedOff() const {
        return fIdleBackedOff;
    }

    int64_t NextWaitUs(bool lastFrameChanged, int64_t baseFrameWaitUs) {
        if (baseFrameWaitUs < 1000)
            baseFrameWaitUs = 1000;

        if (lastFrameChanged) {
            fIdleFrames = 0;
            fIdleBackedOff = false;
            return baseFrameWaitUs;
        }

        fIdleFrames++;

        // Approximate ~0.5s and ~1.5s thresholds in frames
        const int32_t approxFps = static_cast<int32_t>(1000000 / baseFrameWaitUs);
        const int32_t tier1Frames = (approxFps / 2) > 5 ? (approxFps / 2) : 5;
        const int32_t tier2Frames = tier1Frames * 3;

        if (fIdleFrames < tier1Frames) {
            fIdleBackedOff = false;
            return baseFrameWaitUs;
        }

        fIdleBackedOff = true;
        int64_t targetWait = baseFrameWaitUs;
        if (fIdleFrames < tier2Frames) {
            targetWait = baseFrameWaitUs * 2;
            if (targetWait > kMaxIdleWaitUs && baseFrameWaitUs < kMaxIdleWaitUs)
                targetWait = kMaxIdleWaitUs;
        } else {
            targetWait = (baseFrameWaitUs > kMaxIdleWaitUs) ? baseFrameWaitUs : kMaxIdleWaitUs;
        }
        return targetWait;
    }

private:
    int32_t fIdleFrames;
    bool fIdleBackedOff;
};

#endif // FRAME_OPTIMIZER_H
