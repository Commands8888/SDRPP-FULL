#include <cassert>
#include <cstdio>

#include <gui/widgets/waterfall_rebuild_policy.h>

int main() {
    using namespace waterfall_rebuild_policy;

    assert(rowsPerBatch(131072) == 8);
    assert(rowsPerBatch(262144) == 4);
    assert(rowsPerBatch(524288) == 2);
    assert(rowsPerBatch(0) == 1);

    // Oldest-to-newest processing writes into the original newest-to-oldest
    // display layout, while reading the stable physical slots of the FFT ring.
    constexpr int height = 5;
    constexpr int startNewest = 3;
    constexpr int historyCount = 5;
    for (int processed = 0; processed < historyCount; ++processed) {
        const int output = outputRowForOldestFirst(historyCount, processed);
        assert(output == historyCount - processed - 1);
        assert(sourceRow(startNewest, output, height) == (startNewest + output) % height);
    }

    std::puts("OK: bounded waterfall rebuild batches and oldest-first ring traversal");
    return 0;
}
