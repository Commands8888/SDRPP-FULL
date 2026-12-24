#include "audio_equalizer.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <thread>

static constexpr float pi = 3.14159265358979323846f;

static double measureToneGain(float sampleRate, float toneFrequency,
                              const radio::AudioEQSettings& settings) {
    radio::AudioEqualizerCore eq;
    eq.setSampleRate(sampleRate);
    eq.setModeAllowed(true);
    eq.setParameters(settings);

    constexpr int blockSize = 256;
    const int totalSamples = static_cast<int>(sampleRate * 1.0f);
    std::array<dsp::stereo_t, blockSize> input {};
    std::array<dsp::stereo_t, blockSize> output {};
    double inputEnergy = 0.0;
    double outputEnergy = 0.0;
    int measured = 0;

    for (int offset = 0; offset < totalSamples; offset += blockSize) {
        const int count = std::min(blockSize, totalSamples - offset);
        for (int i = 0; i < count; ++i) {
            const float phase = 2.0f * pi * toneFrequency *
                                static_cast<float>(offset + i) / sampleRate;
            const float sample = 0.1f * std::sin(phase);
            input[i] = { sample, sample };
        }
        eq.process(count, input.data(), output.data());

        if (offset >= totalSamples / 2) {
            for (int i = 0; i < count; ++i) {
                inputEnergy += static_cast<double>(input[i].l) * input[i].l;
                outputEnergy += static_cast<double>(output[i].l) * output[i].l;
                ++measured;
            }
        }
    }

    assert(measured > 0);
    return std::sqrt(outputEnergy / inputEnergy);
}

static void testIndependentBandResponses() {
    static constexpr std::array<float, 5> frequencies {{
        80.0f, 250.0f, 800.0f, 2500.0f, 7000.0f
    }};

    for (std::size_t selected = 0; selected < frequencies.size(); ++selected) {
        radio::AudioEQSettings settings;
        settings.enabled = true;
        for (auto& band : settings.bands) { band.enabled = false; }
        settings.bands[selected] = { true, frequencies[selected], 6.0f, 1.0f };

        const double boost = measureToneGain(48000.0f, frequencies[selected], settings);
        assert(boost > 1.90 && boost < 2.10);

        settings.bands[selected].gain = -6.0f;
        const double cut = measureToneGain(48000.0f, frequencies[selected], settings);
        assert(cut > 0.47 && cut < 0.53);
    }

    std::puts("OK: each of the five bands independently produces the requested center-frequency boost/cut");
}

static void testExactBypassAndModeGate() {
    radio::AudioEqualizerCore eq;
    radio::AudioEQSettings settings;
    settings.enabled = false;
    eq.setParameters(settings);
    eq.setModeAllowed(true);

    std::array<dsp::stereo_t, 257> input {};
    std::array<dsp::stereo_t, 257> output {};
    for (std::size_t i = 0; i < input.size(); ++i) {
        input[i] = { static_cast<float>(i) * 0.0031f - 0.2f,
                     0.15f - static_cast<float>(i) * 0.0017f };
    }
    eq.process(static_cast<int>(input.size()), input.data(), output.data());
    assert(std::memcmp(input.data(), output.data(), sizeof(input)) == 0);

    settings.enabled = true;
    settings.bands[0].gain = 9.0f;
    eq.setParameters(settings);
    eq.setModeAllowed(true);

    std::array<dsp::stereo_t, 256> warmInput {};
    std::array<dsp::stereo_t, 256> warmOutput {};
    for (int block = 0; block < 500; ++block) {
        for (int i = 0; i < 256; ++i) {
            const float sample = 0.1f * std::sin(2.0f * pi * (block * 256 + i) / 64.0f);
            warmInput[i] = { sample, sample * 0.5f };
        }
        eq.process(256, warmInput.data(), warmOutput.data());
    }

    // RAW/DSD mode gating is immediate: the first block is copied unchanged.
    eq.setModeAllowed(false);
    for (int i = 0; i < static_cast<int>(warmInput.size()); ++i) {
        const float sample = static_cast<float>(i) * 0.0023f - 0.17f;
        warmInput[i] = { sample, -sample * 0.7f };
    }
    eq.process(static_cast<int>(warmInput.size()), warmInput.data(), warmOutput.data());
    assert(std::memcmp(warmInput.data(), warmOutput.data(), sizeof(warmInput)) == 0);

    // Manual bypass is deliberately click-smoothed, then becomes bit-exact.
    eq.setModeAllowed(true);
    for (int block = 0; block < 500; ++block) {
        for (int i = 0; i < 256; ++i) {
            const float sample = 0.1f * std::sin(2.0f * pi * (block * 256 + i) / 64.0f);
            warmInput[i] = { sample, sample * 0.5f };
        }
        eq.process(static_cast<int>(warmInput.size()), warmInput.data(), warmOutput.data());
    }
    settings.enabled = false;
    eq.setParameters(settings);
    for (int block = 0; block < 500; ++block) {
        eq.process(static_cast<int>(warmInput.size()), warmInput.data(), warmOutput.data());
    }
    eq.process(static_cast<int>(input.size()), input.data(), output.data());
    assert(std::memcmp(input.data(), output.data(), sizeof(input)) == 0);

    std::puts("OK: RAW/DSD mode gating is immediate and manual bypass settles to bit-exact output");
}

