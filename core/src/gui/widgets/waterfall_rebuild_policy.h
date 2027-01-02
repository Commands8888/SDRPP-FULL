#pragma once

#include <algorithm>
#include <cstddef>

namespace waterfall_rebuild_policy {

constexpr size_t MAX_SAMPLES_PER_FRAME = 1U << 20;
constexpr int VIEW_CHANGE_QUIET_MS = 60;

inline int rowsPerBatch(int samplesPerRow) {
    if (samplesPerRow <= 0) { return 1; }
    return std::max<int>(1, (int)(MAX_SAMPLES_PER_FRAME / (size_t)samplesPerRow));
}

inline int outputRowForOldestFirst(int historyCount, int processedRows) {
    return historyCount - processedRows - 1;
}

inline int sourceRow(int startNewestRow, int rowAge, int rowCount) {
    if (rowCount <= 0) { return 0; }
    return (startNewestRow + rowAge) % rowCount;
}

inline int liveQueueWriteRow(int head, int count, int rowCount) {
    if (rowCount <= 0) { return 0; }
    return (count < rowCount) ? ((head + count) % rowCount) : head;
}

inline int advanceLiveQueueHead(int head, int count, int rowCount) {
    if (rowCount <= 0 || count < rowCount) { return head; }
    return (head + 1) % rowCount;
}

inline int liveQueueRowNewestFirst(int head, int count, int displayRow, int rowCount) {
    if (rowCount <= 0 || count <= 0) { return 0; }
    return (head + count - 1 - displayRow + rowCount) % rowCount;
}

} // namespace waterfall_rebuild_policy
