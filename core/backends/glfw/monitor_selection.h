#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace backend::monitor_selection {

struct Rectangle {
    int x;
    int y;
    int width;
    int height;
};

inline bool isValid(const Rectangle& rect) {
    return rect.width > 0 && rect.height > 0;
}

inline std::uint64_t intersectionArea(const Rectangle& a, const Rectangle& b) {
    if (!isValid(a) || !isValid(b)) { return 0; }

    const std::int64_t left = std::max<std::int64_t>(a.x, b.x);
    const std::int64_t top = std::max<std::int64_t>(a.y, b.y);
    const std::int64_t right = std::min<std::int64_t>(
        static_cast<std::int64_t>(a.x) + a.width,
        static_cast<std::int64_t>(b.x) + b.width);
    const std::int64_t bottom = std::min<std::int64_t>(
        static_cast<std::int64_t>(a.y) + a.height,
        static_cast<std::int64_t>(b.y) + b.height);

    if (right <= left || bottom <= top) { return 0; }
    return static_cast<std::uint64_t>(right - left) *
        static_cast<std::uint64_t>(bottom - top);
}

inline long double rectangleDistanceSquared(const Rectangle& a, const Rectangle& b) {
    const long double aLeft = a.x;
    const long double aTop = a.y;
    const long double aRight = aLeft + a.width;
    const long double aBottom = aTop + a.height;
    const long double bLeft = b.x;
    const long double bTop = b.y;
    const long double bRight = bLeft + b.width;
    const long double bBottom = bTop + b.height;

    const long double dx = std::max({0.0L, bLeft - aRight, aLeft - bRight});
    const long double dy = std::max({0.0L, bTop - aBottom, aTop - bBottom});
    return dx * dx + dy * dy;
}

inline long double centerDistanceSquared(const Rectangle& a, const Rectangle& b) {
    const long double dx =
        (static_cast<long double>(a.x) + a.width * 0.5L) -
        (static_cast<long double>(b.x) + b.width * 0.5L);
    const long double dy =
        (static_cast<long double>(a.y) + a.height * 0.5L) -
        (static_cast<long double>(b.y) + b.height * 0.5L);
    return dx * dx + dy * dy;
}

// Prefer the display containing the largest part of the window. If the window
// is between displays, choose the nearest one. Stable ties preserve GLFW's
// monitor order, where the primary monitor is reported first.
inline std::size_t selectBestMonitor(
    const Rectangle& window,
    const Rectangle* monitors,
    std::size_t monitorCount) {
    if (!isValid(window) || monitors == nullptr || monitorCount == 0) { return 0; }

    std::size_t best = 0;
    std::uint64_t bestArea = 0;
    long double bestDistance = std::numeric_limits<long double>::infinity();
    bool foundOverlap = false;

    for (std::size_t i = 0; i < monitorCount; ++i) {
        if (!isValid(monitors[i])) { continue; }

        const std::uint64_t area = intersectionArea(window, monitors[i]);
        if (area > 0) {
            const long double distance = centerDistanceSquared(window, monitors[i]);
            if (!foundOverlap || area > bestArea ||
                (area == bestArea && distance < bestDistance)) {
                best = i;
                bestArea = area;
                bestDistance = distance;
            }
            foundOverlap = true;
        }
        else if (!foundOverlap) {
            const long double distance = rectangleDistanceSquared(window, monitors[i]);
            if (distance < bestDistance) {
                best = i;
                bestDistance = distance;
            }
        }
    }
    return best;
}

} // namespace backend::monitor_selection
