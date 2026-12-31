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

    std::puts("OK: contrast rebuild preserves the committed live-image range");
    return 0;
}
