#include "audio_notch.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <thread>

static constexpr double pi = 3.1415926535897932384626433832795;

static double responseDb(float sampleRate, float centerHz, float bandwidthHz,
                         float testHz, int durationSeconds = 3,
                         int measurementStartSeconds = 1,
                         float maximumEdgeFrequency = 18000.0f) {
    radio::AudioNotchCore notch;
    notch.setSampleRate(sampleRate);
    notch.setMaximumEdgeFrequency(maximumEdgeFrequency);
    notch.setFrequency(centerHz);
    notch.setBandwidth(bandwidthHz);
    notch.setModeAllowed(true);
    notch.setEnabled(true);

    constexpr int blockSize = 257;
    std::array<dsp::stereo_t, blockSize> input {};
    std::array<dsp::stereo_t, blockSize> output {};
    const int totalSamples = static_cast<int>(sampleRate * durationSeconds);
    const int measurementStart = static_cast<int>(sampleRate * measurementStartSeconds);
    double outputEnergy = 0.0;
    std::size_t measuredSamples = 0;

    for (int offset = 0; offset < totalSamples; offset += blockSize) {
        const int count = std::min(blockSize, totalSamples - offset);
        for (int i = 0; i < count; ++i) {
            const double phase = 2.0 * pi * testHz * (offset + i) / sampleRate;
            const float value = static_cast<float>(0.1 * std::sin(phase));
            input[i] = { value, value * 0.7f };
        }

        notch.process(count, input.data(), output.data());
        for (int i = 0; i < count; ++i) {
            if (offset + i >= measurementStart) {
                outputEnergy += static_cast<double>(output[i].l) * output[i].l;
                ++measuredSamples;
            }
        }
    }

    const double outputRms = std::sqrt(outputEnergy / measuredSamples);
    const double inputRms = 0.1 / std::sqrt(2.0);
    return 20.0 * std::log10(outputRms / inputRms);
}

static double dcResponseDb(float sampleRate, float centerHz, float bandwidthHz,
                           int durationSeconds = 3,
                           int measurementStartSeconds = 1) {
    radio::AudioNotchCore notch;
    notch.setSampleRate(sampleRate);
    notch.setFrequency(centerHz);
    notch.setBandwidth(bandwidthHz);
    notch.setModeAllowed(true);
    notch.setEnabled(true);

    constexpr int blockSize = 257;
    std::array<dsp::stereo_t, blockSize> input {};
    std::array<dsp::stereo_t, blockSize> output {};
    const int totalSamples = static_cast<int>(sampleRate * durationSeconds);
    const int measurementStart = static_cast<int>(sampleRate * measurementStartSeconds);
    double outputEnergy = 0.0;
    std::size_t measuredSamples = 0;

    input.fill(dsp::stereo_t{ 0.1f, -0.05f });
    for (int offset = 0; offset < totalSamples; offset += blockSize) {
        const int count = std::min(blockSize, totalSamples - offset);
        notch.process(count, input.data(), output.data());
        for (int i = 0; i < count; ++i) {
            if (offset + i >= measurementStart) {
                outputEnergy += static_cast<double>(output[i].l) * output[i].l;
                ++measuredSamples;
            }
        }
    }

    const double outputRms = std::sqrt(outputEnergy / measuredSamples);
    return 20.0 * std::log10(outputRms / 0.1);
}

