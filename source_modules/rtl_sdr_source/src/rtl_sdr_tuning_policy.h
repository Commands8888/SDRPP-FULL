#pragma once

namespace rtl_sdr_tuning_policy {
    inline constexpr int DIRECT_SAMPLING_DISABLED = 0;
    inline constexpr int DIRECT_SAMPLING_I = 1;
    inline constexpr int DIRECT_SAMPLING_Q = 2;

    inline constexpr int normalizeDirectSamplingMode(int mode) noexcept {
        return (mode == DIRECT_SAMPLING_I || mode == DIRECT_SAMPLING_Q)
            ? mode
            : DIRECT_SAMPLING_DISABLED;
    }

    inline constexpr bool usesDirectSampling(int mode) noexcept {
        return normalizeDirectSamplingMode(mode) != DIRECT_SAMPLING_DISABLED;
    }

    // RTL-SDR offset tuning is intended for zero-IF tuner operation, not the
    // RTL2832U's direct ADC I/Q input path.
    inline constexpr bool offsetTuningEnabled(int directSamplingMode, bool userPreference) noexcept {
        return !usesDirectSampling(directSamplingMode) && userPreference;
    }
}
