#pragma once

#include <array>
#include <utility>

namespace sourcemenu {
    // SourceManager maps the displayed frequency to hardware as:
    // hardwareFrequency = displayedFrequency + tuningOffset.
    // Upconverters therefore use positive offsets in SDR++.
    inline constexpr double SPYVERTER_R2_OFFSET_HZ = 120000000.0;
    inline constexpr double HAM_IT_UP_OFFSET_HZ = 125000000.0;

    inline constexpr std::array<std::pair<const char*, double>, 2> CONVERTER_OFFSET_PRESETS {{
        { "SpyVerter R2", SPYVERTER_R2_OFFSET_HZ },
        { "Nooelec Ham-It-Up", HAM_IT_UP_OFFSET_HZ }
    }};
}