static void testAllBandsStereoAndSampleRateChanges() {
    radio::AudioEQSettings settings;
    settings.enabled = true;
    settings.bands = {{
        { true, 100.0f,  4.0f, 0.8f },
        { true, 350.0f, -3.0f, 1.2f },
        { true, 1000.0f, 5.0f, 1.0f },
        { true, 3200.0f, -4.0f, 1.4f },
        { true, 9000.0f, 3.0f, 0.9f }
    }};

    radio::AudioEqualizerCore eq;
    eq.setModeAllowed(true);
    eq.setParameters(settings);

    for (float rate : {44100.0f, 48000.0f, 96000.0f}) {
        eq.setSampleRate(rate);
        constexpr int blockSize = 333;
        std::array<dsp::stereo_t, blockSize> input {};
        std::array<dsp::stereo_t, blockSize> output {};
        for (int block = 0; block < 400; ++block) {
            for (int i = 0; i < blockSize; ++i) {
                const int n = block * blockSize + i;
                input[i].l = 0.08f * std::sin(2.0f * pi * 700.0f * n / rate);
                input[i].r = 0.0f;
            }
            eq.process(blockSize, input.data(), output.data());
            for (const auto& sample : output) {
                assert(std::isfinite(sample.l));
                assert(std::isfinite(sample.r));
                assert(sample.r == 0.0f);
            }
        }
    }

    std::puts("OK: five simultaneous bands remain finite, stereo state is independent, and live 44.1/48/96 kHz changes are supported");
}

static void testParameterConcurrency() {
    radio::AudioEqualizerCore eq;
    radio::AudioEQSettings initial;
    initial.enabled = true;
    eq.setParameters(initial);
    eq.setModeAllowed(true);

    std::atomic<bool> start { false };
    std::thread writer([&] {
        while (!start.load(std::memory_order_acquire)) { std::this_thread::yield(); }
        for (int i = 0; i < 5000; ++i) {
            radio::AudioEQSettings next;
            next.enabled = (i & 1) != 0;
            for (std::size_t band = 0; band < next.bands.size(); ++band) {
                next.bands[band].frequency = 80.0f + static_cast<float>((i * 37 + band * 503) % 15000);
                next.bands[band].gain = static_cast<float>((i + band) % 25) - 12.0f;
                next.bands[band].q = 0.3f + static_cast<float>((i + band * 7) % 470) / 100.0f;
            }
            eq.setParameters(next);
        }
    });

    std::array<dsp::stereo_t, 256> input {};
    std::array<dsp::stereo_t, 256> output {};
    for (int i = 0; i < 256; ++i) {
        input[i] = { 0.05f * std::sin(2.0f * pi * i / 32.0f), 0.0f };
    }
    start.store(true, std::memory_order_release);
    for (int block = 0; block < 5000; ++block) {
        eq.process(static_cast<int>(input.size()), input.data(), output.data());
        for (const auto& sample : output) {
            assert(std::isfinite(sample.l));
            assert(std::isfinite(sample.r));
        }
    }
    writer.join();

    std::puts("OK: UI parameter publication is safe while the DSP processes continuously");
}

static void testClickFreeTransitions() {
    radio::AudioEqualizerCore eq;
    radio::AudioEQSettings settings;
    settings.enabled = false;
    for (auto& band : settings.bands) { band.enabled = false; }
    eq.setParameters(settings);
    eq.setModeAllowed(true);

    constexpr int blockSize = 128;
    std::array<dsp::stereo_t, blockSize> input {};
    std::array<dsp::stereo_t, blockSize> output {};
    float previous = 0.0f;
    float largestStep = 0.0f;

    for (int block = 0; block < 500; ++block) {
        for (int i = 0; i < blockSize; ++i) {
            const int n = block * blockSize + i;
            input[i] = { 0.1f * std::sin(2.0f * pi * 1000.0f * n / 48000.0f),
                         0.1f * std::sin(2.0f * pi * 500.0f * n / 48000.0f) };
        }
        if (block == 100) {
            settings.enabled = true;
            settings.bands[2] = { true, 1000.0f, 10.0f, 1.0f };
            eq.setParameters(settings);
        }
        if (block == 300) {
            settings.enabled = false;
            eq.setParameters(settings);
        }
        eq.process(blockSize, input.data(), output.data());
        for (const auto& sample : output) {
            largestStep = std::max(largestStep, std::fabs(sample.l - previous));
            previous = sample.l;
        }
    }

    assert(largestStep < 0.05f);
    std::puts("OK: enable/disable and large gain changes are smoothed without abrupt output steps");
}

int main() {
    testIndependentBandResponses();
    testExactBypassAndModeGate();
    testAllBandsStereoAndSampleRateChanges();
    testParameterConcurrency();
    testClickFreeTransitions();
    return 0;
}
