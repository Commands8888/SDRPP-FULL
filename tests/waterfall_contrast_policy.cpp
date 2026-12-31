#include <cassert>
#include <cstdio>

#include <gui/widgets/waterfall_contrast_policy.h>

int main() {
    using waterfall_contrast_policy::useCommittedRange;

    assert(!useCommittedRange(false, false, false));
    assert(!useCommittedRange(false, true, false));
    assert(!useCommittedRange(false, false, true));
    assert(useCommittedRange(true, true, false));
    assert(useCommittedRange(true, false, true));
    assert(useCommittedRange(true, true, true));
    assert(!useCommittedRange(true, false, false));

    using waterfall_contrast_policy::shouldUploadLiveRows;
    assert(!shouldUploadLiveRows(true, false, true));
    assert(!shouldUploadLiveRows(true, true, true));
    assert(!shouldUploadLiveRows(false, true, false));
    assert(shouldUploadLiveRows(false, true, true));
    assert(shouldUploadLiveRows(false, false, false));
    assert(shouldUploadLiveRows(false, false, true));

    std::puts("OK: contrast rebuild preserves committed range and live row uploads");
    return 0;
}