static double twoFilterResponseDb(float sampleRate, float testHz) {
    radio::AudioNotchCore first;
    radio::AudioNotchCore second;
    for (auto* filter : { &first, &second }) {
        filter->setSampleRate(sampleRate);
        filter->setBandwidth(100.0f);
        filter->setModeAllowed(true);
        filter->setEnabled(true);
    }
    first.setFrequency(1000.0f);
    second.setFrequency(3000.0f);

    constexpr int blockSize = 257;
    std::array<dsp::stereo_t, blockSize> input {};
    std::array<dsp::stereo_t, blockSize> middle {};
    std::array<dsp::stereo_t, blockSize> output {};
    const int totalSamples = static_cast<int>(sampleRate * 3.0f);
    const int measurementStart = static_cast<int>(sampleRate * 1.0f);
    double outputEnergy = 0.0;
    std::size_t measuredSamples = 0;

    for (int offset = 0; offset < totalSamples; offset += blockSize) {
        const int count = std::min(blockSize, totalSamples - offset);
        for (int i = 0; i < count; ++i) {
            const double phase = 2.0 * pi * testHz * (offset + i) / sampleRate;
            const float value = static_cast<float>(0.1 * std::sin(phase));
            input[i] = { value, value };
        }
        first.process(count, input.data(), middle.data());
        second.process(count, middle.data(), output.data());
        for (int i = 0; i < count; ++i) {
            if (offset + i >= measurementStart) {
                outputEnergy += static_cast<double>(output[i].l) * output[i].l;
                ++measuredSamples;
            }
        }
    }

    const double outputRms = std::sqrt(outputEnergy / measuredSamples);
    return 20.0 * std::log10(outputRms / (0.1 / std::sqrt(2.0)));
}

static void testFullStopbandRejection() {
    struct TestBand {
        float sampleRate;
        float center;
        float width;
        int duration;
    };

    for (const auto& band : {
            TestBand{ 48000.0f, 1000.0f, 100.0f, 3 },
            TestBand{ 44100.0f, 1375.0f, 75.0f, 3 },
            TestBand{ 96000.0f, 2400.0f, 120.0f, 3 },
            TestBand{ 48000.0f, 1000.0f, 10.0f, 3 },
            TestBand{ 48000.0f, 50.0f, 10.0f, 5 },
            TestBand{ 48000.0f, 100.0f, 20.0f, 4 },
            TestBand{ 48000.0f, 7000.0f, 10.0f, 3 }}) {
        const float low = band.center - band.width * 0.5f;
        // Sample the complete visible stopband densely, including both edges.
        for (int point = 0; point <= 10; ++point) {
            const float frequency = low + band.width * static_cast<float>(point) / 10.0f;
            const double rejection = responseDb(
                band.sampleRate, band.center, band.width,
                frequency, band.duration, band.duration / 2);
            std::printf(
                "band %.1f +/- %.1f Hz, test %.2f Hz: %.2f dB\n",
                band.center, band.width * 0.5f, frequency, rejection);
            assert(rejection <= -110.0);
        }
    }
    std::puts("OK: the complete displayed stopband reaches at least 110 dB rejection");
}

static void testDemodulatorBoundaryGuard() {
    const double minimumCenter = 45.0;
    const double dcResponse = dcResponseDb(48000.0f, minimumCenter, 10.0f, 3, 1);
    // Low-frequency poles have a longer settling time; measure only after
    // a full three-second warm-up so the assertion reflects steady-state rejection.
    const double centerRejection = responseDb(
        48000.0f, minimumCenter, 10.0f, minimumCenter, 5, 3);
    std::printf("Boundary DC: %.3f dB; notch center: %.2f dB\n",
                dcResponse, centerRejection);
    assert(dcResponse > -0.25 && dcResponse < 0.1);
    assert(centerRejection <= -110.0);
    std::puts("OK: the notch remains separated from the demodulator boundary");
}

static void testPassbandAndTransitionGuard() {
    // The notch is configured at 1500 +/- 50 Hz. Its one-width transition
    // guard is outside the displayed bar and reaches the 0.1 dB passband limit.
    const double lowerGuard = responseDb(48000.0f, 1500.0f, 100.0f, 1350.0f);
    const double upperGuard = responseDb(48000.0f, 1500.0f, 100.0f, 1650.0f);
    const double lowerFar = responseDb(48000.0f, 1500.0f, 100.0f, 1000.0f);
    const double upperFar = responseDb(48000.0f, 1500.0f, 100.0f, 2000.0f);
    std::printf(
        "transition guard: %.3f/%.3f dB, far passband: %.3f/%.3f dB\n",
        lowerGuard, upperGuard, lowerFar, upperFar);
    assert(lowerGuard > -0.25 && lowerGuard < 0.1);
    assert(upperGuard > -0.25 && upperGuard < 0.1);
    assert(lowerFar > -0.25 && lowerFar < 0.1);
    assert(upperFar > -0.25 && upperFar < 0.1);
    std::puts("OK: the transition is outside the selected band and distant audio is preserved");
}


