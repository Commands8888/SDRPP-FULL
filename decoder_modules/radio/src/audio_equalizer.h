#pragma once

#include <dsp/processor.h>
#include <dsp/types.h>
#include "audio_notch.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <mutex>

namespace radio {

    struct AudioEQBandSettings {
        bool enabled = true;
        float frequency = 1000.0f;
        float gain = 0.0f;
        float q = 1.0f;
    };

    struct AudioEQSettings {
        bool enabled = false;
        std::array<AudioEQBandSettings, 5> bands {{
            { true,  80.0f, 0.0f, 1.0f },
            { true, 250.0f, 0.0f, 1.0f },
            { true, 800.0f, 0.0f, 1.0f },
            { true, 2500.0f, 0.0f, 1.0f },
            { true, 7000.0f, 0.0f, 1.0f }
        }};
    };

    // Five peaking biquads with independent left/right state. The core is kept
    // separate from the stream processor so its DSP can be tested without
    // allocating the large default stream buffers.
    class AudioEqualizerCore {
    public:
        void setParameters(const AudioEQSettings& settings) {
            std::lock_guard<std::mutex> lock(parametersMutex);
            requested = settings;
        }

        void setSampleRate(float sampleRate) {
            if (std::isfinite(sampleRate) && sampleRate >= 1000.0f) {
                targetSampleRate.store(sampleRate, std::memory_order_relaxed);
            }
        }

        void setModeAllowed(bool allowed) {
            modeAllowed.store(allowed, std::memory_order_relaxed);
        }

        void process(int count, const dsp::stereo_t* input, dsp::stereo_t* output) {
            if (count <= 0) { return; }

            {
                // Take a coherent settings snapshot without ever waiting on
                // the UI thread. If the UI is publishing at this instant, the
                // DSP keeps the previous complete snapshot for this packet.
                std::unique_lock<std::mutex> lock(parametersMutex, std::try_to_lock);
                if (lock.owns_lock()) { activeSettings = requested; }
            }
            const AudioEQSettings& settings = activeSettings;

            const float sampleRate = targetSampleRate.load(std::memory_order_relaxed);
            if (sampleRate != appliedSampleRate) {
                appliedSampleRate = sampleRate;
                resetFilterStates();
                wetMix = 0.0f;
            }

            const bool allowed = modeAllowed.load(std::memory_order_relaxed);
            const float targetWet = (settings.enabled && allowed) ? 1.0f : 0.0f;
            const float wetAlpha = 1.0f - std::exp(-1.0f / (sampleRate * smoothingSeconds));

            int offset = 0;
            while (offset < count) {
                const int chunk = std::min(parameterUpdateSamples, count - offset);
                const float parameterAlpha = 1.0f - std::exp(-static_cast<float>(chunk) /
                                                              (sampleRate * smoothingSeconds));

                for (std::size_t band = 0; band < settings.bands.size(); ++band) {
                    const auto& target = settings.bands[band];
                    auto& current = currentBands[band];

                    const float maxFrequency = std::max(20.0f, sampleRate * 0.45f);
                    const float frequency = clampFinite(target.frequency, 80.0f, 20.0f, maxFrequency);
                    const float gain = target.enabled
                        ? clampFinite(target.gain, 0.0f, -12.0f, 12.0f)
                        : 0.0f;
                    const float q = clampFinite(target.q, 1.0f, 0.3f, 5.0f);

                    current.frequency += (frequency - current.frequency) * parameterAlpha;
                    current.gain += (gain - current.gain) * parameterAlpha;
                    current.q += (q - current.q) * parameterAlpha;
                    coefficients[band] = makePeakingCoefficients(
                        sampleRate, current.frequency, current.gain, current.q);
                }

                for (int i = 0; i < chunk; ++i) {
                    const dsp::stereo_t dry = input[offset + i];
                    dsp::stereo_t wet = dry;

                    for (std::size_t band = 0; band < coefficients.size(); ++band) {
                        wet.l = filterSample(wet.l, coefficients[band], states[band][0]);
                        wet.r = filterSample(wet.r, coefficients[band], states[band][1]);
                    }

                    if (!allowed) {
                        // RAW and digital decoders must never pass through the
                        // EQ, even for the transition block after a mode switch.
                        wetMix = 0.0f;
                        output[offset + i] = dry;
                        continue;
                    }

                    wetMix += (targetWet - wetMix) * wetAlpha;
                    if (wetMix < 1.0e-6f) { wetMix = 0.0f; }
                    if (1.0f - wetMix < 1.0e-6f) { wetMix = 1.0f; }

                    // Manual EQ bypass fades smoothly; once settled, the dry
                    // signal is copied directly and remains bit-for-bit exact.
                    if (wetMix == 0.0f) {
                        output[offset + i] = dry;
                    }
                    else if (wetMix == 1.0f) {
                        output[offset + i] = wet;
                    }
                    else {
                        output[offset + i].l = dry.l + (wet.l - dry.l) * wetMix;
                        output[offset + i].r = dry.r + (wet.r - dry.r) * wetMix;
                    }
                }

                offset += chunk;
            }
        }

    private:
        struct BiquadCoefficients {
            float b0 = 1.0f;
            float b1 = 0.0f;
            float b2 = 0.0f;
            float a1 = 0.0f;
            float a2 = 0.0f;
        };

        struct BiquadState {
            float z1 = 0.0f;
            float z2 = 0.0f;
        };

        struct SmoothedBand {
            float frequency;
            float gain;
            float q;
        };

        static constexpr int parameterUpdateSamples = 16;
        static constexpr float smoothingSeconds = 0.012f;

