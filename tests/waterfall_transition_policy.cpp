#include <algorithm>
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
    assert(WATERFALL_ZOOM_TRANSITION_MS == 150);
    assert(WATERFALL_ZOOM_TRANSITION_MS < WATERFALL_TRANSITION_MS);
    assert(FFT_TRANSITION_MS == WATERFALL_ZOOM_TRANSITION_MS);

    // Center tuning publishes its final view offset directly, without an
    // intermediate edge offset. Keep clamping identical to ordinary view pans.
    assert(clampViewOffset(0.0, 200000.0, 8000000.0) == 0.0);
    assert(clampViewOffset(1000000.0, 200000.0, 8000000.0) == 1000000.0);
    assert(clampViewOffset(4000000.0, 200000.0, 8000000.0) == 3900000.0);
    assert(clampViewOffset(-4000000.0, 200000.0, 8000000.0) == -3900000.0);
    assert(clampViewOffset(100.0, 8000000.0, 8000000.0) == 0.0);
    assert(clampViewOffset(100.0, 9000000.0, 8000000.0) == 0.0);
    assert(clampViewOffset(std::numeric_limits<double>::quiet_NaN(),
                           200000.0, 8000000.0) == 0.0);

    // While a new view is waiting for the quiet period, continue producing FFT
    // rows in the committed texture mapping. After the view is committed, use
    // the requested mapping; a deferred request stays on the active mapping.
    assert(shouldUseCommittedView(false, true, 20.0, 4.0, 10.0, 0.0));
    assert(!shouldUseCommittedView(false, true, 20.0, 4.0, 20.0, 4.0));
    assert(!shouldUseCommittedView(false, false, 20.0, 4.0, 10.0, 0.0));
    assert(shouldUseCommittedView(true, true, 20.0, 4.0, 20.0, 4.0));
    assert(sameView(20.0, 4.0, 20.0, 4.0));
    assert(!sameView(20.0, 4.0, 20.0, 4.0001));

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

    const TextureCoverage unchangedCoverage = textureCoverage(10.0, 0.0, 10.0, 0.0);
    assert(unchangedCoverage.visible);
    assert(std::abs(unchangedCoverage.screenMin) < 0.0001f);
    assert(std::abs(unchangedCoverage.screenMax - 1.0f) < 0.0001f);
    assert(std::abs(unchangedCoverage.textureMin) < 0.0001f);
    assert(std::abs(unchangedCoverage.textureMax - 1.0f) < 0.0001f);

    const TextureCoverage zoomOutCoverage = textureCoverage(10.0, 0.0, 20.0, 0.0);
    assert(zoomOutCoverage.visible);
    assert(std::abs(zoomOutCoverage.screenMin - 0.25f) < 0.0001f);
    assert(std::abs(zoomOutCoverage.screenMax - 0.75f) < 0.0001f);
    assert(std::abs(zoomOutCoverage.textureMin) < 0.0001f);
    assert(std::abs(zoomOutCoverage.textureMax - 1.0f) < 0.0001f);

    const TextureCoverage panCoverage = textureCoverage(10.0, 0.0, 10.0, 2.0);
    assert(panCoverage.visible);
    assert(std::abs(panCoverage.screenMin) < 0.0001f);
    assert(std::abs(panCoverage.screenMax - 0.8f) < 0.0001f);
    assert(std::abs(panCoverage.textureMin - 0.2f) < 0.0001f);
    assert(std::abs(panCoverage.textureMax - 1.0f) < 0.0001f);

    const TextureCoverage zoomOutLeft = sliceTextureCoverage(zoomOutCoverage, 0.25f, 0.5f);
    assert(zoomOutLeft.visible);
    assert(std::abs(zoomOutLeft.screenMin - 0.25f) < 0.0001f);
    assert(std::abs(zoomOutLeft.screenMax - 0.5f) < 0.0001f);
    assert(std::abs(zoomOutLeft.textureMin) < 0.0001f);
    assert(std::abs(zoomOutLeft.textureMax - 0.5f) < 0.0001f);
    const TextureCoverage zoomOutRight = sliceTextureCoverage(zoomOutCoverage, 0.5f, 0.75f);
    assert(zoomOutRight.visible);
    assert(std::abs(zoomOutRight.textureMin - 0.5f) < 0.0001f);
    assert(std::abs(zoomOutRight.textureMax - 1.0f) < 0.0001f);

    // Independently generated neighboring slices snap to exactly the same
    // physical-pixel boundary, while their frequency-to-texture mapping stays linear.
    constexpr float waterfallOrigin = 20.25f;
    constexpr float waterfallWidth = 200.5f;
    constexpr float framebufferScale = 1.25f;
    const TextureCoverage leftSlice = snapCoverageToPixelGrid(
        { true, 0.0f, 0.503f, 0.0f, 0.503f },
        waterfallOrigin, waterfallWidth, framebufferScale);
    const TextureCoverage rightSlice = snapCoverageToPixelGrid(
        { true, 0.503f, 1.0f, 0.503f, 1.0f },
        waterfallOrigin, waterfallWidth, framebufferScale);
    assert(leftSlice.visible && rightSlice.visible);
    assert(leftSlice.screenMin == 0.0f && rightSlice.screenMax == 1.0f);
    assert(std::abs(leftSlice.screenMax - rightSlice.screenMin) < 0.000001f);
    const float sharedPixel = (waterfallOrigin + leftSlice.screenMax * waterfallWidth)
                            * framebufferScale;
    assert(std::abs(sharedPixel - std::round(sharedPixel)) < 0.0001f);
    assert(std::abs(leftSlice.textureMax - leftSlice.screenMax) < 0.0001f);
    assert(std::abs(rightSlice.textureMin - rightSlice.screenMin) < 0.0001f);

    // Texture UV ranges may intentionally extend beyond [0, 1] and rely on
    // GL_CLAMP_TO_EDGE; pixel snapping must not clamp or otherwise change them.
    const TextureCoverage extendedUv = snapCoverageToPixelGrid(
        { true, 0.0f, 1.0f, -0.5f, 1.5f },
        waterfallOrigin, waterfallWidth, framebufferScale);
    assert(extendedUv.visible);
    assert(extendedUv.textureMin == -0.5f && extendedUv.textureMax == 1.5f);

    const TextureCoverage noCoverage = textureCoverage(10.0, 0.0, 10.0, 20.0);
    assert(!noCoverage.visible);
    assert(viewsOverlap(10.0, 0.0, 10.0, 2.0));
    assert(!viewsOverlap(10.0, 0.0, 10.0, 20.0));
    assert(!viewsOverlap(0.0, 0.0, 10.0, 0.0));

    for (int sourceWidth = 1; sourceWidth <= 40; sourceWidth++) {
        for (int displayWidth = 1; displayWidth <= 40; displayWidth++) {
            for (int sourceOffset = -20; sourceOffset <= 20; sourceOffset += 4) {
                for (int displayOffset = -20; displayOffset <= 20; displayOffset += 4) {
                    const TextureCoverage coverage = textureCoverage(
                        (double)sourceWidth, (double)sourceOffset,
                        (double)displayWidth, (double)displayOffset);
                    const bool expectedOverlap = std::max(
                        sourceOffset - sourceWidth / 2.0,
                        displayOffset - displayWidth / 2.0)
                        < std::min(
                            sourceOffset + sourceWidth / 2.0,
                            displayOffset + displayWidth / 2.0);
                    assert(coverage.visible == expectedOverlap);
                    if (coverage.visible) {
                        assert(coverage.screenMin >= 0.0f && coverage.screenMax <= 1.0f);
                        assert(coverage.textureMin >= 0.0f && coverage.textureMax <= 1.0f);
                        assert(coverage.screenMax > coverage.screenMin);
                        assert(coverage.textureMax > coverage.textureMin);
                    }
                }
            }
        }
    }

    std::puts("OK: smooth Waterfall view interpolation and texture coverage mapping");
    return 0;
}
