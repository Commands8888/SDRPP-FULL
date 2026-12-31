#include <cassert>
#include <cmath>
#include <cstdio>

#include <gui/widgets/waterfall_transition_policy.h>

int main() {
    using namespace waterfall_transition_policy;

    assert(smoothstep(-1.0f) == 0.0f);
    assert(smoothstep(0.0f) == 0.0f);
    assert(std::abs(smoothstep(0.5f) - 0.5f) < 0.0001f);
    assert(smoothstep(1.0f) == 1.0f);
    assert(smoothstep(2.0f) == 1.0f);

    float previous = 0.0f;
    for (int i = 1; i <= 100; ++i) {
        const float current = smoothstep((float)i / 100.0f);
        assert(current >= previous);
        previous = current;
    }

    assert(blend(-100.0f, 0.0f, 0.0f) == -100.0f);
    assert(blend(-100.0f, 0.0f, 0.5f) == -50.0f);
    assert(blend(-100.0f, 0.0f, 1.0f) == 0.0f);

    assert(durationForViewChange(false) == WATERFALL_TRANSITION_MS);
    assert(durationForViewChange(true) == WATERFALL_ZOOM_TRANSITION_MS);
    assert(WATERFALL_ZOOM_TRANSITION_MS == 360);

    std::puts("OK: eased Waterfall zoom crossfade and FFT trace interpolation");
    return 0;
}
