#include <cassert>
#include <cstdio>

#include <gui/widgets/waterfall_rebuild_policy.h>

int main() {
    using namespace waterfall_rebuild_policy;

    assert(rowsPerBatch(131072) == 8);
    assert(rowsPerBatch(262144) == 4);
    assert(rowsPerBatch(524288) == 2);
    assert(rowsPerBatch(0) == 1);
    assert(VIEW_CHANGE_QUIET_MS == 60);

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

    // The bounded live-row queue keeps the most recent rows and restores them
    // newest-first after the historical snapshot has been rebuilt.
    constexpr int queueCapacity = 4;
    int queueHead = 0;
    int queueCount = 0;
    int queuedFrames[queueCapacity] = {};
    for (int frame = 1; frame <= 6; ++frame) {
        const int writeRow = liveQueueWriteRow(queueHead, queueCount, queueCapacity);
        queuedFrames[writeRow] = frame;
        if (queueCount < queueCapacity) { queueCount++; }
        else { queueHead = advanceLiveQueueHead(queueHead, queueCapacity, queueCapacity); }
    }
    assert(queueCount == queueCapacity);
    for (int displayRow = 0; displayRow < queueCapacity; ++displayRow) {
        const int queueRow = liveQueueRowNewestFirst(
            queueHead, queueCount, displayRow, queueCapacity);
        assert(queuedFrames[queueRow] == 6 - displayRow);
    }

    std::puts("OK: bounded rebuild batches, ring traversal and live-row continuity");
    return 0;
}