static double measureIQToneThroughNotch(radio::AudioNotchCore& notch,
                                        float sampleRate, float frequencyHz,
                                        int sidebandSign) {
    constexpr int blockSize = 257;
    std::array<dsp::complex_t, blockSize> input {};
    std::array<dsp::complex_t, blockSize> output {};
    const int totalSamples = static_cast<int>(sampleRate * 2.0f);
    const int measurementStart = static_cast<int>(sampleRate);
    double energy = 0.0;
    std::size_t samples = 0;
    for (int offset = 0; offset < totalSamples; offset += blockSize) {
        const int count = std::min(blockSize, totalSamples - offset);
        for (int i = 0; i < count; ++i) {
            const double phase = 2.0 * pi * frequencyHz * (offset + i) / sampleRate;
            input[i] = {
                static_cast<float>(0.1 * std::cos(phase)),
                static_cast<float>(0.1 * std::sin(phase))
            };
        }
        notch.processIQ(count, input.data(), output.data(), sidebandSign);
        for (int i = 0; i < count; ++i) {
            if (offset + i >= measurementStart) {
                energy += static_cast<double>(output[i].re) * output[i].re +
                          static_cast<double>(output[i].im) * output[i].im;
                ++samples;
            }
        }
    }
    return 20.0 * std::log10(std::sqrt(energy / samples) / 0.1);
}

static void testIndependentAMSidebandIQNotches() {
    constexpr float sampleRate = 15000.0f;
    constexpr float offsetHz = 3000.0f;
    constexpr float widthHz = 100.0f;

    radio::AudioNotchCore lower;
    lower.setSampleRate(sampleRate);
    lower.setFrequency(offsetHz);
    lower.setBandwidth(widthHz);
    lower.setModeAllowed(true);
    lower.setEnabled(true);
    const double lowerRejected = measureIQToneThroughNotch(lower, sampleRate, -offsetHz, -1);
    const double upperPreserved = measureIQToneThroughNotch(lower, sampleRate, +offsetHz, -1);
    const double carrierPreserved = measureIQToneThroughNotch(lower, sampleRate, 0.0f, -1);
    std::printf("AM lower IQ notch: lower %.2f dB, upper %.2f dB, carrier %.2f dB\n",
                lowerRejected, upperPreserved, carrierPreserved);
    assert(lowerRejected <= -110.0);
    assert(upperPreserved > -0.5 && upperPreserved < 0.5);
    assert(carrierPreserved > -0.5 && carrierPreserved < 0.5);

    radio::AudioNotchCore upper;
    upper.setSampleRate(sampleRate);
    upper.setFrequency(offsetHz);
    upper.setBandwidth(widthHz);
    upper.setModeAllowed(true);
    upper.setEnabled(true);
    const double upperRejected = measureIQToneThroughNotch(upper, sampleRate, +offsetHz, +1);
    const double lowerPreserved = measureIQToneThroughNotch(upper, sampleRate, -offsetHz, +1);
    std::printf("AM upper IQ notch: upper %.2f dB, lower %.2f dB\n",
                upperRejected, lowerPreserved);
    assert(upperRejected <= -110.0);
    assert(lowerPreserved > -0.5 && lowerPreserved < 0.5);
    std::puts("OK: AM IQ filters independently reject the lower and upper sidebands");
}


