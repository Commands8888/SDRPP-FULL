#pragma once

#include <algorithm>

namespace waterfall_transition_policy {

constexpr int WATERFALL_TRANSITION_MS = 180;
constexpr int WATERFALL_ZOOM_TRANSITION_MS = 360;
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

} // namespace waterfall_transition_policy
