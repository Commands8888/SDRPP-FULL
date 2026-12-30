#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace backend::monitor_selection {

    struct Rect {
        int x;
        int y;
        int width;
        int height;
    };

    struct Scale {
        float x;
        float y;
    };

    inline int selectByOverlap(const Rect& window, const std::vector<Rect>& monitors, int primaryIndex) {
        if (monitors.empty()) {
            return -1;
        }

        const std::int64_t windowLeft = window.x;
        const std::int64_t windowTop = window.y;
        const std::int64_t windowRight = windowLeft + std::max(window.width, 0);
        const std::int64_t windowBottom = windowTop + std::max(window.height, 0);

        std::uint64_t bestOverlap = 0;
        int bestIndex = -1;
        for (std::size_t i = 0; i < monitors.size(); ++i) {
            const Rect& monitor = monitors[i];
            if (monitor.width <= 0 || monitor.height <= 0) {
                continue;
            }

            const std::int64_t monitorLeft = monitor.x;
            const std::int64_t monitorTop = monitor.y;
            const std::int64_t monitorRight = monitorLeft + monitor.width;
            const std::int64_t monitorBottom = monitorTop + monitor.height;
            const std::int64_t overlapWidth = std::max<std::int64_t>(
                0, std::min(windowRight, monitorRight) - std::max(windowLeft, monitorLeft));
            const std::int64_t overlapHeight = std::max<std::int64_t>(
                0, std::min(windowBottom, monitorBottom) - std::max(windowTop, monitorTop));
            const std::uint64_t overlap = static_cast<std::uint64_t>(overlapWidth) *
                static_cast<std::uint64_t>(overlapHeight);

            if (overlap > bestOverlap ||
                (overlap > 0 && overlap == bestOverlap && static_cast<int>(i) == primaryIndex)) {
                bestOverlap = overlap;
                bestIndex = static_cast<int>(i);
            }
        }

        if (bestOverlap > 0) {
            return bestIndex;
        }

        // A window can be restored outside the current desktop after a monitor
        // disconnect. Select the nearest valid monitor instead of blindly jumping
        // to the primary display.
        const std::int64_t centerX = windowLeft + std::max(window.width, 0) / 2;
        const std::int64_t centerY = windowTop + std::max(window.height, 0) / 2;
        long double bestDistance = std::numeric_limits<long double>::max();
        bestIndex = -1;
        for (std::size_t i = 0; i < monitors.size(); ++i) {
            const Rect& monitor = monitors[i];
            if (monitor.width <= 0 || monitor.height <= 0) {
                continue;
            }

            const std::int64_t closestX = std::clamp<std::int64_t>(
                centerX, monitor.x, static_cast<std::int64_t>(monitor.x) + monitor.width);
            const std::int64_t closestY = std::clamp<std::int64_t>(
                centerY, monitor.y, static_cast<std::int64_t>(monitor.y) + monitor.height);
            const long double dx = static_cast<long double>(centerX - closestX);
            const long double dy = static_cast<long double>(centerY - closestY);
            const long double distance = dx * dx + dy * dy;

            if (distance < bestDistance ||
                (distance == bestDistance && static_cast<int>(i) == primaryIndex)) {
                bestDistance = distance;
                bestIndex = static_cast<int>(i);
            }
        }
        return bestIndex >= 0 ? bestIndex :
            (primaryIndex >= 0 && primaryIndex < static_cast<int>(monitors.size()) ? primaryIndex : 0);
    }

    inline int selectByScale(float requestedX, float requestedY,
                             const std::vector<Scale>& monitorScales, int primaryIndex) {
        if (monitorScales.empty()) {
            return -1;
        }

        float bestDistance = std::numeric_limits<float>::max();
        int bestIndex = -1;
        for (std::size_t i = 0; i < monitorScales.size(); ++i) {
            const Scale& scale = monitorScales[i];
            if (!std::isfinite(scale.x) || !std::isfinite(scale.y) ||
                scale.x <= 0.0f || scale.y <= 0.0f) {
                continue;
            }

            const float distance = std::fabs(scale.x - requestedX) +
                std::fabs(scale.y - requestedY);
            if (distance < bestDistance - 0.0001f ||
                (std::fabs(distance - bestDistance) <= 0.0001f &&
                 static_cast<int>(i) == primaryIndex)) {
                bestDistance = distance;
                bestIndex = static_cast<int>(i);
            }
        }
        return bestIndex;
    }

} // namespace backend::monitor_selection