static void testSSBMaximumEdgeAt12kHz() {
    constexpr float sampleRate = 24000.0f;
    constexpr float bandwidth = 500.0f;
    constexpr float maximumEdge = 12000.0f;
    constexpr float maximumCenter = maximumEdge - bandwidth * 0.5f;

    const double lowerStopEdge = responseDb(
        sampleRate, 18000.0f, bandwidth, maximumCenter - bandwidth * 0.5f,
        4, 2, maximumEdge);
    const double upperStopEdge = responseDb(
        sampleRate, 18000.0f, bandwidth, maximumEdge - 10.0f,
        4, 2, maximumEdge);
    const double passbandEdge = responseDb(
        sampleRate, 18000.0f, bandwidth,
        maximumCenter - bandwidth * 0.5f - 125.0f, 4, 2, maximumEdge);

    std::printf("SSB 12 kHz edge: lower %.2f dB, upper %.2f dB, transition %.3f dB\n",
                lowerStopEdge, upperStopEdge, passbandEdge);
    assert(lowerStopEdge <= -110.0);
    assert(upperStopEdge <= -110.0);
    assert(passbandEdge > -0.25 && passbandEdge < 0.1);
    std::puts("OK: USB/LSB notch reaches the complete 12 kHz edge without exceeding it");
}

static void testAMMaximumSidebandEdgeAt7k5() {
    constexpr float sampleRate = 15000.0f;
    constexpr float maximumEdge = 7500.0f;
    constexpr float bandwidth = 500.0f;
    constexpr float requestedCenter = 10000.0f;
    constexpr float maximumCenter = maximumEdge - bandwidth * 0.5f;

    radio::AudioNotchCore lower;
    lower.setSampleRate(sampleRate);
    lower.setMaximumEdgeFrequency(maximumEdge);
    lower.setFrequency(requestedCenter);
    lower.setBandwidth(bandwidth);
    lower.setModeAllowed(true);
    lower.setEnabled(true);
    const double lowerEdgeRejected =
        measureIQToneThroughNotch(lower, sampleRate, -7400.0f, -1);
    const double lowerInnerPassband =
        measureIQToneThroughNotch(lower, sampleRate, -6500.0f, -1);

    radio::AudioNotchCore upper;
    upper.setSampleRate(sampleRate);
    upper.setMaximumEdgeFrequency(maximumEdge);
    upper.setFrequency(requestedCenter);
    upper.setBandwidth(bandwidth);
    upper.setModeAllowed(true);
    upper.setEnabled(true);
    const double upperEdgeRejected =
        measureIQToneThroughNotch(upper, sampleRate, +7400.0f, +1);
    const double upperInnerPassband =
        measureIQToneThroughNotch(upper, sampleRate, +6500.0f, +1);

    std::printf("AM 7.5 kHz edge (CF %.0f Hz): lower %.2f / %.2f dB, upper %.2f / %.2f dB\n",
                maximumCenter, lowerEdgeRejected, lowerInnerPassband,
                upperEdgeRejected, upperInnerPassband);
    assert(lowerEdgeRejected <= -110.0);
    assert(upperEdgeRejected <= -110.0);
    assert(lowerInnerPassband > -0.5 && lowerInnerPassband < 0.5);
    assert(upperInnerPassband > -0.5 && upperInnerPassband < 0.5);
    std::puts("OK: AM lower and upper notches independently reach their 7.5 kHz sideband edges");
}

