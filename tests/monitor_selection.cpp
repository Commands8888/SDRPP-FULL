#include "../core/backends/glfw/monitor_selection.h"

#include <array>
#include <cassert>
#include <cstdio>

using backend::monitor_selection::Rectangle;
using backend::monitor_selection::selectBestMonitor;

int main() {
    constexpr std::array<Rectangle, 3> monitors{{
        {0, 0, 1920, 1080},
        {1920, 0, 2560, 1440},
        {-1600, 0, 1600, 900}
    }};

    assert(selectBestMonitor({2200, 100, 800, 600}, monitors.data(), monitors.size()) == 1);
    assert(selectBestMonitor({1600, 100, 800, 600}, monitors.data(), monitors.size()) == 1);
    assert(selectBestMonitor({4000, 100, 200, 200}, monitors.data(), monitors.size()) == 1);
    assert(selectBestMonitor({5000, 100, 200, 200}, monitors.data(), monitors.size()) == 1);
    assert(selectBestMonitor({-1500, 100, 600, 400}, monitors.data(), monitors.size()) == 2);
    assert(selectBestMonitor({0, 0, 0, 100}, monitors.data(), monitors.size()) == 0);
    assert(selectBestMonitor({0, 0, 100, 100}, nullptr, 0) == 0);

    constexpr std::array<Rectangle, 2> tied{{
        {0, 0, 1000, 1000},
        {1000, 0, 1000, 1000}
    }};
    assert(selectBestMonitor({900, 100, 200, 200}, tied.data(), tied.size()) == 0);

    std::puts("OK: monitor selection prefers overlap, nearest display and deterministic ties");
    return 0;
}
