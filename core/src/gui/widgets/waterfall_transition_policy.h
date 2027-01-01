#pragma once

#include <algorithm>
#include <cmath>

namespace waterfall_transition_policy {

constexpr int WATERFALL_TRANSITION_MS = 180;
constexpr int WATERFALL_ZOOM_TRANSITION_MS = 180;
constexpr int FFT_TRANSITION_MS = 140;

inline int durationForViewChange(bool viewChanged) {
    return viewChanged ? WATERFALL_ZOOM_TRANSITION_MS : WATERFALL_TRANSITION_MS;
}

inline float smoothstep(float progress) {
    const float t = std::clamp(progress, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

inline float blend(float from, float to, float alpha) {
    const float t = std::clamp(alpha, 0.0f, 1.0f);
    return from + ((to - from) * t);
}

struct View {
    double bandwidth;
    double offset;
};

struct UvRange {
    float minimum;
    float maximum;
};

inline View interpolateView(double fromBandwidth, double fromOffset,
                            double toBandwidth, double toOffset, double progress) {
    const double t = (double)smoothstep((float)progress);
    return {
        fromBandwidth + ((toBandwidth - fromBandwidth) * t),
        fromOffset + ((toOffset - fromOffset) * t)
    };
}

inline UvRange textureUvRange(double sourceBandwidth, double sourceOffset,
                              double displayBandwidth, double displayOffset) {
    if (!std::isfinite(sourceBandwidth) || !std::isfinite(sourceOffset)
        || !std::isfinite(displayBandwidth) || !std::isfinite(displayOffset)
        || sourceBandwidth <= 0.0 || displayBandwidth <= 0.0) {
        return { 0.0f, 1.0f };
    }
    const double sourceLow = sourceOffset - (sourceBandwidth / 2.0);
    const double displayLow = displayOffset - (displayBandwidth / 2.0);
    const double displayHigh = displayOffset + (displayBandwidth / 2.0);
    return {
        (float)((displayLow - sourceLow) / sourceBandwidth),
        (float)((displayHigh - sourceLow) / sourceBandwidth)
    };
}

} // namespace waterfall_transition_policy