static void testAMUpperSidebandLiveRetuneInPlace() {
    constexpr float sampleRate = 15000.0f;
    constexpr int blockSize = 128;

    radio::AudioNotchCore lower;
    radio::AudioNotchCore upper;
    for (auto* notch : { &lower, &upper }) {
        notch->setSampleRate(sampleRate);
        notch->setMaximumEdgeFrequency(sampleRate * 0.5f);
        notch->setModeAllowed(true);
        notch->setEnabled(true);
    }
    lower.setFrequency(3200.0f);
    lower.setBandwidth(120.0f);
    upper.setFrequency(3600.0f);
    upper.setBandwidth(120.0f);

    std::array<dsp::complex_t, blockSize> input {};
    std::array<dsp::complex_t, blockSize> intermediate {};
    input.fill(dsp::complex_t{ 1.0f, 0.0f });

    auto processBlock = [&] {
        lower.processIQ(blockSize, input.data(), intermediate.data(), -1);
        // Match the AM production path: the upper-sideband filter is the
        // second stage and processes the first stage's buffer in place.
        upper.processIQ(blockSize, intermediate.data(), intermediate.data(), +1);
    };

    for (int block = 0; block < 160; ++block) { processBlock(); }

    double referenceMagnitude = 0.0;
    for (const auto& sample : intermediate) {
        referenceMagnitude += std::hypot(sample.re, sample.im);
    }
    referenceMagnitude /= blockSize;

    double minimumMagnitude = std::numeric_limits<double>::max();
    double maximumMagnitude = 0.0;
    for (int block = 0; block < 320; ++block) {
        const float width = 10.0f + static_cast<float>((block * 137) % 490);
        const float frequency = 900.0f + static_cast<float>((block * 251) % 6200);
        upper.setBandwidth(width);
        upper.setFrequency(frequency);
        processBlock();

        for (const auto& sample : intermediate) {
            assert(std::isfinite(sample.re) && std::isfinite(sample.im));
            const double magnitude = std::hypot(sample.re, sample.im);
            minimumMagnitude = std::min(minimumMagnitude, magnitude);
            maximumMagnitude = std::max(maximumMagnitude, magnitude);
        }
    }

    std::printf(
        "AM upper in-place retune: carrier reference %.4f, range %.4f..%.4f\n",
        referenceMagnitude, minimumMagnitude, maximumMagnitude);
    assert(minimumMagnitude > referenceMagnitude * 0.90);
    assert(maximumMagnitude < referenceMagnitude * 1.10);
    std::puts("OK: AM upper-sideband width/frequency retuning stays smooth in the second in-place IQ stage");
}

static void testNearBoundaryRetuneRemainsFinite() {
    for (const float width : { 10.0f, 500.0f }) {
        radio::AudioNotchCore notch;
        notch.setSampleRate(48000.0f);
        notch.setBandwidth(width);
        const float guard = std::max(10.0f, width * 0.25f);
        const float minimumCenter = width * 0.5f + 2.0f * guard;
        notch.setFrequency(minimumCenter);
        notch.setModeAllowed(true);
        notch.setEnabled(true);

        constexpr int blockSize = 256;
        std::array<dsp::stereo_t, blockSize> input {};
        std::array<dsp::stereo_t, blockSize> output {};
        double peak = 0.0;
        int absoluteSample = 0;
        for (int block = 0; block < 500; ++block) {
            const float progress = (block < 250)
                ? static_cast<float>(block) / 249.0f
                : static_cast<float>(499 - block) / 249.0f;
            notch.setFrequency(minimumCenter + progress * 1800.0f);
            for (int i = 0; i < blockSize; ++i, ++absoluteSample) {
                const float value = static_cast<float>(
                    0.1 * std::sin(2.0 * pi * 1200.0 * absoluteSample / 48000.0));
                input[i] = { value, value };
            }
            notch.process(blockSize, input.data(), output.data());
            for (const auto& sample : output) {
                assert(std::isfinite(sample.l) && std::isfinite(sample.r));
                peak = std::max(peak, static_cast<double>(
                    std::max(std::fabs(sample.l), std::fabs(sample.r))));
            }
        }
        std::fprintf(stderr, "Near-boundary sweep width %.0f Hz: peak %.6f\n",
                     width, peak);
        assert(peak < 0.25);
    }
    std::puts("OK: narrow and wide notches sweep near the red boundary without runaway peaks");
}


