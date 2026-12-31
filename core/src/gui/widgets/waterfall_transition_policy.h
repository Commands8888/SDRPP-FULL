#pragma once

#include <algorithm>

namespace waterfall_transition_policy {

constexpr int WATERFALL_TRANSITION_MS = 180;
constexpr int FFT_TRANSITION_MS = 140;

inline float smoothstep(float progress) {
    const float t = std::clamp(progress, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

inline float blend(float from, float to, float alpha) {
    const float t = std::clamp(alpha, 0.0f, 1.0f);
    return from + ((to - from) * t);
}

} // namespace waterfall_transition_policy
