#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

namespace frequency_band_utils {

inline const char* categoryForType(const std::string& type) {
    if (type == "amateur" || type == "amateur1") { return "Ham"; }
    if (type == "px" || type == "citizen" || type == "cb") { return "PX"; }
    if (type == "broadcast") { return "Bcast"; }
    if (type == "aviation" || type == "aircraft") { return "Air"; }
    if (type == "marine" || type == "marine1") { return "Marine"; }
    return "Util";
}

inline double defaultTuneFrequency(double start, double end, double defFreq) {
    if (defFreq >= start && defFreq <= end) { return defFreq; }
    return std::round((start + end) / 2000.0) * 1000.0;
}

inline bool isWithinTuningRange(double frequency, bool rangeLimited,
                                uint64_t minFreq, uint64_t maxFreq) {
    return !rangeLimited || (minFreq <= maxFreq
        && frequency >= (double)minFreq && frequency <= (double)maxFreq);
}

inline bool overlapsTuningRange(double start, double end, bool rangeLimited,
                                uint64_t minFreq, uint64_t maxFreq) {
    return !rangeLimited || (minFreq <= maxFreq
        && end >= (double)minFreq && start <= (double)maxFreq);
}

// Prefer a band's saved frequency when it is still usable. Otherwise use its
// configured/default frequency, or the center of the portion the source can
// actually tune. A completely out-of-range band keeps its normal default and
// is presented disabled by the caller.
inline double selectionFrequency(double start, double end, double defFreq,
                                 bool hasRememberedFrequency, double rememberedFrequency,
                                 bool rangeLimited, uint64_t minFreq, uint64_t maxFreq) {
    if (hasRememberedFrequency && rememberedFrequency >= start && rememberedFrequency <= end
        && isWithinTuningRange(rememberedFrequency, rangeLimited, minFreq, maxFreq)) {
        return rememberedFrequency;
    }

    const double preferred = defaultTuneFrequency(start, end, defFreq);
    if (isWithinTuningRange(preferred, rangeLimited, minFreq, maxFreq)) {
        return preferred;
    }

    if (overlapsTuningRange(start, end, rangeLimited, minFreq, maxFreq)) {
        const double overlapStart = std::max(start, (double)minFreq);
        const double overlapEnd = std::min(end, (double)maxFreq);
        const double midpoint = (overlapStart + overlapEnd) * 0.5;
        const double rounded = std::round(midpoint / 1000.0) * 1000.0;
        return std::clamp(rounded, overlapStart, overlapEnd);
    }

    return preferred;
}

} // namespace frequency_band_utils