static void testRetunePassbandContinuity() {
    for (const float width : { 10.0f, 500.0f }) {
        radio::AudioNotchCore notch;
        notch.setSampleRate(48000.0f);
        notch.setBandwidth(width);
        const float guard = std::max(10.0f, width * 0.25f);
        const float minimumCenter = width * 0.5f +
            std::max(40.0f, 2.0f * guard);
        notch.setFrequency(minimumCenter);
        notch.setModeAllowed(true);
        notch.setEnabled(true);

        constexpr int blockSize = 256;
        constexpr int measurementWindow = 480; // 10 ms, 100 cycles at 10 kHz
        std::array<dsp::stereo_t, blockSize> input {};
        std::array<dsp::stereo_t, blockSize> output {};
        double inputEnergy = 0.0;
        double outputEnergy = 0.0;
        double maximumWindowRmsError = 0.0;
        int windowSamples = 0;
        int absoluteSample = 0;

        for (int block = 0; block < 650; ++block) {
            const float progress = (block < 325)
                ? static_cast<float>(block) / 324.0f
                : static_cast<float>(649 - block) / 324.0f;
            notch.setFrequency(minimumCenter + progress * 1800.0f);

            for (int i = 0; i < blockSize; ++i, ++absoluteSample) {
                const float expected = static_cast<float>(
                    0.1 * std::sin(2.0 * pi * 10000.0 * absoluteSample / 48000.0));
                input[i] = { expected, expected };
            }
            notch.process(blockSize, input.data(), output.data());

            if (absoluteSample < 48000) { continue; }
            for (int i = 0; i < blockSize; ++i) {
                inputEnergy += static_cast<double>(input[i].l) * input[i].l;
                outputEnergy += static_cast<double>(output[i].l) * output[i].l;
                ++windowSamples;
                if (windowSamples == measurementWindow) {
                    const double inputRms = std::sqrt(inputEnergy / measurementWindow);
                    const double outputRms = std::sqrt(outputEnergy / measurementWindow);
                    maximumWindowRmsError = std::max(
                        maximumWindowRmsError, std::fabs(outputRms - inputRms));
                    inputEnergy = 0.0;
                    outputEnergy = 0.0;
                    windowSamples = 0;
                }
            }
        }

        std::fprintf(stderr,
            "Retune passband continuity width %.0f Hz: max 10 ms RMS error %.6f\n",
            width, maximumWindowRmsError);
        assert(maximumWindowRmsError < 0.0015);
    }
    std::puts("OK: coefficient retuning preserves a distant continuous passband tone");
}

static void testTwoIndependentFilters() {
    const double firstBand = twoFilterResponseDb(48000.0f, 1000.0f);
    const double secondBand = twoFilterResponseDb(48000.0f, 3000.0f);
    std::printf("two-notch cascade: 1 kHz %.2f dB, 3 kHz %.2f dB\n",
                firstBand, secondBand);
    assert(firstBand <= -110.0);
    assert(secondBand <= -110.0);
    std::puts("OK: two independent filters reject their own selected bands");
}

static double measureToneThroughNotch(radio::AudioNotchCore& notch,
                                       float sampleRate, float frequencyHz) {
    constexpr int blockSize = 257;
    std::array<dsp::stereo_t, blockSize> input {};
    std::array<dsp::stereo_t, blockSize> output {};
    const int totalSamples = static_cast<int>(sampleRate * 2.0f);
    const int measurementStart = static_cast<int>(sampleRate * 1.0f);
    double outputEnergy = 0.0;
    std::size_t measuredSamples = 0;

    for (int offset = 0; offset < totalSamples; offset += blockSize) {
        const int count = std::min(blockSize, totalSamples - offset);
        for (int i = 0; i < count; ++i) {
            const double phase = 2.0 * pi * frequencyHz * (offset + i) / sampleRate;
            const float value = static_cast<float>(0.1 * std::sin(phase));
            input[i] = { value, value };
        }
        notch.process(count, input.data(), output.data());
        for (int i = 0; i < count; ++i) {
            if (offset + i >= measurementStart) {
                outputEnergy += static_cast<double>(output[i].l) * output[i].l;
                ++measuredSamples;
            }
        }
    }

    const double outputRms = std::sqrt(outputEnergy / measuredSamples);
    return 20.0 * std::log10(outputRms / (0.1 / std::sqrt(2.0)));
}

