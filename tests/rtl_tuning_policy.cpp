#include <cassert>
#include <cstring>

#include <gui/menus/source_offset_policy.h>
#include "../source_modules/rtl_sdr_source/src/rtl_sdr_tuning_policy.h"

int main() {
    using namespace rtl_sdr_tuning_policy;

    assert(sourcemenu::SPYVERTER_R2_OFFSET_HZ == 120000000.0);
    assert(sourcemenu::HAM_IT_UP_OFFSET_HZ == 125000000.0);
    assert(std::strcmp(sourcemenu::CONVERTER_OFFSET_PRESETS[0].first, "SpyVerter R2") == 0);
    assert(std::strcmp(sourcemenu::CONVERTER_OFFSET_PRESETS[1].first, "Nooelec Ham-It-Up") == 0);
    assert(sourcemenu::CONVERTER_OFFSET_PRESETS[0].second > 0.0);
    assert(sourcemenu::CONVERTER_OFFSET_PRESETS[1].second > 0.0);

    assert(normalizeDirectSamplingMode(0) == DIRECT_SAMPLING_DISABLED);
    assert(normalizeDirectSamplingMode(1) == DIRECT_SAMPLING_I);
    assert(normalizeDirectSamplingMode(2) == DIRECT_SAMPLING_Q);
    assert(normalizeDirectSamplingMode(-1) == DIRECT_SAMPLING_DISABLED);
    assert(normalizeDirectSamplingMode(3) == DIRECT_SAMPLING_DISABLED);

    assert(!usesDirectSampling(DIRECT_SAMPLING_DISABLED));
    assert(usesDirectSampling(DIRECT_SAMPLING_I));
    assert(usesDirectSampling(DIRECT_SAMPLING_Q));

    assert(offsetTuningEnabled(DIRECT_SAMPLING_DISABLED, true));
    assert(!offsetTuningEnabled(DIRECT_SAMPLING_I, true));
    assert(!offsetTuningEnabled(DIRECT_SAMPLING_Q, true));
    assert(!offsetTuningEnabled(DIRECT_SAMPLING_DISABLED, false));
}
