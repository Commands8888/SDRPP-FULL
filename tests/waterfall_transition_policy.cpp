#include <cassert>
#include <cmath>
#include <cstdio>
#include <limits>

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
    assert(WATERFALL_ZOOM_TRANSITION_MS == WATERFALL_TRANSITION_MS);

    const View midpoint = interpolateView(10.0, -2.0, 2.0, 6.0, 0.5);
    assert(std::abs(midpoint.bandwidth - 6.0) < 0.0001);
    assert(std::abs(midpoint.offset - 2.0) < 0.0001);
    const View start = interpolateView(10.0, -2.0, 2.0, 6.0, 0.0);
    assert(std::abs(start.bandwidth - 10.0) < 0.0001);
    assert(std::abs(start.offset + 2.0) < 0.0001);
    const View finish = interpolateView(10.0, -2.0, 2.0, 6.0, 1.0);
    assert(std::abs(finish.bandwidth - 2.0) < 0.0001);
    assert(std::abs(finish.offset - 6.0) < 0.0001);

    const UvRange unchanged = textureUvRange(10.0, 0.0, 10.0, 0.0);
    assert(std::abs(unchanged.minimum - 0.0f) < 0.0001f);
    assert(std::abs(unchanged.maximum - 1.0f) < 0.0001f);
    const UvRange zoomIn = textureUvRange(10.0, 0.0, 5.0, 0.0);
    assert(std::abs(zoomIn.minimum - 0.25f) < 0.0001f);
    assert(std::abs(zoomIn.maximum - 0.75f) < 0.0001f);
    const UvRange zoomOut = textureUvRange(10.0, 0.0, 20.0, 0.0);
    assert(std::abs(zoomOut.minimum + 0.5f) < 0.0001f);
    assert(std::abs(zoomOut.maximum - 1.5f) < 0.0001f);
    const UvRange pan = textureUvRange(10.0, 0.0, 10.0, 2.0);
    assert(std::abs(pan.minimum - 0.2f) < 0.0001f);
    assert(std::abs(pan.maximum - 1.2f) < 0.0001f);
    const UvRange invalid = textureUvRange(
        std::numeric_limits<double>::infinity(), 0.0, 10.0, 0.0);
    assert(invalid.minimum == 0.0f && invalid.maximum == 1.0f);

    std::puts("OK: smooth Waterfall view interpolation and texture UV mapping");
    return 0;
}
