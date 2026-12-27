#pragma once

#include <dsp/types.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstring>

namespace radio {

    // Stage-one, single-band audio notch. All filter history and coefficient
    // smoothing live on the caller's DSP thread. UI-facing values are atomic,
    // so process() never takes a lock and never allocates memory.
    class AudioNotchCore {
    public:
        void setEnabled(bool enabled) {
            requestedEnabled.store(enabled, std::memory_order_relaxed);
        }

        void setModeAllowed(bool allowed) {
            modeAllowed.store(allowed, std::memory_order_relaxed);
        }

        void setFrequency(float frequencyHz) {
            if (std::isfinite(frequencyHz)) {
                requestedFrequency.store(frequencyHz, std::memory_order_relaxed);
            }
        }

        void setBandwidth(float bandwidthHz) {
            if (std::isfinite(bandwidthHz)) {
                requestedBandwidth.store(bandwidthHz, std::memory_order_relaxed);
            }
        }

        void setSampleRate(float sampleRate) {
            if (std::isfinite(sampleRate) && sampleRate >= 1000.0f) {
                requestedSampleRate.store(sampleRate, std::memory_order_relaxed);
            }
        }

        void process(int count, const dsp::stereo_t* input, dsp::stereo_t* output) {
            if (count <= 0 || input == nullptr || output == nullptr) { return; }

            const bool allowed = modeAllowed.load(std::memory_order_relaxed);
            if (!allowed) {
                // In unsupported demodulators the notch is a hard bypass.
                // Resetting state here is safe: process() owns that state.
                resetRuntimeState();
                copyDry(count, input, output);
                return;
            }

            const float sampleRate = requestedSampleRate.load(std::memory_order_relaxed);
            if (sampleRate != appliedSampleRate) {
                appliedSampleRate = sampleRate;
                resetRuntimeState();
                currentFrequency = clampFrequency(
                    requestedFrequency.load(std::memory_order_relaxed), sampleRate);
                currentBandwidth = clampBandwidth(
                    requestedBandwidth.load(std::memory_order_relaxed), sampleRate);
                coefficients = makeCoefficients(sampleRate, currentFrequency, currentBandwidth);
            }

            const bool enabled = requestedEnabled.load(std::memory_order_relaxed);
            if (enabled != rampTargetEnabled) {
                rampTargetEnabled = enabled;
                const float targetMix = enabled ? 1.0f : 0.0f;
                const float distance = std::fabs(targetMix - wetMix);
                rampSamplesRemaining = distance > 0.0f
                    ? std::max(1, static_cast<int>(std::ceil(distance * sampleRate * transitionSeconds)))
                    : 0;
            }

            const float targetFrequency = clampFrequency(
                requestedFrequency.load(std::memory_order_relaxed), sampleRate);
            const float targetBandwidth = clampBandwidth(
                requestedBandwidth.load(std::memory_order_relaxed), sampleRate);

            // When fully bypassed, keep the next activation ready with the
            // latest values while preserving bit-exact dry output.
            if (!enabled && wetMix == 0.0f) {
                if (std::fabs(targetFrequency - currentFrequency) > 1.0e-5f ||
                    std::fabs(targetBandwidth - currentBandwidth) > 1.0e-5f) {
                    currentFrequency = targetFrequency;
                    currentBandwidth = targetBandwidth;
                    coefficients = makeCoefficients(sampleRate, currentFrequency, currentBandwidth);
                }
                resetFilterState();
                copyDry(count, input, output);
                return;
            }

            int offset = 0;
            while (offset < count) {
                const int chunk = std::min(parameterUpdateSamples, count - offset);
                const float parameterAlpha = 1.0f - std::exp(-static_cast<float>(chunk) /
                    (sampleRate * parameterSmoothingSeconds));

                const float previousFrequency = currentFrequency;
                const float previousBandwidth = currentBandwidth;
                currentFrequency += (targetFrequency - currentFrequency) * parameterAlpha;
                currentBandwidth += (targetBandwidth - currentBandwidth) * parameterAlpha;
                if (std::fabs(currentFrequency - previousFrequency) > 1.0e-5f ||
                    std::fabs(currentBandwidth - previousBandwidth) > 1.0e-5f) {
                    coefficients = makeCoefficients(sampleRate, currentFrequency, currentBandwidth);
                }

                for (int i = 0; i < chunk; ++i) {
                    const dsp::stereo_t dry = input[offset + i];
                    const double wetLeft = filterSample(static_cast<double>(dry.l), leftState);
                    const double wetRight = filterSample(static_cast<double>(dry.r), rightState);

                    if (rampSamplesRemaining > 0) {
                        const float targetMix = rampTargetEnabled ? 1.0f : 0.0f;
                        wetMix += (targetMix - wetMix) /
                                  static_cast<float>(rampSamplesRemaining);
                        --rampSamplesRemaining;
                        if (rampSamplesRemaining == 0) { wetMix = targetMix; }
                    }

                    if (wetMix == 0.0f) {
                        output[offset + i] = dry;
                    }
                    else if (wetMix == 1.0f) {
                        output[offset + i] = {
                            static_cast<float>(wetLeft), static_cast<float>(wetRight)
                        };
                    }
                    else {
                        output[offset + i] = {
                            dry.l + (static_cast<float>(wetLeft) - dry.l) * wetMix,
                            dry.r + (static_cast<float>(wetRight) - dry.r) * wetMix
                        };
                    }
                }
                offset += chunk;
            }

            if (wetMix == 0.0f) {
                // A completed bypass has no retained history. Re-enabling the
                // filter therefore starts cleanly instead of exposing a tail.
                resetFilterState();
            }
        }