static void testRapidModeSwitchClearsPreviousFilterState() {
    radio::AudioNotchCore notch;
    notch.setSampleRate(48000.0f);
    notch.setFrequency(1000.0f);
    notch.setBandwidth(100.0f);
    notch.setModeAllowed(true);
    notch.setEnabled(true);

    const double oldFilterRejection =
        measureToneThroughNotch(notch, 48000.0f, 1000.0f);
    assert(oldFilterRejection <= -100.0);

    // No audio packet is processed while the mode is temporarily disallowed.
    notch.setModeAllowed(false);
    notch.setFrequency(3000.0f);
    notch.setModeAllowed(true);

    const double passbandResponse =
        measureToneThroughNotch(notch, 48000.0f, 1000.0f);
    std::printf("1 kHz response after 1 kHz -> 3 kHz mode switch: %.3f dB\n",
                passbandResponse);
    assert(passbandResponse > -0.5 && passbandResponse < 0.5);

    const double newFilterRejection =
        measureToneThroughNotch(notch, 48000.0f, 3000.0f);
    assert(newFilterRejection <= -110.0);
    std::puts("OK: rapid mode changes discard stale filter state and restore smoothly");
}

static void testExactDryBypassAndModeGate() {
    radio::AudioNotchCore notch;
    std::array<dsp::stereo_t, 257> input {};
    std::array<dsp::stereo_t, 257> output {};
    for (std::size_t i = 0; i < input.size(); ++i) {
        input[i] = {
            static_cast<float>(i) * 0.0031f - 0.2f,
            0.15f - static_cast<float>(i) * 0.0017f
        };
    }

    notch.process(static_cast<int>(input.size()), input.data(), output.data());
    assert(std::memcmp(input.data(), output.data(), sizeof(input)) == 0);

    notch.setModeAllowed(true);
    notch.setEnabled(true);
    notch.setFrequency(1000.0f);
    notch.setBandwidth(100.0f);
    for (int i = 0; i < 300; ++i) {
        notch.process(static_cast<int>(input.size()), input.data(), output.data());
    }

    // An unsupported mode is a hard dry path on the very first block.
    notch.setModeAllowed(false);
    notch.process(static_cast<int>(input.size()), input.data(), output.data());
    assert(std::memcmp(input.data(), output.data(), sizeof(input)) == 0);

    // Returning to an allowed mode with the control disabled is bit-exact dry.
    notch.setModeAllowed(true);
    notch.setEnabled(false);
    notch.process(static_cast<int>(input.size()), input.data(), output.data());
    assert(std::memcmp(input.data(), output.data(), sizeof(input)) == 0);
    std::puts("OK: disabled and unsupported-mode paths are bit-exact dry audio");
}

static void testSmoothToggleAndRestoredExactAudio() {
    radio::AudioNotchCore notch;
    notch.setModeAllowed(true);
    notch.setFrequency(1000.0f);
    notch.setBandwidth(100.0f);

    constexpr int blockSize = 128;
    std::array<dsp::stereo_t, blockSize> input {};
    std::array<dsp::stereo_t, blockSize> output {};
    float previous = 0.0f;
    float largestStep = 0.0f;
    int absoluteSample = 0;

    for (int block = 0; block < 120; ++block) {
        for (int i = 0; i < blockSize; ++i, ++absoluteSample) {
            const float sample = static_cast<float>(
                0.1 * std::sin(2.0 * pi * 1000.0 * absoluteSample / 48000.0));
            input[i] = { sample, sample * 0.5f };
        }
        if (block == 10) { notch.setEnabled(true); }
        if (block == 80) { notch.setEnabled(false); }
        notch.process(blockSize, input.data(), output.data());
        for (const auto& sample : output) {
            largestStep = std::max(largestStep, std::fabs(sample.l - previous));
            previous = sample.l;
        }
    }
    assert(largestStep < 0.03f);

    for (int i = 0; i < blockSize; ++i) {
        input[i] = {
            static_cast<float>(i) * 0.0031f - 0.2f,
            0.15f - static_cast<float>(i) * 0.0017f
        };
    }
    notch.process(blockSize, input.data(), output.data());
    assert(std::memcmp(input.data(), output.data(), sizeof(input)) == 0);
    std::puts("OK: toggling is click-smoothed and completed bypass restores bit-exact audio");
}

