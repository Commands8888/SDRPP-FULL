#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace waterfall_zoom_policy {

    constexpr float EMPTY_SAMPLE = -1000.0f;

    inline void resampleMax(int offset, int width, int inputSize, int outputSize,
                            const float* input, float* output) {
        if (output == nullptr || outputSize <= 0) { return; }
        if (input == nullptr || inputSize <= 0 || width <= 0 || offset >= inputSize) {
            std::fill(output, output + outputSize, EMPTY_SAMPLE);
            return;
        }

        const int startOffset = std::clamp(offset, 0, inputSize - 1);
        const int selectedWidth = std::clamp(width, 1, inputSize);
        const float factor = static_cast<float>(selectedWidth) / static_cast<float>(outputSize);
        const int windowSize = std::max(1, static_cast<int>(std::ceil(factor)));
        // The output windows overlap by at most a small number of bins. A
        // monotonic queue computes the same window maxima in linear time and
        // retains its allocation across calls on the same producer/UI thread.
        thread_local std::vector<int> maxQueue;
        if (maxQueue.size() < static_cast<size_t>(inputSize)) {
            maxQueue.resize(static_cast<size_t>(inputSize));
        }

        int queueHead = 0;
        int queueTail = 0;
        int nextInput = startOffset;
        float sourcePosition = static_cast<float>(startOffset);

        for (int x = 0; x < outputSize; ++x) {
            const int64_t requestedFirst = static_cast<int64_t>(sourcePosition);
            const int first = static_cast<int>(std::clamp<int64_t>(
                requestedFirst, startOffset, inputSize - 1));
            // Preserve the existing overlapping max-pool windows, but never read
            // past the actual FFT buffer when rounding pushes the final window.
            const int last = first + std::min(windowSize, inputSize - first);

            while (queueHead < queueTail && maxQueue[queueHead] < first) { queueHead++; }
            while (nextInput < last) {
                const float sample = input[nextInput];
                if (std::isfinite(sample)) {
                    while (queueHead < queueTail
                           && input[maxQueue[queueTail - 1]] <= sample) {
                        queueTail--;
                    }
                    maxQueue[queueTail++] = nextInput;
                }
                nextInput++;
            }

            output[x] = (queueHead < queueTail) ? input[maxQueue[queueHead]] : EMPTY_SAMPLE;
            sourcePosition += factor;
        }
    }

    // A non-finite FFT sample or invalid range must map to the darkest palette
    // entry, never to an undefined/negative palette index.
    inline int colorIndex(float sample, float minimum, float maximum, int resolution) {
        if (resolution <= 1 || !std::isfinite(sample)
            || !std::isfinite(minimum) || !std::isfinite(maximum)
            || maximum <= minimum) {
            return 0;
        }

        const float normalized = std::clamp((sample - minimum) / (maximum - minimum), 0.0f, 1.0f);
        return std::clamp(static_cast<int>(normalized * static_cast<float>(resolution - 1)),
                          0, resolution - 1);
    }

} // namespace waterfall_zoom_policy
