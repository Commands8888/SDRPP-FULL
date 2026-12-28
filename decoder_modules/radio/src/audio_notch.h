#pragma once

#include <dsp/types.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>

namespace radio {

    // A manually tuned, flat-band audio reject filter. The response is a
    // Chebyshev-II IIR band-stop design with a 120 dB stop-band target and a
    // 0.1 dB pass-band limit. A dedicated high-pass design handles bands that
    // touch DC, including the IQ-centre carrier at 0 Hz.
    //
    // All coefficients and delay state are owned by the existing DSP thread.
    // Fixed-size storage keeps process() allocation-free and lock-free.
    class AudioNotchCore {
    public:
        void setEnabled(bool enabled) {
            requestedEnabled.store(enabled, std::memory_order_relaxed);
        }

        void setModeAllowed(bool allowed) {
            const bool previous = modeAllowed.exchange(
                allowed, std::memory_order_relaxed);
            if (previous != allowed) {
                resetGeneration.fetch_add(1, std::memory_order_relaxed);
            }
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

        // Maximum upper edge of the selected stopband. The centre is clamped
        // so the complete bar stays inside this mode-specific frequency limit.
        void setMaximumEdgeFrequency(float frequencyHz) {
            if (std::isfinite(frequencyHz) && frequencyHz >= minimumBandwidthHz) {
                requestedMaximumEdgeFrequency.store(frequencyHz, std::memory_order_relaxed);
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
            const std::uint32_t generation =
                resetGeneration.load(std::memory_order_relaxed);
            if (!allowed) {
                appliedResetGeneration = generation;
                resetRuntimeState();
                copyDry(count, input, output);
                return;
            }

            const float sampleRate = requestedSampleRate.load(std::memory_order_relaxed);
            const float maximumEdgeFrequency =
                requestedMaximumEdgeFrequency.load(std::memory_order_relaxed);
            if (sampleRate != appliedSampleRate) {
                appliedSampleRate = sampleRate;
                currentBandwidth = clampBandwidth(
                    requestedBandwidth.load(std::memory_order_relaxed), sampleRate);
                currentFrequency = clampFrequency(
                    requestedFrequency.load(std::memory_order_relaxed),
                    currentBandwidth, sampleRate, maximumEdgeFrequency);
                designCurrentFilter(sampleRate);
                designedFrequency = currentFrequency;
                designedBandwidth = currentBandwidth;
                clearInputHistory();
                resetFilterState();
                wetMix = 0.0f;
                rampTargetEnabled = false;
                rampSamplesRemaining = 0;
            }

            // A mode/profile change can happen entirely between two audio
            // packets. The generation counter guarantees the next packet
            // discards old delay state and starts with the new profile.
            if (generation != appliedResetGeneration) {
                appliedResetGeneration = generation;
                currentBandwidth = clampBandwidth(
                    requestedBandwidth.load(std::memory_order_relaxed), sampleRate);
                currentFrequency = clampFrequency(
                    requestedFrequency.load(std::memory_order_relaxed),
                    currentBandwidth, sampleRate, maximumEdgeFrequency);
                designCurrentFilter(sampleRate);
                designedFrequency = currentFrequency;
                designedBandwidth = currentBandwidth;
                resetRuntimeState();
            }

            const bool enabled = requestedEnabled.load(std::memory_order_relaxed);
            if (enabled != rampTargetEnabled) {
                rampTargetEnabled = enabled;
                const float targetMix = enabled ? 1.0f : 0.0f;
                const float distance = std::fabs(targetMix - wetMix);
                rampSamplesRemaining = distance > 0.0f
                    ? std::max(1, static_cast<int>(std::ceil(
                        distance * sampleRate * transitionSeconds)))
                    : 0;
            }

            const float targetBandwidth = clampBandwidth(
                requestedBandwidth.load(std::memory_order_relaxed), sampleRate);
            const float targetFrequency = clampFrequency(
                requestedFrequency.load(std::memory_order_relaxed),
                targetBandwidth, sampleRate, maximumEdgeFrequency);

            if (!enabled && wetMix == 0.0f) {
                for (int i = 0; i < count; ++i) { rememberAudioSample(input[i]); }
                if (std::fabs(targetFrequency - currentFrequency) > 1.0e-4f ||
                    std::fabs(targetBandwidth - currentBandwidth) > 1.0e-4f) {
                    currentFrequency = targetFrequency;
                    currentBandwidth = targetBandwidth;
                    designCurrentFilter(sampleRate);
                    designedFrequency = currentFrequency;
                    designedBandwidth = currentBandwidth;
                }
                resetFilterState();
                copyDry(count, input, output);
                return;
            }

            int offset = 0;
            while (offset < count) {
                const int chunk = std::min(parameterUpdateSamples, count - offset);
                const float parameterAlpha = 1.0f - std::exp(
                    -static_cast<float>(chunk) /
                    (sampleRate * parameterSmoothingSeconds));

                currentFrequency += (targetFrequency - currentFrequency) * parameterAlpha;
                currentBandwidth += (targetBandwidth - currentBandwidth) * parameterAlpha;

                if (transitionSamplesRemaining == 0 &&
                    (std::fabs(currentFrequency - designedFrequency) > 1.0e-3f ||
                     std::fabs(currentBandwidth - designedBandwidth) > 1.0e-3f)) {
                    beginFilterTransition(sampleRate);
                }

                for (int i = 0; i < chunk; ++i) {
                    const dsp::stereo_t dry = input[offset + i];
                    rememberAudioSample(dry);
                    double wetLeft = filterSample(dry.l, leftState);
                    double wetRight = filterSample(dry.r, rightState);

                    if (transitionSamplesRemaining > 0) {
                        const double candidateLeft = filterSample(
                            dry.l, pendingSections, pendingSectionCount, pendingLeftState);
                        const double candidateRight = filterSample(
                            dry.r, pendingSections, pendingSectionCount, pendingRightState);
                        const float transitionMix = 1.0f -
                            static_cast<float>(transitionSamplesRemaining - 1) /
                            static_cast<float>(transitionSamplesTotal);
                        wetLeft += (candidateLeft - wetLeft) * transitionMix;
                        wetRight += (candidateRight - wetRight) * transitionMix;
                        --transitionSamplesRemaining;
                        if (transitionSamplesRemaining == 0) { finishFilterTransition(); }
                    }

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
                resetFilterState();
            }
        }


        // AM sidebands remain separable only while the signal is complex IQ.
        // Shift one sideband to DC, reject its width, then restore its RF offset.
        // CF movement changes only oscillator phase, never IIR coefficients.
        void processIQ(int count, const dsp::complex_t* input,
                       dsp::complex_t* output, int sidebandSign) {
            if (count <= 0 || input == nullptr || output == nullptr) { return; }
            const bool allowed = modeAllowed.load(std::memory_order_relaxed);
            const std::uint32_t generation = resetGeneration.load(std::memory_order_relaxed);
            if (!allowed) {
                appliedResetGeneration = generation;
                resetRuntimeState();
                copyDry(count, input, output);
                return;
            }

            const float sampleRate = requestedSampleRate.load(std::memory_order_relaxed);
            const float maximumEdgeFrequency =
                requestedMaximumEdgeFrequency.load(std::memory_order_relaxed);
            if (sampleRate != appliedSampleRate) {
                appliedSampleRate = sampleRate;
                currentBandwidth = clampBandwidth(
                    requestedBandwidth.load(std::memory_order_relaxed), sampleRate);
                currentFrequency = clampFrequency(
                    requestedFrequency.load(std::memory_order_relaxed), currentBandwidth,
                    sampleRate, maximumEdgeFrequency);
                designCurrentIQFilter(sampleRate);
                designedBandwidth = currentBandwidth;
                resetRuntimeState();
            }
            if (generation != appliedResetGeneration) {
                appliedResetGeneration = generation;
                currentBandwidth = clampBandwidth(
                    requestedBandwidth.load(std::memory_order_relaxed), sampleRate);
                currentFrequency = clampFrequency(
                    requestedFrequency.load(std::memory_order_relaxed), currentBandwidth,
                    sampleRate, maximumEdgeFrequency);
                designCurrentIQFilter(sampleRate);
                designedBandwidth = currentBandwidth;
                resetRuntimeState();
            }

            const bool enabled = requestedEnabled.load(std::memory_order_relaxed);
            if (enabled != rampTargetEnabled) {
                rampTargetEnabled = enabled;
                const float targetMix = enabled ? 1.0f : 0.0f;
                const float distance = std::fabs(targetMix - wetMix);
                rampSamplesRemaining = distance > 0.0f
                    ? std::max(1, static_cast<int>(std::ceil(
                        distance * sampleRate * transitionSeconds)))
                    : 0;
            }
            const float targetBandwidth = clampBandwidth(
                requestedBandwidth.load(std::memory_order_relaxed), sampleRate);
            const float targetFrequency = clampFrequency(
                requestedFrequency.load(std::memory_order_relaxed), targetBandwidth,
                sampleRate, maximumEdgeFrequency);

            if (!enabled && wetMix == 0.0f) {
                if (std::fabs(targetFrequency - currentFrequency) > 1.0e-4f ||
                    std::fabs(targetBandwidth - currentBandwidth) > 1.0e-4f) {
                    currentFrequency = targetFrequency;
                    currentBandwidth = targetBandwidth;
                    designCurrentIQFilter(sampleRate);
                    designedBandwidth = currentBandwidth;
                    resetFilterState();
                }
                oscillatorPhase = 0.0;
                clearInputHistory();
                copyDry(count, input, output);
                return;
            }

            const double direction = (sidebandSign < 0) ? -1.0 : 1.0;
            const float bandwidthAlpha = 1.0f - std::exp(
                -static_cast<float>(parameterUpdateSamples) /
                (sampleRate * parameterSmoothingSeconds));
            const float frequencyAlpha = 1.0f - std::exp(
                -1.0f / (sampleRate * parameterSmoothingSeconds));

            int offset = 0;
            while (offset < count) {
                const int chunk = std::min(parameterUpdateSamples, count - offset);
                const float chunkBandwidthAlpha = (chunk == parameterUpdateSamples)
                    ? bandwidthAlpha
                    : 1.0f - std::exp(
                        -static_cast<float>(chunk) /
                        (sampleRate * parameterSmoothingSeconds));
                currentBandwidth +=
                    (targetBandwidth - currentBandwidth) * chunkBandwidthAlpha;

                // Rebuild the high-pass bank off the active state, seed it from
                // recent mixed IQ history, then crossfade both banks. Resetting
                // the live IIR delays here caused audible bursts while Width moved.
                if (transitionSamplesRemaining == 0 &&
                    std::fabs(currentBandwidth - designedBandwidth) > 1.0e-3f) {
                    beginIQFilterTransition(sampleRate);
                }

                for (int i = 0; i < chunk; ++i) {
                    currentFrequency +=
                        (targetFrequency - currentFrequency) * frequencyAlpha;
                    currentFrequency = clampFrequency(
                        currentFrequency, currentBandwidth, sampleRate,
                        maximumEdgeFrequency);
                    const double phaseStep = direction * 2.0 * pi *
                        static_cast<double>(currentFrequency) / sampleRate;

                    const dsp::complex_t dry = input[offset + i];
                    const double c = std::cos(oscillatorPhase);
                    const double s = std::sin(oscillatorPhase);
                    const double mixedI = static_cast<double>(dry.re) * c +
                                          static_cast<double>(dry.im) * s;
                    const double mixedQ = static_cast<double>(dry.im) * c -
                                          static_cast<double>(dry.re) * s;
                    double filteredI = filterSample(mixedI, iqInPhaseState);
                    double filteredQ = filterSample(mixedQ, iqQuadratureState);

                    if (transitionSamplesRemaining > 0) {
                        const double candidateI = filterSample(
                            mixedI, pendingSections, pendingSectionCount,
                            pendingIQInPhaseState);
                        const double candidateQ = filterSample(
                            mixedQ, pendingSections, pendingSectionCount,
                            pendingIQQuadratureState);
                        const float transitionMix = 1.0f -
                            static_cast<float>(transitionSamplesRemaining - 1) /
                            static_cast<float>(transitionSamplesTotal);
                        filteredI += (candidateI - filteredI) * transitionMix;
                        filteredQ += (candidateQ - filteredQ) * transitionMix;
                        --transitionSamplesRemaining;
                        if (transitionSamplesRemaining == 0) {
                            finishIQFilterTransition();
                        }
                    }

                    const dsp::complex_t wet {
                        static_cast<float>(filteredI * c - filteredQ * s),
                        static_cast<float>(filteredI * s + filteredQ * c)
                    };

                    if (rampSamplesRemaining > 0) {
                        const float targetMix = rampTargetEnabled ? 1.0f : 0.0f;
                        wetMix += (targetMix - wetMix) /
                                  static_cast<float>(rampSamplesRemaining);
                        --rampSamplesRemaining;
                        if (rampSamplesRemaining == 0) { wetMix = targetMix; }
                    }
                    if (wetMix == 0.0f) { output[offset + i] = dry; }
                    else if (wetMix == 1.0f) { output[offset + i] = wet; }
                    else {
                        output[offset + i] = {
                            dry.re + (wet.re - dry.re) * wetMix,
                            dry.im + (wet.im - dry.im) * wetMix
                        };
                    }

                    oscillatorPhase += phaseStep;
                    if (oscillatorPhase >= pi || oscillatorPhase <= -pi) {
                        oscillatorPhase = std::remainder(oscillatorPhase, 2.0 * pi);
                    }
                    rememberIQSample(mixedI, mixedQ);
                }
                offset += chunk;
            }
            if (wetMix == 0.0f) { resetFilterState(); }
        }

    private:
        using Complex = std::complex<double>;

        struct Section {
            double b0 = 1.0;
            double b1 = 0.0;
            double b2 = 0.0;
            double a1 = 0.0;
            double a2 = 0.0;
        };

        struct State {
            double z1 = 0.0;
            double z2 = 0.0;
        };

        struct RootPair {
            Complex first {};
            Complex second {};
        };

        static constexpr int maxPrototypeOrder = 64;
        static constexpr int maxRoots = maxPrototypeOrder * 2;
        static constexpr int maxSections = maxPrototypeOrder;
        static constexpr int parameterUpdateSamples = 128;
        static constexpr int retuneHistorySamples = 16384;
        static constexpr float transitionSeconds = 0.008f;
        static constexpr float filterRetuneSeconds = 0.020f;
        static constexpr float parameterSmoothingSeconds = 0.012f;
        static constexpr float minimumBandwidthHz = 10.0f;
        static constexpr float maximumBandwidthHz = 500.0f;
        static constexpr double stopbandAttenuationDb = 120.0;
        static constexpr double passbandLossDb = 0.1;
        static constexpr double pi = 3.1415926535897932384626433832795;

        static float clampBandwidth(float value, float sampleRate) {
            if (!std::isfinite(value)) { value = 100.0f; }
            return std::clamp(value, minimumBandwidthHz,
                std::min(maximumBandwidthHz, sampleRate * 0.25f));
        }

        static float clampFrequency(float value, float bandwidth, float sampleRate,
                                    float maximumEdgeFrequency) {
            if (!std::isfinite(value)) { value = 1000.0f; }
            const float transitionGuard = std::max(10.0f, bandwidth * 0.25f);
            const float minimumCenter = bandwidth * 0.5f +
                std::max(40.0f, 2.0f * transitionGuard);
            const float edgeLimit = std::min(maximumEdgeFrequency, sampleRate * 0.5f);
            const float maximumCenter = std::max(
                minimumCenter, edgeLimit - bandwidth * 0.5f);
            return std::clamp(value, minimumCenter, maximumCenter);
        }

        static double prewarp(double frequencyHz, double sampleRate) {
            return 2.0 * std::tan(pi * frequencyHz / sampleRate);
        }

        static bool finiteComplex(const Complex& value) {
            return std::isfinite(value.real()) && std::isfinite(value.imag());
        }

        static Complex bilinear(const Complex& value) {
            return (2.0 + value) / (2.0 - value);
        }

        static bool makeChebyshevType2Prototype(
            int order,
            std::array<Complex, maxPrototypeOrder>& zeros,
            int& zeroCount,
            std::array<Complex, maxPrototypeOrder>& poles) {
            if (order < 2 || order > maxPrototypeOrder) { return false; }

            const double rippleFactor = 1.0 /
                std::sqrt(std::pow(10.0, 0.1 * stopbandAttenuationDb) - 1.0);
            const double mu = std::asinh(1.0 / rippleFactor) /
                              static_cast<double>(order);

            zeroCount = 0;
            for (int i = 0; i < order; ++i) {
                const int m = -order + 1 + 2 * i;
                const double theta = pi * static_cast<double>(m) /
                                     (2.0 * static_cast<double>(order));
                poles[i] = -1.0 / std::sinh(Complex(mu, theta));

                // An odd-order prototype has one zero at infinity. It is
                // supplied by the high-pass/band-stop transformation below.
                if ((order % 2) == 0 || m != 0) {
                    const double sine = std::sin(theta);
                    if (std::fabs(sine) < 1.0e-14) { return false; }
                    zeros[zeroCount++] = Complex(0.0, 1.0 / sine);
                }

                if (!finiteComplex(poles[i])) { return false; }
            }

            for (int i = 0; i < zeroCount; ++i) {
                if (!finiteComplex(zeros[i])) { return false; }
            }
            return true;
        }

        static bool pairRoots(
            const std::array<Complex, maxRoots>& roots,
            int rootCount,
            std::array<RootPair, maxSections>& pairs,
            int& pairCount) {
            if (rootCount <= 0 || rootCount > maxRoots) { return false; }

            std::array<bool, maxRoots> used {};
            pairCount = 0;
            for (int i = 0; i < rootCount; ++i) {
                if (used[i]) { continue; }
                if (pairCount >= maxSections) { return false; }

                const Complex root = roots[i];
                int best = -1;
                double bestDistance = std::numeric_limits<double>::max();

                for (int j = i + 1; j < rootCount; ++j) {
                    if (used[j]) { continue; }
                    const bool rootIsReal = std::fabs(root.imag()) < 1.0e-8;
                    const bool candidateIsReal = std::fabs(roots[j].imag()) < 1.0e-8;
                    if (rootIsReal != candidateIsReal) { continue; }
                    const double distance = std::abs(
                        roots[j] - (rootIsReal ? root : std::conj(root)));
                    if (distance < bestDistance) {
                        bestDistance = distance;
                        best = j;
                    }
                }

                pairs[pairCount].first = root;
                if (best >= 0) {
                    pairs[pairCount].second = roots[best];
                    used[best] = true;
                }
                else {
                    // A lone real root is represented as a first-order
                    // section (the second root is zero).
                    if (std::fabs(root.imag()) >= 1.0e-8) { return false; }
                    pairs[pairCount].second = Complex(0.0, 0.0);
                }
                used[i] = true;
                ++pairCount;
            }
            return true;
        }

        bool buildSections(
            const std::array<Complex, maxRoots>& digitalZeros,
            const std::array<Complex, maxRoots>& digitalPoles,
            int rootCount,
            bool normalizeAtNyquist) {
            std::array<RootPair, maxSections> zeroPairs {};
            std::array<RootPair, maxSections> polePairs {};
            int zeroPairCount = 0;
            int polePairCount = 0;
            if (!pairRoots(digitalZeros, rootCount, zeroPairs, zeroPairCount) ||
                !pairRoots(digitalPoles, rootCount, polePairs, polePairCount) ||
                zeroPairCount != polePairCount) {
                return false;
            }

            for (int i = 0; i < rootCount; ++i) {
                if (!finiteComplex(digitalZeros[i]) ||
                    !finiteComplex(digitalPoles[i]) ||
                    std::abs(digitalPoles[i]) >= 1.0) {
                    return false;
                }
            }

            sectionCount = zeroPairCount;
            for (int i = 0; i < sectionCount; ++i) {
                const Complex z1 = zeroPairs[i].first;
                const Complex z2 = zeroPairs[i].second;
                const Complex p1 = polePairs[i].first;
                const Complex p2 = polePairs[i].second;

                sections[i].b0 = 1.0;
                sections[i].b1 = -(z1 + z2).real();
                sections[i].b2 = (z1 * z2).real();
                sections[i].a1 = -(p1 + p2).real();
                sections[i].a2 = (p1 * p2).real();

                if (!std::isfinite(sections[i].b1) ||
                    !std::isfinite(sections[i].b2) ||
                    !std::isfinite(sections[i].a1) ||
                    !std::isfinite(sections[i].a2)) {
                    sectionCount = 0;
                    return false;
                }
            }

            // Normalize the cascade to unity in its low-frequency passband
            // (ordinary band-stop) or high-frequency passband (DC-touching).
            double logarithmicGain = 0.0;
            int gainSign = 1;
            for (int i = 0; i < sectionCount; ++i) {
                const Section& section = sections[i];
                const double numerator = normalizeAtNyquist
                    ? section.b0 - section.b1 + section.b2
                    : section.b0 + section.b1 + section.b2;
                const double denominator = normalizeAtNyquist
                    ? 1.0 - section.a1 + section.a2
                    : 1.0 + section.a1 + section.a2;
                if (std::fabs(numerator) < 1.0e-24 ||
                    std::fabs(denominator) < 1.0e-24) {
                    sectionCount = 0;
                    return false;
                }
                if ((numerator < 0.0) != (denominator < 0.0)) {
                    gainSign = -gainSign;
                }
                logarithmicGain += std::log(std::fabs(denominator)) -
                                   std::log(std::fabs(numerator));
            }

            const double sectionScale = std::exp(
                logarithmicGain / static_cast<double>(sectionCount));
            if (!std::isfinite(sectionScale) || sectionScale <= 0.0) {
                sectionCount = 0;
                return false;
            }
            for (int i = 0; i < sectionCount; ++i) {
                sections[i].b0 *= sectionScale;
                sections[i].b1 *= sectionScale;
                sections[i].b2 *= sectionScale;
            }
            if (gainSign < 0) {
                sections[0].b0 = -sections[0].b0;
                sections[0].b1 = -sections[0].b1;
                sections[0].b2 = -sections[0].b2;
            }
            return true;
        }

        bool designBandStop(float sampleRate, double stopLow, double stopHigh,
                            double guard) {
            const double nyquist = sampleRate * 0.5;
            const double passLow = std::max(
                0.01, stopLow - std::min(guard, stopLow * 0.5));
            const double passHigh = std::min(nyquist - 0.01, stopHigh + guard);
            if (!(passLow < stopLow && passHigh > stopHigh)) { return false; }

            const double pass0 = prewarp(passLow, sampleRate);
            const double pass1 = prewarp(passHigh, sampleRate);
            const double stop0 = prewarp(stopLow, sampleRate);
            const double stop1 = prewarp(stopHigh, sampleRate);
            const double denominator0 = stop0 * stop0 - pass0 * pass1;
            const double denominator1 = stop1 * stop1 - pass0 * pass1;
            if (std::fabs(denominator0) < 1.0e-20 ||
                std::fabs(denominator1) < 1.0e-20) {
                return false;
            }

            const double natural0 = std::fabs(
                stop0 * (pass0 - pass1) / denominator0);
            const double natural1 = std::fabs(
                stop1 * (pass0 - pass1) / denominator1);
            const double natural = std::min(natural0, natural1);
            if (!std::isfinite(natural) || natural <= 1.0) { return false; }

            const double gStop = std::pow(10.0, 0.1 * stopbandAttenuationDb);
            const double gPass = std::pow(10.0, 0.1 * passbandLossDb);
            const double orderRatio = std::acosh(
                std::sqrt((gStop - 1.0) / (gPass - 1.0)));
            const int order = static_cast<int>(std::ceil(
                orderRatio / std::acosh(natural)));
            if (order < 2 || order > maxPrototypeOrder) { return false; }

            const double adjusted = 1.0 / std::cosh(orderRatio / order);
            const double naturalW0 = adjusted * 0.5 * (pass0 - pass1) +
                std::sqrt(adjusted * adjusted * (pass1 - pass0) *
                          (pass1 - pass0) * 0.25 + pass0 * pass1);
            const double naturalW1 = pass0 * pass1 / naturalW0;
            if (!std::isfinite(naturalW0) || !std::isfinite(naturalW1) ||
                !(naturalW0 > 0.0 && naturalW1 > naturalW0)) {
                return false;
            }

            std::array<Complex, maxPrototypeOrder> prototypeZeros {};
            std::array<Complex, maxPrototypeOrder> prototypePoles {};
            int prototypeZeroCount = 0;
            if (!makeChebyshevType2Prototype(
                    order, prototypeZeros, prototypeZeroCount, prototypePoles)) {
                return false;
            }

            const double center = std::sqrt(naturalW0 * naturalW1);
            const double bandwidth = naturalW1 - naturalW0;
            std::array<Complex, maxRoots> digitalZeros {};
            std::array<Complex, maxRoots> digitalPoles {};
            int rootCount = 0;

            for (int i = 0; i < prototypeZeroCount; ++i) {
                const Complex highpassRoot = (bandwidth * 0.5) / prototypeZeros[i];
                const Complex delta = std::sqrt(highpassRoot * highpassRoot - center * center);
                digitalZeros[rootCount++] = bilinear(highpassRoot + delta);
                digitalZeros[rootCount++] = bilinear(highpassRoot - delta);
            }
            for (int i = 0; i < order; ++i) {
                const Complex highpassRoot = (bandwidth * 0.5) / prototypePoles[i];
                const Complex delta = std::sqrt(highpassRoot * highpassRoot - center * center);
                digitalPoles[i] = bilinear(highpassRoot + delta);
                digitalPoles[i + order] = bilinear(highpassRoot - delta);
            }

            const int relativeDegree = order - prototypeZeroCount;
            for (int i = 0; i < relativeDegree; ++i) {
                digitalZeros[rootCount++] = bilinear(Complex(0.0, center));
                digitalZeros[rootCount++] = bilinear(Complex(0.0, -center));
            }

            if (rootCount != order * 2) { return false; }
            return buildSections(digitalZeros, digitalPoles, rootCount, false);
        }


        // When the stopband reaches Nyquist, there is no usable passband above
        // its upper edge. A low-pass response rejects from the bar's lower edge
        // through Nyquist, keeping the complete displayed bar in the stopband.
        bool designLowPass(float sampleRate, double stopEdge, double guard) {
            const double nyquist = sampleRate * 0.5;
            const double passEdge = std::max(
                0.01, stopEdge - std::min(guard, stopEdge * 0.5));
            if (!(passEdge < stopEdge && stopEdge < nyquist)) { return false; }

            const double pass = prewarp(passEdge, sampleRate);
            const double stop = prewarp(stopEdge, sampleRate);
            const double natural = stop / pass;
            if (!std::isfinite(natural) || natural <= 1.0) { return false; }

            const double gStop = std::pow(10.0, 0.1 * stopbandAttenuationDb);
            const double gPass = std::pow(10.0, 0.1 * passbandLossDb);
            const double orderRatio = std::acosh(
                std::sqrt((gStop - 1.0) / (gPass - 1.0)));
            const int order = static_cast<int>(std::ceil(
                orderRatio / std::acosh(natural)));
            if (order < 2 || order > maxPrototypeOrder) { return false; }

            const double cutoff = pass * std::cosh(orderRatio / order);
            if (!std::isfinite(cutoff) || cutoff <= 0.0) { return false; }

            std::array<Complex, maxPrototypeOrder> prototypeZeros {};
            std::array<Complex, maxPrototypeOrder> prototypePoles {};
            int prototypeZeroCount = 0;
            if (!makeChebyshevType2Prototype(
                    order, prototypeZeros, prototypeZeroCount, prototypePoles)) {
                return false;
            }

            std::array<Complex, maxRoots> digitalZeros {};
            std::array<Complex, maxRoots> digitalPoles {};
            int zeroCount = 0;
            for (int i = 0; i < prototypeZeroCount; ++i) {
                digitalZeros[zeroCount++] = bilinear(cutoff * prototypeZeros[i]);
            }
            // The prototype's zeros at infinity map to z=-1 in a low-pass design.
            for (int i = 0; i < order - prototypeZeroCount; ++i) {
                digitalZeros[zeroCount++] = Complex(-1.0, 0.0);
            }
            for (int i = 0; i < order; ++i) {
                digitalPoles[i] = bilinear(cutoff * prototypePoles[i]);
            }

            if (zeroCount != order) { return false; }
            return buildSections(digitalZeros, digitalPoles, order, false);
        }

        bool designHighPass(float sampleRate, double stopHigh, double guard) {
            const double nyquist = sampleRate * 0.5;
            const double passEdge = std::min(nyquist - 0.01, stopHigh + guard);
            if (!(passEdge > stopHigh && stopHigh > 0.0)) { return false; }

            const double pass = prewarp(passEdge, sampleRate);
            const double stop = prewarp(stopHigh, sampleRate);
            const double natural = pass / stop;
            if (!std::isfinite(natural) || natural <= 1.0) { return false; }

            const double gStop = std::pow(10.0, 0.1 * stopbandAttenuationDb);
            const double gPass = std::pow(10.0, 0.1 * passbandLossDb);
            const double orderRatio = std::acosh(
                std::sqrt((gStop - 1.0) / (gPass - 1.0)));
            const int order = static_cast<int>(std::ceil(
                orderRatio / std::acosh(natural)));
            if (order < 2 || order > maxPrototypeOrder) { return false; }

            const double cutoff = pass / std::cosh(orderRatio / order);
            if (!std::isfinite(cutoff) || cutoff <= 0.0) { return false; }

            std::array<Complex, maxPrototypeOrder> prototypeZeros {};
            std::array<Complex, maxPrototypeOrder> prototypePoles {};
            int prototypeZeroCount = 0;
            if (!makeChebyshevType2Prototype(
                    order, prototypeZeros, prototypeZeroCount, prototypePoles)) {
                return false;
            }

            std::array<Complex, maxRoots> digitalZeros {};
            std::array<Complex, maxRoots> digitalPoles {};
            int zeroCount = 0;
            for (int i = 0; i < prototypeZeroCount; ++i) {
                digitalZeros[zeroCount++] = bilinear(cutoff / prototypeZeros[i]);
            }
            for (int i = 0; i < order - prototypeZeroCount; ++i) {
                digitalZeros[zeroCount++] = bilinear(Complex(0.0, 0.0));
            }
            for (int i = 0; i < order; ++i) {
                digitalPoles[i] = bilinear(cutoff / prototypePoles[i]);
            }

            if (zeroCount != order) { return false; }
            return buildSections(digitalZeros, digitalPoles, order, true);
        }

        bool buildCurrentFilter(float sampleRate) {
            sectionCount = 0;
            const double width = currentBandwidth;
            const double center = currentFrequency;
            const double guard = std::max(10.0, width * 0.25);
            const double stopLow = center - width * 0.5;
            const double stopHigh = center + width * 0.5;
            const double nyquist = sampleRate * 0.5;
            if (stopHigh >= nyquist - 0.01) {
                return designLowPass(sampleRate, stopLow, guard);
            }
            return designBandStop(sampleRate, stopLow, stopHigh, guard);
        }

        bool buildCurrentIQFilter(float sampleRate) {
            sectionCount = 0;
            const double guard = std::max(10.0, static_cast<double>(currentBandwidth) * 0.25);
            const double stopHigh = std::max(0.01, static_cast<double>(currentBandwidth) * 0.5);
            return designHighPass(sampleRate, stopHigh, guard);
        }

        void designCurrentIQFilter(float sampleRate) {
            if (!buildCurrentIQFilter(sampleRate)) {
                sectionCount = 0;
                resetFilterState();
            }
        }

        double filterSample(double input, const std::array<Section, maxSections>& bank,
                            int bankCount, std::array<State, maxSections>& state) const {
            if (!std::isfinite(input)) {
                state = {};
                return input;
            }
            double sample = input;
            for (int i = 0; i < bankCount; ++i) {
                const Section& section = bank[i];
                State& delay = state[i];
                const double output = section.b0 * sample + delay.z1;
                const double nextZ1 = section.b1 * sample -
                    section.a1 * output + delay.z2;
                const double nextZ2 = section.b2 * sample -
                    section.a2 * output;
                if (!std::isfinite(output) || !std::isfinite(nextZ1) ||
                    !std::isfinite(nextZ2)) {
                    state = {};
                    return input;
                }
                delay.z1 = nextZ1;
                delay.z2 = nextZ2;
                sample = output;
            }
            return sample;
        }

        double filterSample(double input, std::array<State, maxSections>& state) const {
            return filterSample(input, sections, sectionCount, state);
        }

        void designCurrentFilter(float sampleRate) {
            if (!buildCurrentFilter(sampleRate)) {
                sectionCount = 0;
                resetFilterState();
            }
        }

        void rememberIQSample(double inPhase, double quadrature) {
            inputHistoryLeft[historyWriteIndex] = static_cast<float>(inPhase);
            inputHistoryRight[historyWriteIndex] = static_cast<float>(quadrature);
            historyWriteIndex = (historyWriteIndex + 1) % retuneHistorySamples;
            historyCount = std::min(historyCount + 1, retuneHistorySamples);
        }

        void seedPendingIQFilterStateFromHistory() {
            const int first = (historyWriteIndex - historyCount +
                               retuneHistorySamples) % retuneHistorySamples;
            for (int i = 0; i < historyCount; ++i) {
                const int index = (first + i) % retuneHistorySamples;
                (void)filterSample(inputHistoryLeft[index], pendingSections,
                                   pendingSectionCount, pendingIQInPhaseState);
                (void)filterSample(inputHistoryRight[index], pendingSections,
                                   pendingSectionCount, pendingIQQuadratureState);
            }
        }

        void beginIQFilterTransition(float sampleRate) {
            if (transitionSamplesRemaining > 0) { return; }

            const auto activeSections = sections;
            const int activeCount = sectionCount;
            const auto activeInPhase = iqInPhaseState;
            const auto activeQuadrature = iqQuadratureState;

            designCurrentIQFilter(sampleRate);
            const int candidateCount = sectionCount;
            if (candidateCount > 0) {
                pendingSections = sections;
                pendingSectionCount = candidateCount;
                pendingIQInPhaseState = {};
                pendingIQQuadratureState = {};
                seedPendingIQFilterStateFromHistory();
                pendingBandwidth = currentBandwidth;
                transitionSamplesTotal = std::max(
                    1, static_cast<int>(std::ceil(sampleRate * filterRetuneSeconds)));
                transitionSamplesRemaining = transitionSamplesTotal;
            }

            sections = activeSections;
            sectionCount = activeCount;
            iqInPhaseState = activeInPhase;
            iqQuadratureState = activeQuadrature;
        }

        void finishIQFilterTransition() {
            sections = pendingSections;
            sectionCount = pendingSectionCount;
            iqInPhaseState = pendingIQInPhaseState;
            iqQuadratureState = pendingIQQuadratureState;
            designedBandwidth = pendingBandwidth;
            transitionSamplesRemaining = 0;
            transitionSamplesTotal = 0;
            pendingSectionCount = 0;
        }

        void beginFilterTransition(float sampleRate) {
            if (transitionSamplesRemaining > 0) { return; }

            const auto activeSections = sections;
            const int activeCount = sectionCount;
            const auto activeLeft = leftState;
            const auto activeRight = rightState;

            // Build into the inactive fixed-size bank while the active bank
            // remains intact. Its cloned delay state is blended in over 20 ms.
            designCurrentFilter(sampleRate);
            const int candidateCount = sectionCount;
            if (candidateCount > 0) {
                pendingSections = sections;
                pendingSectionCount = candidateCount;
                pendingLeftState = {};
                pendingRightState = {};
                seedPendingFilterStateFromHistory();
                pendingFrequency = currentFrequency;
                pendingBandwidth = currentBandwidth;
                transitionSamplesTotal = std::max(
                    1, static_cast<int>(std::ceil(sampleRate * filterRetuneSeconds)));
                transitionSamplesRemaining = transitionSamplesTotal;
            }

            sections = activeSections;
            sectionCount = activeCount;
            leftState = activeLeft;
            rightState = activeRight;
        }

        void rememberAudioSample(const dsp::stereo_t& sample) {
            inputHistoryLeft[historyWriteIndex] = sample.l;
            inputHistoryRight[historyWriteIndex] = sample.r;
            historyWriteIndex = (historyWriteIndex + 1) % retuneHistorySamples;
            historyCount = std::min(historyCount + 1, retuneHistorySamples);
        }

        void seedPendingFilterStateFromHistory() {
            const int first = (historyWriteIndex - historyCount +
                               retuneHistorySamples) % retuneHistorySamples;
            for (int i = 0; i < historyCount; ++i) {
                const int index = (first + i) % retuneHistorySamples;
                (void)filterSample(inputHistoryLeft[index], pendingSections,
                                   pendingSectionCount, pendingLeftState);
                (void)filterSample(inputHistoryRight[index], pendingSections,
                                   pendingSectionCount, pendingRightState);
            }
        }

        void finishFilterTransition() {
            sections = pendingSections;
            sectionCount = pendingSectionCount;
            leftState = pendingLeftState;
            rightState = pendingRightState;
            designedFrequency = pendingFrequency;
            designedBandwidth = pendingBandwidth;
            transitionSamplesRemaining = 0;
            transitionSamplesTotal = 0;
            pendingSectionCount = 0;
        }

        void resetFilterState() {
            leftState = {};
            rightState = {};
            iqInPhaseState = {};
            iqQuadratureState = {};
            pendingIQInPhaseState = {};
            pendingIQQuadratureState = {};
            pendingLeftState = {};
            pendingRightState = {};
            transitionSamplesRemaining = 0;
            transitionSamplesTotal = 0;
            pendingSectionCount = 0;
        }

        void resetRuntimeState() {
            wetMix = 0.0f;
            rampTargetEnabled = false;
            rampSamplesRemaining = 0;
            oscillatorPhase = 0.0;
            clearInputHistory();
            resetFilterState();
        }

        void clearInputHistory() {
            historyWriteIndex = 0;
            historyCount = 0;
            inputHistoryLeft = {};
            inputHistoryRight = {};
        }

        static void copyDry(int count, const dsp::stereo_t* input, dsp::stereo_t* output) {
            if (input != output) {
                std::memmove(output, input,
                    static_cast<std::size_t>(count) * sizeof(dsp::stereo_t));
            }
        }

        static void copyDry(int count, const dsp::complex_t* input, dsp::complex_t* output) {
            if (input != output) {
                std::memmove(output, input,
                    static_cast<std::size_t>(count) * sizeof(dsp::complex_t));
            }
        }

        std::atomic<bool> requestedEnabled { false };
        std::atomic<bool> modeAllowed { false };
        std::atomic<std::uint32_t> resetGeneration { 0 };
        std::atomic<float> requestedFrequency { 1000.0f };
        std::atomic<float> requestedBandwidth { 100.0f };
        std::atomic<float> requestedSampleRate { 48000.0f };
        std::atomic<float> requestedMaximumEdgeFrequency { 18000.0f };

        // The state below is exclusively owned by the existing DSP process thread.
        float appliedSampleRate = 0.0f;
        std::uint32_t appliedResetGeneration = 0;
        float currentFrequency = 1000.0f;
        float currentBandwidth = 100.0f;
        float wetMix = 0.0f;
        bool rampTargetEnabled = false;
        int rampSamplesRemaining = 0;
        int sectionCount = 0;
        std::array<Section, maxSections> sections {};
        std::array<State, maxSections> leftState {};
        std::array<State, maxSections> rightState {};
        std::array<Section, maxSections> pendingSections {};
        int pendingSectionCount = 0;
        std::array<State, maxSections> pendingLeftState {};
        std::array<State, maxSections> pendingRightState {};
        int transitionSamplesRemaining = 0;
        int transitionSamplesTotal = 0;
        float designedFrequency = 1000.0f;
        float designedBandwidth = 100.0f;
        float pendingFrequency = 1000.0f;
        float pendingBandwidth = 100.0f;
        std::array<State, maxSections> iqInPhaseState {};
        std::array<State, maxSections> iqQuadratureState {};
        std::array<State, maxSections> pendingIQInPhaseState {};
        std::array<State, maxSections> pendingIQQuadratureState {};
        std::array<float, retuneHistorySamples> inputHistoryLeft {};
        std::array<float, retuneHistorySamples> inputHistoryRight {};
        int historyWriteIndex = 0;
        int historyCount = 0;
        double oscillatorPhase = 0.0;
    };

}
