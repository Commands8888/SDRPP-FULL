#include <cassert>
#include <cmath>
#include <cstdio>
#include <limits>

#include <gui/widgets/waterfall_zoom_policy.h>

int main() {
    using waterfall_zoom_policy::colorIndex;
    using waterfall_zoom_policy::resampleMax;

    {
        const float input[] = { 1, 2, 3, 4, 5, 6, 7, 8 };
        float output[4] = {};
        resampleMax(0, 8, 8, 4, input, output);
        const float expected[] = { 2, 4, 6, 8 };
        for (int i = 0; i < 4; ++i) { assert(output[i] == expected[i]); }
    }
    {
        const float input[] = { 1, 10, 2, 3, 4 };
        float output[3] = {};
        // Preserve the existing overlapping max-pool envelope at fractional zoom ratios.
        resampleMax(0, 5, 5, 3, input, output);
        const float expected[] = { 10, 10, 4 };
        for (int i = 0; i < 3; ++i) { assert(output[i] == expected[i]); }
    }
    {
        const float input[] = { 1, 10, 20 };
        float output[12] = {};
        // Preserve the original float stepping at sub-bin zoom ratios.
        resampleMax(1, 2, 3, 12, input, output);
        for (int i = 0; i < 7; ++i) { assert(output[i] == 10.0f); }
        for (int i = 7; i < 12; ++i) { assert(output[i] == 20.0f); }
    }
    {
        const float input[] = { 1, 2, 3, 4 };
        float output[8] = {};
        resampleMax(0, 4, 4, 8, input, output);
        const float expected[] = { 1, 1, 2, 2, 3, 3, 4, 4 };
        for (int i = 0; i < 8; ++i) { assert(output[i] == expected[i]); }
    }
    {
        const float input[] = { 1, 2, 3, 4, 5, 6, 7, 8 };
        float output[4] = {};
        resampleMax(6, 3, 8, 4, input, output);
        const float expected[] = { 7, 7, 8, 8 };
        for (int i = 0; i < 4; ++i) { assert(output[i] == expected[i]); }
    }
    {
        const float input[] = { 1, 2, 3, 4, 5, 6, 7, 8 };
        float output[4] = {};
        resampleMax(-3, 4, 8, 4, input, output);
        const float expected[] = { 1, 2, 3, 4 };
        for (int i = 0; i < 4; ++i) { assert(output[i] == expected[i]); }
    }
    {
        const float nan = std::numeric_limits<float>::quiet_NaN();
        const float inf = std::numeric_limits<float>::infinity();
        const float input[] = { nan, inf, 4.0f, -inf, 2.0f };
        float output[1] = {};
        resampleMax(0, 5, 5, 1, input, output);
        assert(output[0] == 4.0f);
        resampleMax(0, 2, 5, 1, input, output);
        assert(output[0] == waterfall_zoom_policy::EMPTY_SAMPLE);
    }
    {
        constexpr int resolution = 1000000;
        assert(colorIndex(-70.0f, -70.0f, 0.0f, resolution) == 0);
        assert(colorIndex(0.0f, -70.0f, 0.0f, resolution) == resolution - 1);
        assert(colorIndex(10.0f, -70.0f, 0.0f, resolution) == resolution - 1);
        assert(colorIndex(-100.0f, -70.0f, 0.0f, resolution) == 0);
        assert(colorIndex(std::numeric_limits<float>::quiet_NaN(), -70.0f, 0.0f, resolution) == 0);
        assert(colorIndex(0.0f, 1.0f, 1.0f, resolution) == 0);
    }
    {
        float output[3] = {};
        resampleMax(12, 4, 8, 3, nullptr, output);
        for (float value : output) { assert(value == waterfall_zoom_policy::EMPTY_SAMPLE); }
    }

    std::puts("OK: bounded max-pooling, zoom edges and finite palette indexing");
    return 0;
}
