#include <cassert>
#include <cstdio>
#include <vector>

#include <gui/widgets/waterfall_ring_buffer.h>

int main() {
    using namespace waterfall_ring_buffer;

    assert(previousRow(0, 4) == 3);
    assert(previousRow(3, 4) == 2);
    assert(previousRow(0, 1) == 0);
    assert(previousRow(0, 0) == 0);

    assert(firstSegmentRowCount(0, 4) == 4);
    assert(firstSegmentRowCount(3, 4) == 1);
    assert(firstSegmentRowCount(2, 4) == 2);
    assert(firstSegmentRowCount(0, 0) == 0);

    // Simulate a four-row circular texture. Every new frame becomes display
    // row zero and older rows retain their order through repeated wraparounds.
    constexpr int height = 4;
    int newest = 0;
    std::vector<int> textureRows(height, 0);
    for (int frame = 1; frame <= 12; ++frame) {
        newest = previousRow(newest, height);
        textureRows[newest] = frame;

        const int visibleCount = (frame < height) ? frame + 1 : height;
        for (int displayRow = 0; displayRow < visibleCount; ++displayRow) {
            const int physicalRow = textureRowForDisplayRow(newest, displayRow, height);
            assert(physicalRow >= 0 && physicalRow < height);
            assert(textureRows[physicalRow] == frame - displayRow);
        }

        assert(firstSegmentRowCount(newest, height) >= 1);
        assert(firstSegmentRowCount(newest, height) <= height);
    }

    std::puts("OK: waterfall circular row order, wrap handling and split-texture layout");
    return 0;
}
