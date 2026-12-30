#include "monitor_selection.h"

#include <cassert>
#include <iostream>
#include <vector>

using backend::monitor_selection::Rect;
using backend::monitor_selection::Scale;

int main() {
    const std::vector<Rect> horizontal {
        { 0, 0, 1920, 1080 },
        { 1920, 0, 2560, 1440 },
        { -1280, 0, 1280, 1024 }
    };

    assert(backend::monitor_selection::selectByOverlap({ 2050, 100, 1200, 800 }, horizontal, 0) == 1);
    assert(backend::monitor_selection::selectByOverlap({ -1200, 120, 900, 700 }, horizontal, 0) == 2);
    assert(backend::monitor_selection::selectByOverlap({ 1600, 100, 640, 800 }, horizontal, 0) == 0);

    // A window restored into a gap/off-screen area must use the nearest
    // connected display rather than an unrelated fixed primary monitor.
    assert(backend::monitor_selection::selectByOverlap({ 4700, 200, 500, 500 }, horizontal, 0) == 1);

    // Overlap ties are resolved predictably in favor of the primary display.
    const std::vector<Rect> mirrored {
        { 0, 0, 1920, 1080 },
        { 0, 0, 1920, 1080 }
    };
    assert(backend::monitor_selection::selectByOverlap({ 100, 100, 800, 600 }, mirrored, 1) == 1);

    const std::vector<Scale> mixedDpi {
        { 1.0f, 1.0f },
        { 1.25f, 1.25f },
        { 1.5f, 1.5f },
        { 1.75f, 1.75f },
        { 2.0f, 2.0f }
    };
    assert(backend::monitor_selection::selectByScale(1.25f, 1.25f, mixedDpi, 0) == 1);
    assert(backend::monitor_selection::selectByScale(1.5f, 1.5f, mixedDpi, 0) == 2);
    assert(backend::monitor_selection::selectByScale(1.75f, 1.75f, mixedDpi, 0) == 3);
    assert(backend::monitor_selection::selectByScale(1.0f, 1.0f, mixedDpi, 0) == 0);

    // Equal-DPI monitors cannot be distinguished by scale alone; in that
    // case the explicit primary index is the deterministic fallback.
    const std::vector<Scale> equalDpi {
        { 1.0f, 1.0f },
        { 1.0f, 1.0f }
    };
    assert(backend::monitor_selection::selectByScale(1.0f, 1.0f, equalDpi, 1) == 1);

    std::cout << "OK: monitor selection handles overlap, negative origins, gaps, ties and mixed DPI scales\n";
    return 0;
}
