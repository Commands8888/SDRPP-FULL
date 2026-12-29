#pragma once

namespace waterfall_ring_buffer {

inline int previousRow(int newestRow, int rowCount) {
    if (rowCount <= 0) { return 0; }
    newestRow %= rowCount;
    if (newestRow < 0) { newestRow += rowCount; }
    return (newestRow == 0) ? rowCount - 1 : newestRow - 1;
}

inline int textureRowForDisplayRow(int newestRow, int displayRow, int rowCount) {
    if (rowCount <= 0) { return 0; }
    newestRow %= rowCount;
    if (newestRow < 0) { newestRow += rowCount; }
    displayRow %= rowCount;
    if (displayRow < 0) { displayRow += rowCount; }
    return (newestRow + displayRow) % rowCount;
}

inline int firstSegmentRowCount(int newestRow, int rowCount) {
    if (rowCount <= 0) { return 0; }
    newestRow %= rowCount;
    if (newestRow < 0) { newestRow += rowCount; }
    return rowCount - newestRow;
}

} // namespace waterfall_ring_buffer
