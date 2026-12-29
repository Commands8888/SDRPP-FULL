#include <cassert>
#include <cmath>
#include <cstring>
#include <cstdio>

#include <gui/widgets/frequency_band_utils.h>

int main() {
    using namespace frequency_band_utils;

    assert(std::strcmp(categoryForType("amateur"), "Ham") == 0);
    assert(std::strcmp(categoryForType("amateur1"), "Ham") == 0);
    assert(std::strcmp(categoryForType("px"), "PX") == 0);
    assert(std::strcmp(categoryForType("citizen"), "PX") == 0);
    assert(std::strcmp(categoryForType("cb"), "PX") == 0);
    assert(std::strcmp(categoryForType("utility"), "Util") == 0);
    assert(std::strcmp(categoryForType("broadcast"), "Bcast") == 0);

    assert(defaultTuneFrequency(1800000.0, 2000000.0, 0.0) == 1900000.0);
    assert(defaultTuneFrequency(14000000.0, 14350000.0, 14125000.0) == 14125000.0);
    assert(defaultTuneFrequency(14000000.0, 14350000.0, 50000000.0) == 14175000.0);

    // A complete band outside the selected source range remains unavailable.
    assert(!overlapsTuningRange(3500000.0, 3900000.0, true, 120000000, 1750000000));
    assert(!isWithinTuningRange(3700000.0, true, 120000000, 1750000000));
    assert(!overlapsTuningRange(3500000.0, 3900000.0, true, 8000000, 7000000));
    assert(!isWithinTuningRange(7500000.0, true, 8000000, 7000000));

    // All bands remain available when the source does not publish a tuning limit.
    assert(overlapsTuningRange(3500000.0, 3900000.0, false, 0, 0));
    assert(isWithinTuningRange(3700000.0, false, 0, 0));

    // A partial overlap is selectable at a frequency inside the actual range.
    const double partial = selectionFrequency(28000000.0, 29700000.0, 28850000.0,
                                              false, 0.0, true, 28200000, 28800000);
    assert(partial >= 28200000.0 && partial <= 28800000.0);
    assert(isWithinTuningRange(partial, true, 28200000, 28800000));

    // A remembered dial frequency is restored only when it remains usable.
    const double remembered = selectionFrequency(7000000.0, 7300000.0, 0.0,
                                                 true, 7180000.0, true, 7100000, 7250000);
    assert(remembered == 7180000.0);
    const double staleMemory = selectionFrequency(7000000.0, 7300000.0, 0.0,
                                                  true, 7050000.0, true, 7100000, 7250000);
    assert(staleMemory >= 7100000.0 && staleMemory <= 7250000.0);

    // An entirely unavailable band retains its usual default; the UI disables it.
    const double unavailable = selectionFrequency(1800000.0, 2000000.0, 0.0,
                                                  false, 0.0, true, 120000000, 1750000000);
    assert(unavailable == 1900000.0);
    assert(!isWithinTuningRange(unavailable, true, 120000000, 1750000000));

    // Inclusive limits must not disable a band centered exactly on either edge.
    assert(isWithinTuningRange(7100000.0, true, 7100000, 7250000));
    assert(isWithinTuningRange(7250000.0, true, 7100000, 7250000));

    std::puts("OK: F-INP category mapping, saved-frequency recovery and source-range selection");
}
