#pragma once

#include <algorithm>
#include <cmath>

namespace waterfall_transition_policy {

    constexpr int WATERFALL_TRANSITION_MS = 180;
    constexpr int WATERFALL_ZOOM_TRANSITION_MS = 150;
    constexpr int FFT_TRANSITION_MS = WATERFALL_ZOOM_TRANSITION_MS;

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

    inline double clampViewOffset(double offset, double viewBandwidth,
                                  double wholeBandwidth) {
        if (!std::isfinite(offset) || !std::isfinite(viewBandwidth)
            || !std::isfinite(wholeBandwidth) || viewBandwidth <= 0.0
            || wholeBandwidth <= 0.0) {
            return 0.0;
        }

        const double maxOffset = std::max(0.0, (wholeBandwidth - viewBandwidth) / 2.0);
        return std::clamp(offset, -maxOffset, maxOffset);
    }

    struct UvRange {
        float minimum;
        float maximum;
    };

    inline bool sameView(double firstBandwidth, double firstOffset,
                         double secondBandwidth, double secondOffset) {
        return firstBandwidth == secondBandwidth && firstOffset == secondOffset;
    }

    // Keep FFT rows in the committed texture mapping while a requested view is
    // still waiting for the existing quiet period. Once the FFT view is
    // committed, normal processing switches to the requested mapping.
    inline bool shouldUseCommittedView(bool rebuildDeferred, bool transitionRequested,
                                       double requestedBandwidth, double requestedOffset,
                                       double committedBandwidth, double committedOffset) {
        return rebuildDeferred
            || (transitionRequested
                && !sameView(requestedBandwidth, requestedOffset,
                             committedBandwidth, committedOffset));
    }

    inline View interpolateView(double fromBandwidth, double fromOffset, double toBandwidth, double toOffset, double progress) {
        const double t = (double)smoothstep((float)progress);
        return {
            fromBandwidth + ((toBandwidth - fromBandwidth) * t),
            fromOffset + ((toOffset - fromOffset) * t)
        };
    }

