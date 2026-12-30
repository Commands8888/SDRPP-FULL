#pragma once

#include <algorithm>
#include <cstddef>

namespace waterfall_rebuild_policy {

constexpr size_t MAX_SAMPLES_PER_FRAME = 1U << 20;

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

} // namespace waterfall_rebuild_policy
