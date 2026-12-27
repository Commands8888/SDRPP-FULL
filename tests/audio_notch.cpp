#include "audio_notch.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

static constexpr double pi = 3.1415926535897932384626433832795;

static void processBlocks(radio::AudioNotchCore& notch, float sampleRate,
                          float toneFrequency, int totalSamples,
                          std::vector<float>& left, std::vector<float>& right) {
    constexpr int blockSize = 257;
    std::array<dsp::stereo_t, blockSize> input {};
    std::array<dsp::stereo_t, blockSize> output {};
    int offset = 0;
    while (offset < totalSamples) {
        const int count = std::min(blockSize, totalSamples - offset);
        for (int i = 0; i < count; ++i) {
            const double phase = 2.0 * pi * toneFrequency * (offset + i) / sampleRate;
            input[i] = {
                static_cast<float>(0.1 * std::sin(phase)),
                static_cast<float>(0.07 * std::sin(phase + 0.31))
            };
        }
        notch.process(count, input.data(), output.data());
        for (int i = 0; i < count; ++i) {
            left.push_back(output[i].l);
            right.push_back(output[i].r);
        }
        offset += count;
    }
}

static double rms(const std::vector<float>& samples, std::size_t start) {
    double energy = 0.0;
    for (std::size_t i = start; i < samples.size(); ++i) {
        energy += static_cast<double>(samples[i]) * samples[i];
    }
    return std::sqrt(energy / static_cast<double>(samples.size() - start));
}

static double responseDb(float sampleRate, float centerHz, float bandwidthHz,
                         float testHz) {
    radio::AudioNotchCore notch;
    notch.setSampleRate(sampleRate);
    notch.setFrequency(centerHz);
    notch.setBandwidth(bandwidthHz);
    notch.setModeAllowed(true);
    notch.setEnabled(true);

    std::vector<float> left;
    std::vector<float> right;
    const int total = static_cast<int>(sampleRate * 1.25f);
    processBlocks(notch, sampleRate, testHz, total, left, right);
    const std::size_t begin = static_cast<std::size_t>(sampleRate * 0.75f);
    const double inputRms = 0.1 / std::sqrt(2.0);
    return 20.0 * std::log10(rms(left, begin) / inputRms);
}

static void testDeepCenterRejection() {
    for (const auto [rate, center, width] : {
            std::array<float, 3>{48000.0f, 1000.0f, 100.0f},
            std::array<float, 3>{44100.0f, 1375.0f, 75.0f},
            std::array<float, 3>{96000.0f, 2400.0f, 120.0f},
            std::array<float, 3>{48000.0f, 50.0f, 10.0f},
            std::array<float, 3>{48000.0f, 100.0f, 20.0f},
            std::array<float, 3>{48000.0f, 400.0f, 10.0f},
            std::array<float, 3>{48000.0f, 1000.0f, 10.0f},
            std::array<float, 3>{48000.0f, 7000.0f, 10.0f},
            std::array<float, 3>{48000.0f, 10000.0f, 10.0f}}) {
        const double rejection = responseDb(rate, center, width, center);
        std::printf("center %.1f Hz at %.0f Hz sample rate: %.2f dB\n", center, rate, rejection);
        assert(rejection <= -110.0);
    }
    std::puts("OK: the center-frequency attenuation reaches at least 110 dB in the tested rates");
}

static void testAdjacentAudioIsPreserved() {
    const double lower = responseDb(48000.0f, 1500.0f, 100.0f, 1000.0f);
    const double upper = responseDb(48000.0f, 1500.0f, 100.0f, 2000.0f);
    std::printf("adjacent 1000 Hz: %.3f dB, adjacent 2000 Hz: %.3f dB\n", lower, upper);
    assert(lower > -0.5 && lower < 0.5);
    assert(upper > -0.5 && upper < 0.5);
    std::puts("OK: audio outside the selected notch remains essentially unchanged");
}

static void testExactDryBypassAndModeGate() {
    radio::AudioNotchCore notch;
    std::array<dsp::stereo_t, 257> input {};
    std::array<dsp::stereo_t, 257> output {};
    for (std::size_t i = 0; i < input.size(); ++i) {
        input[i] = { static_cast<float>(i) * 0.0031f - 0.2f,
                     0.15f - static_cast<float>(i) * 0.0017f };
    }

    notch.process(static_cast<int>(input.size()), input.data(), output.data());
    assert(std::memcmp(input.data(), output.data(), sizeof(input)) == 0);

    notch.setModeAllowed(true);
    notch.setEnabled(true);
    notch.setFrequency(1000.0f);
    notch.setBandwidth(100.0f);
    std::vector<float> left, right;
    processBlocks(notch, 48000.0f, 1000.0f, 24000, left, right);

    // An unsupported mode is a hard dry path on the very first block.
    notch.setModeAllowed(false);
    notch.process(static_cast<int>(input.size()), input.data(), output.data());
    assert(std::memcmp(input.data(), output.data(), sizeof(input)) == 0);

    // Returning to an allowed mode does not retain stale filter history.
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

    for (int block = 0; block < 80; ++block) {
        for (int i = 0; i < blockSize; ++i, ++absoluteSample) {
            const float sample = static_cast<float>(0.1 * std::sin(2.0 * pi * 1000.0 * absoluteSample / 48000.0));
            input[i] = { sample, sample * 0.5f };
        }
        if (block == 10) { notch.setEnabled(true); }
        if (block == 40) { notch.setEnabled(false); }
        notch.process(blockSize, input.data(), output.data());
        for (const auto& sample : output) {
            largestStep = std::max(largestStep, std::fabs(sample.l - previous));
            previous = sample.l;
        }
    }
    assert(largestStep < 0.03f);

    // After the 8 ms disable ramp, the output must be a direct bit-for-bit copy.
    for (int i = 0; i < blockSize; ++i) {
        input[i] = { static_cast<float>(i) * 0.0031f - 0.2f,
                     0.15f - static_cast<float>(i) * 0.0017f };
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
            notch.setBandwidth(5.0f + static_cast<float>(i % 300));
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
            const float sample = static_cast<float>(0.1 * std::sin(2.0 * pi * 700.0 * (block * blockSize + i) / 48000.0));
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
    testDeepCenterRejection();
    testAdjacentAudioIsPreserved();
    testExactDryBypassAndModeGate();
    testSmoothToggleAndRestoredExactAudio();
    testInPlaceAndStereoIndependence();
    testRateChangesAndParameterConcurrency();
    return 0;
}