        static float clampFinite(float value, float fallback, float minimum, float maximum) {
            if (!std::isfinite(value)) { value = fallback; }
            return std::clamp(value, minimum, maximum);
        }

        static BiquadCoefficients makePeakingCoefficients(float sampleRate,
                                                          float frequency,
                                                          float gainDb,
                                                          float q) {
            BiquadCoefficients result;
            if (std::fabs(gainDb) < 1.0e-4f) { return result; }

            constexpr double pi = 3.14159265358979323846;
            const double a = std::pow(10.0, static_cast<double>(gainDb) / 40.0);
            const double omega = 2.0 * pi * static_cast<double>(frequency) /
                                 static_cast<double>(sampleRate);
            const double cosine = std::cos(omega);
            const double alpha = std::sin(omega) / (2.0 * static_cast<double>(q));
            const double a0 = 1.0 + alpha / a;

            if (!std::isfinite(a0) || std::fabs(a0) < 1.0e-20) { return result; }

            result.b0 = static_cast<float>((1.0 + alpha * a) / a0);
            result.b1 = static_cast<float>((-2.0 * cosine) / a0);
            result.b2 = static_cast<float>((1.0 - alpha * a) / a0);
            result.a1 = static_cast<float>((-2.0 * cosine) / a0);
            result.a2 = static_cast<float>((1.0 - alpha / a) / a0);

            if (!std::isfinite(result.b0) || !std::isfinite(result.b1) ||
                !std::isfinite(result.b2) || !std::isfinite(result.a1) ||
                !std::isfinite(result.a2)) {
                return BiquadCoefficients{};
            }
            return result;
        }

        static float filterSample(float input, const BiquadCoefficients& c, BiquadState& s) {
            if (!std::isfinite(input)) {
                s = {};
                return input;
            }

            const float output = c.b0 * input + s.z1;
            const float nextZ1 = c.b1 * input - c.a1 * output + s.z2;
            const float nextZ2 = c.b2 * input - c.a2 * output;
            s.z1 = std::isfinite(nextZ1) ? nextZ1 : 0.0f;
            s.z2 = std::isfinite(nextZ2) ? nextZ2 : 0.0f;
            return std::isfinite(output) ? output : input;
        }

        void resetFilterStates() {
            for (auto& band : states) {
                band[0] = {};
                band[1] = {};
            }
        }

        std::mutex parametersMutex;
        AudioEQSettings requested;
        AudioEQSettings activeSettings;
        std::atomic<float> targetSampleRate { 48000.0f };
        std::atomic<bool> modeAllowed { false };

        // The following state belongs exclusively to the DSP thread.
        float appliedSampleRate = 0.0f;
        float wetMix = 0.0f;
        std::array<SmoothedBand, 5> currentBands {{
            { 80.0f, 0.0f, 1.0f },
            { 250.0f, 0.0f, 1.0f },
            { 800.0f, 0.0f, 1.0f },
            { 2500.0f, 0.0f, 1.0f },
            { 7000.0f, 0.0f, 1.0f }
        }};
        std::array<BiquadCoefficients, 5> coefficients {};
        std::array<std::array<BiquadState, 2>, 5> states {};
    };

    class AudioEqualizerProcessor : public dsp::Processor<dsp::stereo_t, dsp::stereo_t> {
        using base_type = dsp::Processor<dsp::stereo_t, dsp::stereo_t>;

    public:
        void init(dsp::stream<dsp::stereo_t>* input, float sampleRate) {
            core.setSampleRate(sampleRate);
            for (auto& notch : notchCores) { notch.setSampleRate(sampleRate); }
            base_type::init(input);
        }

        void setParameters(const AudioEQSettings& settings) {
            core.setParameters(settings);
        }

        void setSampleRate(float sampleRate) {
            core.setSampleRate(sampleRate);
            for (auto& notch : notchCores) { notch.setSampleRate(sampleRate); }
        }

        void setModeAllowed(bool allowed) {
            core.setModeAllowed(allowed);
        }

        void setNotchEnabled(int filterIndex, bool enabled) {
            if (filterIndex >= 0 && filterIndex < static_cast<int>(notchCores.size())) {
                notchCores[filterIndex].setEnabled(enabled);
            }
        }

        void setNotchModeAllowed(bool allowed) {
            for (auto& notch : notchCores) { notch.setModeAllowed(allowed); }
        }

        void setNotchFrequency(int filterIndex, float frequencyHz) {
            if (filterIndex >= 0 && filterIndex < static_cast<int>(notchCores.size())) {
                notchCores[filterIndex].setFrequency(frequencyHz);
            }
        }

        void setNotchBandwidth(int filterIndex, float bandwidthHz) {
            if (filterIndex >= 0 && filterIndex < static_cast<int>(notchCores.size())) {
                notchCores[filterIndex].setBandwidth(bandwidthHz);
            }
        }

        void setNotchMaximumEdgeFrequency(int filterIndex, float frequencyHz) {
            if (filterIndex >= 0 && filterIndex < static_cast<int>(notchCores.size())) {
                notchCores[filterIndex].setMaximumEdgeFrequency(frequencyHz);
            }
        }

        int process(int count, const dsp::stereo_t* input, dsp::stereo_t* output) {
            core.process(count, input, output);
            // Run the manual notch in-place after EQ on this same DSP thread.
            for (auto& notch : notchCores) { notch.process(count, output, output); }
            return count;
        }

        DEFAULT_PROC_RUN;

    private:
        AudioEqualizerCore core;
        std::array<AudioNotchCore, 2> notchCores {};
    };

}