    inline UvRange textureUvRange(double sourceBandwidth, double sourceOffset,
                                  double displayBandwidth, double displayOffset) {
        if (!std::isfinite(sourceBandwidth) || !std::isfinite(sourceOffset) || !std::isfinite(displayBandwidth) || !std::isfinite(displayOffset) || sourceBandwidth <= 0.0 || displayBandwidth <= 0.0) {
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

    struct TextureCoverage {
        bool visible;
        float screenMin;
        float screenMax;
        float textureMin;
        float textureMax;
    };

    inline bool viewsOverlap(double firstBandwidth, double firstOffset,
                             double secondBandwidth, double secondOffset) {
        if (!std::isfinite(firstBandwidth) || !std::isfinite(firstOffset) || !std::isfinite(secondBandwidth) || !std::isfinite(secondOffset) || firstBandwidth <= 0.0 || secondBandwidth <= 0.0) {
            return false;
        }

        const double firstLow = firstOffset - (firstBandwidth / 2.0);
        const double firstHigh = firstOffset + (firstBandwidth / 2.0);
        const double secondLow = secondOffset - (secondBandwidth / 2.0);
        const double secondHigh = secondOffset + (secondBandwidth / 2.0);
        return std::max(firstLow, secondLow) < std::min(firstHigh, secondHigh);
    }

    // Return only the part of a display interval that is genuinely present in a
    // texture. This avoids stretching edge pixels when zooming out or panning.
    inline TextureCoverage textureCoverage(double sourceBandwidth, double sourceOffset,
                                           double displayBandwidth, double displayOffset) {
        if (!std::isfinite(sourceBandwidth) || !std::isfinite(sourceOffset) || !std::isfinite(displayBandwidth) || !std::isfinite(displayOffset) || sourceBandwidth <= 0.0 || displayBandwidth <= 0.0) {
            return { false, 0.0f, 0.0f, 0.0f, 0.0f };
        }

        const double sourceLow = sourceOffset - (sourceBandwidth / 2.0);
        const double sourceHigh = sourceOffset + (sourceBandwidth / 2.0);
        const double displayLow = displayOffset - (displayBandwidth / 2.0);
        const double displayHigh = displayOffset + (displayBandwidth / 2.0);
        const double overlapLow = std::max(sourceLow, displayLow);
        const double overlapHigh = std::min(sourceHigh, displayHigh);
        if (!(overlapHigh > overlapLow)) {
            return { false, 0.0f, 0.0f, 0.0f, 0.0f };
        }

        const double screenMin = (overlapLow - displayLow) / displayBandwidth;
        const double screenMax = (overlapHigh - displayLow) / displayBandwidth;
        const double textureMin = (overlapLow - sourceLow) / sourceBandwidth;
        const double textureMax = (overlapHigh - sourceLow) / sourceBandwidth;
        return {
            true,
            (float)std::clamp(screenMin, 0.0, 1.0),
            (float)std::clamp(screenMax, 0.0, 1.0),
            (float)std::clamp(textureMin, 0.0, 1.0),
            (float)std::clamp(textureMax, 0.0, 1.0)
        };
    }

    inline TextureCoverage sliceTextureCoverage(const TextureCoverage& coverage, float screenMin, float screenMax) {
        if (!coverage.visible || !std::isfinite(screenMin) || !std::isfinite(screenMax)) {
            return { false, 0.0f, 0.0f, 0.0f, 0.0f };
        }

        screenMin = std::max(screenMin, coverage.screenMin);
        screenMax = std::min(screenMax, coverage.screenMax);
        if (!(screenMax > screenMin)) {
            return { false, 0.0f, 0.0f, 0.0f, 0.0f };
        }

        const float screenSpan = coverage.screenMax - coverage.screenMin;
        if (!(screenSpan > 0.0f)) {
            return { false, 0.0f, 0.0f, 0.0f, 0.0f };
        }

        const float textureSpan = coverage.textureMax - coverage.textureMin;
        const float first = (screenMin - coverage.screenMin) / screenSpan;
        const float last = (screenMax - coverage.screenMin) / screenSpan;
        return {
            true,
            screenMin,
            screenMax,
            coverage.textureMin + (textureSpan * first),
            coverage.textureMin + (textureSpan * last)
        };
    }

    // Keep adjacent cropped texture quads on the same physical pixel boundary.
    // UVs move with the boundary so this remains a crop, not a rescale.
    inline TextureCoverage snapCoverageToPixelGrid(const TextureCoverage& coverage,
                                                   float screenOrigin, float screenWidth,
                                                   float framebufferScale) {
        if (!coverage.visible || !std::isfinite(coverage.screenMin)
            || !std::isfinite(coverage.screenMax)
            || !std::isfinite(coverage.textureMin)
            || !std::isfinite(coverage.textureMax)
            || !std::isfinite(screenOrigin) || !std::isfinite(screenWidth)
            || screenWidth <= 0.0f) {
            return { false, 0.0f, 0.0f, 0.0f, 0.0f };
        }

        const float pixelScale =
            (std::isfinite(framebufferScale) && framebufferScale > 0.0f)
                ? framebufferScale : 1.0f;
        const auto snapBoundary = [&](float normalized) {
            if (normalized <= 0.0f || normalized >= 1.0f) { return normalized; }
            const float pixel = (screenOrigin + normalized * screenWidth) * pixelScale;
            return std::clamp((std::round(pixel) / pixelScale - screenOrigin) / screenWidth,
                              0.0f, 1.0f);
        };

        const float snappedMin = snapBoundary(coverage.screenMin);
        const float snappedMax = snapBoundary(coverage.screenMax);
        if (!(snappedMax > snappedMin)) {
            return { false, 0.0f, 0.0f, 0.0f, 0.0f };
        }

        const float originalSpan = coverage.screenMax - coverage.screenMin;
        if (!(originalSpan > 0.0f)) {
            return { false, 0.0f, 0.0f, 0.0f, 0.0f };
        }
        const float uvPerScreen = (coverage.textureMax - coverage.textureMin) / originalSpan;
        const float snappedTextureMin =
            coverage.textureMin + (snappedMin - coverage.screenMin) * uvPerScreen;
        const float snappedTextureMax =
            coverage.textureMin + (snappedMax - coverage.screenMin) * uvPerScreen;

        if (!std::isfinite(snappedTextureMin) || !std::isfinite(snappedTextureMax)
            || !(snappedTextureMax > snappedTextureMin)) {
            return { false, 0.0f, 0.0f, 0.0f, 0.0f };
        }
        return { true, snappedMin, snappedMax, snappedTextureMin, snappedTextureMax };
    }

} // namespace waterfall_transition_policy
