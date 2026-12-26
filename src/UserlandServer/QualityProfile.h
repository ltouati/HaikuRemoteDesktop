/*
 * QualityProfile.h
 * Quality presets, manual bitrate override, and RTT congestion bounds.
 */
#ifndef QUALITY_PROFILE_H
#define QUALITY_PROFILE_H

#include <stdint.h>
#include <string.h>

enum QualityPreset {
    QUALITY_LOW      = 0,
    QUALITY_BALANCED = 1,
    QUALITY_SHARP    = 2
};

struct QualityState {
    QualityPreset preset = QUALITY_BALANCED;
    int32_t currentBitrateKbps = 4000;
    int32_t manualBitrateKbps = 0; // 0 = auto RTT adaptation

    static constexpr int32_t kAbsMinKbps = 250;
    static constexpr int32_t kAbsMaxKbps = 30000;

    int32_t DefaultBitrateKbps() const {
        switch (preset) {
            case QUALITY_SHARP:    return 12000;
            case QUALITY_LOW:      return 1200;
            case QUALITY_BALANCED:
            default:               return 4000;
        }
    }

    int32_t MinBitrateKbps() const {
        switch (preset) {
            case QUALITY_SHARP:    return 2000;
            case QUALITY_LOW:      return 300;
            case QUALITY_BALANCED:
            default:               return 800;
        }
    }

    int32_t MaxBitrateKbps() const {
        switch (preset) {
            case QUALITY_SHARP:    return 25000;
            case QUALITY_LOW:      return 4000;
            case QUALITY_BALANCED:
            default:               return 12000;
        }
    }

    bool IsManual() const {
        return manualBitrateKbps > 0;
    }

    int32_t EffectiveBitrateKbps() const {
        return IsManual() ? manualBitrateKbps : currentBitrateKbps;
    }

    void SetPreset(const char *name) {
        if (name && strcmp(name, "sharp") == 0) {
            preset = QUALITY_SHARP;
        } else if (name && strcmp(name, "low") == 0) {
            preset = QUALITY_LOW;
        } else {
            preset = QUALITY_BALANCED;
        }
        currentBitrateKbps = DefaultBitrateKbps();
    }

    const char *PresetName() const {
        switch (preset) {
            case QUALITY_SHARP:    return "sharp";
            case QUALITY_LOW:      return "low";
            case QUALITY_BALANCED:
            default:               return "balanced";
        }
    }

    void SetManualBitrate(int32_t kbps) {
        if (kbps <= 0) {
            manualBitrateKbps = 0;
            currentBitrateKbps = DefaultBitrateKbps();
            return;
        }
        if (kbps < kAbsMinKbps) kbps = kAbsMinKbps;
        if (kbps > kAbsMaxKbps) kbps = kAbsMaxKbps;
        manualBitrateKbps = kbps;
    }

    int32_t AdaptForRtt(int32_t rttMs) {
        if (IsManual()) return manualBitrateKbps;
        if (rttMs < 0) return currentBitrateKbps;

        int32_t minB = MinBitrateKbps();
        int32_t maxB = MaxBitrateKbps();
        int32_t next = currentBitrateKbps;

        if (rttMs > 150) {
            next = (int32_t)(currentBitrateKbps * 0.8);
            if (next < minB) next = minB;
        } else if (rttMs < 50) {
            next = (int32_t)(currentBitrateKbps * 1.05);
            if (next == currentBitrateKbps && next < maxB) next += 100;
            if (next > maxB) next = maxB;
        }

        currentBitrateKbps = next;
        return currentBitrateKbps;
    }
};

#endif // QUALITY_PROFILE_H