    private:
        struct Coefficients {
            double b0 = 1.0;
            double b1 = 0.0;
            double b2 = 1.0;
            double a1 = 0.0;
            double a2 = 0.0;
        };

        struct State {
            double z1 = 0.0;
            double z2 = 0.0;
        };

        static constexpr int parameterUpdateSamples = 16;
        static constexpr float transitionSeconds = 0.008f;
        static constexpr float parameterSmoothingSeconds = 0.012f;
        static constexpr float minimumFrequencyHz = 20.0f;
        static constexpr float minimumBandwidthHz = 10.0f;

        static float clampFrequency(float value, float sampleRate) {
            if (!std::isfinite(value)) { value = 1000.0f; }
            return std::clamp(value, minimumFrequencyHz, std::min(18000.0f, sampleRate * 0.45f));
        }

        static float clampBandwidth(float value, float sampleRate) {
            if (!std::isfinite(value)) { value = 100.0f; }
            return std::clamp(value, minimumBandwidthHz, std::min(1000.0f, sampleRate * 0.25f));
        }

        static Coefficients makeCoefficients(float sampleRate, float frequencyHz,
                                             float bandwidthHz) {
            constexpr double pi = 3.1415926535897932384626433832795;
            const double omega = 2.0 * pi * static_cast<double>(frequencyHz) /
                                 static_cast<double>(sampleRate);
            const double sine = std::sin(omega);
            const double cosine = std::cos(omega);
            const double q = std::max(0.05, static_cast<double>(frequencyHz) /
                                             static_cast<double>(bandwidthHz));
            const double alpha = std::clamp(sine / (2.0 * q), 1.0e-12, 0.999999);
            const double inverse = 1.0 / (1.0 + alpha);

            Coefficients result;
            result.b0 = inverse;
            result.b1 = -2.0 * cosine * inverse;
            result.b2 = inverse;
            result.a1 = result.b1;
            result.a2 = (1.0 - alpha) * inverse;
            return result;
        }

        double filterSample(double input, State& state) const {
            if (!std::isfinite(input)) {
                state = {};
                return input;
            }

            const double output = coefficients.b0 * input + state.z1;
            const double nextZ1 = coefficients.b1 * input - coefficients.a1 * output + state.z2;
            const double nextZ2 = coefficients.b2 * input - coefficients.a2 * output;
            if (!std::isfinite(output) || !std::isfinite(nextZ1) || !std::isfinite(nextZ2)) {
                state = {};
                return input;
            }
            state.z1 = nextZ1;
            state.z2 = nextZ2;
            return output;
        }

        void resetFilterState() {
            leftState = {};
            rightState = {};
        }

        void resetRuntimeState() {
            wetMix = 0.0f;
            rampTargetEnabled = false;
            rampSamplesRemaining = 0;
            resetFilterState();
        }

        static void copyDry(int count, const dsp::stereo_t* input, dsp::stereo_t* output) {
            if (input != output) {
                std::memmove(output, input, static_cast<std::size_t>(count) * sizeof(dsp::stereo_t));
            }
        }

        std::atomic<bool> requestedEnabled { false };
        std::atomic<bool> modeAllowed { false };
        std::atomic<float> requestedFrequency { 1000.0f };
        std::atomic<float> requestedBandwidth { 100.0f };
        std::atomic<float> requestedSampleRate { 48000.0f };

        // The following runtime state is exclusively owned by process().
        float appliedSampleRate = 0.0f;
        float currentFrequency = 1000.0f;
        float currentBandwidth = 100.0f;
        float wetMix = 0.0f;
        bool rampTargetEnabled = false;
        int rampSamplesRemaining = 0;
        Coefficients coefficients {};
        State leftState {};
        State rightState {};
    };

}