static void testInPlaceAndStereoIndependence() {
    radio::AudioNotchCore notch;
    notch.setModeAllowed(true);
    notch.setEnabled(true);
    notch.setFrequency(1200.0f);
    notch.setBandwidth(80.0f);

    std::array<dsp::stereo_t, 512> samples {};
    for (int i = 0; i < static_cast<int>(samples.size()); ++i) {
        samples[i] = {
            static_cast<float>(0.1 * std::sin(2.0 * pi * 1200.0 * i / 48000.0)),
            0.0f
        };
    }
    for (int block = 0; block < 100; ++block) {
        notch.process(static_cast<int>(samples.size()), samples.data(), samples.data());
        for (const auto& sample : samples) {
            assert(std::isfinite(sample.l));
            assert(sample.r == 0.0f);
        }
    }
    std::puts("OK: in-place processing works and the right channel has independent state");
}

static void testRateChangesAndParameterConcurrency() {
    radio::AudioNotchCore notch;
    notch.setModeAllowed(true);
    notch.setEnabled(true);

    std::atomic<bool> start { false };
    std::thread writer([&] {
        while (!start.load(std::memory_order_acquire)) { std::this_thread::yield(); }
        for (int i = 0; i < 8000; ++i) {
            notch.setFrequency(100.0f + static_cast<float>((i * 37) % 12000));
            notch.setBandwidth(10.0f + static_cast<float>(i % 300));
            if ((i % 97) == 0) { notch.setEnabled((i & 1) != 0); }
            if ((i % 211) == 0) { notch.setModeAllowed((i & 1) == 0); }
        }
    });

    constexpr int blockSize = 256;
    std::array<dsp::stereo_t, blockSize> input {};
    std::array<dsp::stereo_t, blockSize> output {};
    start.store(true, std::memory_order_release);
    for (int block = 0; block < 8000; ++block) {
        if (block == 2000) { notch.setSampleRate(44100.0f); }
        if (block == 4000) { notch.setSampleRate(96000.0f); }
        if (block == 6000) { notch.setSampleRate(48000.0f); }
        for (int i = 0; i < blockSize; ++i) {
            const float sample = static_cast<float>(
                0.1 * std::sin(2.0 * pi * 700.0 * (block * blockSize + i) / 48000.0));
            input[i] = { sample, -sample * 0.5f };
        }
        notch.process(blockSize, input.data(), output.data());
        for (const auto& sample : output) {
            assert(std::isfinite(sample.l));
            assert(std::isfinite(sample.r));
        }
    }
    writer.join();
    std::puts("OK: concurrent UI updates and repeated 44.1/48/96 kHz changes remain finite");
}

int main() {
    testFullStopbandRejection();
    testDemodulatorBoundaryGuard();
    testIndependentAMSidebandIQNotches();
    testSSBMaximumEdgeAt12kHz();
    testAMMaximumSidebandEdgeAt7k5();
    testAMUpperSidebandLiveRetuneInPlace();
    testNearBoundaryRetuneRemainsFinite();
    testRetunePassbandContinuity();
    testPassbandAndTransitionGuard();
    testTwoIndependentFilters();
    testRapidModeSwitchClearsPreviousFilterState();
    testExactDryBypassAndModeGate();
    testSmoothToggleAndRestoredExactAudio();
    testInPlaceAndStereoIndependence();
    testRateChangesAndParameterConcurrency();
    return 0;
}
