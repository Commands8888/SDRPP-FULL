#include "receiver_status_panel.h"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <cstdio>
#include <string>

#include <gui/style.h>

namespace {
    constexpr float kMeterRangeDb = 90.0f;
    constexpr float kAnalogWidth = 148.0f;
    constexpr float kClockWidth = 116.0f;
    constexpr float kPanelHeight = 38.0f;
    constexpr float kPanelGap = 8.0f;

    constexpr ImU32 kBorder = IM_COL32(58, 61, 58, 255);
    constexpr ImU32 kAnalogBackground = IM_COL32(243, 231, 179, 255);
    constexpr ImU32 kGraphite = IM_COL32(30, 30, 30, 255);
    constexpr ImU32 kNeedle = IM_COL32(214, 31, 31, 255);
    constexpr ImU32 kPivot = IM_COL32(38, 38, 38, 255);
    constexpr ImU32 kGreen = IM_COL32(34, 160, 61, 255);
    constexpr ImU32 kYellow = IM_COL32(224, 180, 27, 255);
    constexpr ImU32 kRed = IM_COL32(217, 38, 38, 255);
    constexpr ImU32 kClockBorder = IM_COL32(92, 97, 91, 255);
    constexpr ImU32 kClockBackground = IM_COL32(200, 206, 198, 255);
    constexpr ImU32 kClockText = IM_COL32(26, 29, 26, 255);

    struct ClockCache {
        std::time_t second = static_cast<std::time_t>(-1);
        char utc[16] = "UTC --:--:--";
        char local[16] = "LOCAL --:--:--";
    };

    void updateClock(ClockCache& cache) {
        const std::time_t now = std::time(nullptr);
        if (now == cache.second) { return; }
        cache.second = now;

        std::tm utcTime{};
        std::tm localTime{};
        if (gmtime_r(&now, &utcTime) == nullptr ||
            localtime_r(&now, &localTime) == nullptr) {
            std::snprintf(cache.utc, sizeof(cache.utc), "UTC --:--:--");
            std::snprintf(cache.local, sizeof(cache.local), "LOCAL --:--:--");
            return;
        }

        char utcClock[9]{};
        char localClock[9]{};
        std::strftime(utcClock, sizeof(utcClock), "%H:%M:%S", &utcTime);
        std::strftime(localClock, sizeof(localClock), "%H:%M:%S", &localTime);
        std::snprintf(cache.utc, sizeof(cache.utc), "UTC %s", utcClock);
        std::snprintf(cache.local, sizeof(cache.local), "LOCAL %s", localClock);
    }

    void drawFixedCellText(ImDrawList* drawList, const ImVec2& position,
                           const char* text, ImU32 color, float fontSize) {
        const ImFont* font = ImGui::GetFont();
        const float cellWidth = fontSize * 0.62f;
        for (const char* ch = text; *ch != '\0'; ++ch) {
            char glyph[2] = { *ch, '\0' };
            drawList->AddText(font, fontSize,
                              ImVec2(position.x + static_cast<float>(ch - text) * cellWidth, position.y),
                              color, glyph);
        }
    }

    void drawAnalog(ImDrawList* drawList, const ImVec2& pos, float width,
                    float height, float levelDbfs, float deltaTime) {
        const float scale = style::uiScale;
        const float rounding = 3.0f * scale;
        const ImVec2 size(width, height);
        const ImVec2 end(pos.x + size.x, pos.y + size.y);

        drawList->AddRectFilled(pos, end, kAnalogBackground, rounding);
        drawList->AddRect(pos, end, kBorder, rounding, 0, std::max(1.0f, scale));

        const float left = pos.x + 8.0f * scale;
        const float right = end.x - 8.0f * scale;
        const float pivotX = (left + right) * 0.5f;
        const float pivotY = pos.y + height - 10.0f * scale;
        const float radius = height - 14.0f * scale;
        const float labelSize = 7.0f * scale;
        const float tickInner = radius - 2.0f * scale;
        const float tickOuter = radius + 1.5f * scale;

        // The eight labels are visual reference points across the complete
        // -90..0 dBFS excursion. They do not introduce a second S-unit meter.
        static constexpr float tickFractions[] = {
            0.00f, 0.12f, 0.24f, 0.36f, 0.48f, 0.65f, 0.82f, 1.00f
        };
        static const char* tickLabels[] = {
            "S1", "S3", "S5", "S7", "S9", "+20", "+40", "+60"
        };

        ImVec2 arcPoints[25];
        for (int i = 0; i < 25; ++i) {
            const float angle = 3.14159265358979323846f +
                (3.14159265358979323846f * static_cast<float>(i) / 24.0f);
            arcPoints[i] = ImVec2(pivotX + std::cos(angle) * radius,
                                  pivotY + std::sin(angle) * radius);
        }
        drawList->AddPolyline(arcPoints, 25, kGraphite, false, std::max(1.0f, scale));

        for (int i = 0; i < 8; ++i) {
            const float angle = 3.14159265358979323846f +
                3.14159265358979323846f * tickFractions[i];
            const float c = std::cos(angle);
            const float s = std::sin(angle);
            const ImVec2 a(pivotX + c * tickInner, pivotY + s * tickInner);
            const ImVec2 b(pivotX + c * tickOuter, pivotY + s * tickOuter);
            const ImU32 tickColor = i >= 5 ? kRed : kGraphite;
            drawList->AddLine(a, b, tickColor, std::max(1.0f, scale));

            const ImVec2 labelSizePx = ImGui::CalcTextSize(tickLabels[i]);
            const float labelX = pivotX + c * (radius - 9.0f * scale) - labelSizePx.x * 0.5f;
            const float labelY = pivotY + s * (radius - 9.0f * scale) - labelSizePx.y * 0.5f;
            drawList->AddText(ImVec2(labelX, labelY), tickColor, tickLabels[i]);
        }

        // A straight three-colour reference strip, independent of the signal
        // calculations and matching the requested receiver-panel styling.
        const float barX = pos.x + 9.0f * scale;
        const float barY = end.y - 5.0f * scale;
        const float barWidth = width - 18.0f * scale;
        const float barHeight = 2.0f * scale;
        drawList->AddRectFilled(ImVec2(barX, barY),
                                ImVec2(barX + barWidth * 0.70f, barY + barHeight), kGreen);
        drawList->AddRectFilled(ImVec2(barX + barWidth * 0.70f, barY),
                                ImVec2(barX + barWidth * 0.85f, barY + barHeight), kYellow);
        drawList->AddRectFilled(ImVec2(barX + barWidth * 0.85f, barY),
                                ImVec2(barX + barWidth, barY + barHeight), kRed);

        float target = std::isfinite(levelDbfs)
            ? std::clamp((levelDbfs + kMeterRangeDb) / kMeterRangeDb, 0.0f, 1.0f)
            : 0.0f;
        static float needlePosition = 0.0f;
        const float dt = std::clamp(deltaTime, 0.0f, 0.1f);
        const float smoothing = 1.0f - std::exp(-dt * 18.0f);
        needlePosition += (target - needlePosition) * smoothing;

        const float needleAngle = 3.14159265358979323846f +
            3.14159265358979323846f * needlePosition;
        const ImVec2 needleTip(pivotX + std::cos(needleAngle) * (radius - 4.0f * scale),
                               pivotY + std::sin(needleAngle) * (radius - 4.0f * scale));
        drawList->AddLine(ImVec2(pivotX, pivotY), needleTip, kNeedle, std::max(1.25f, 1.25f * scale));
        drawList->AddCircleFilled(ImVec2(pivotX, pivotY), 2.0f * scale, kPivot);
    }

    void drawClock(ImDrawList* drawList, const ImVec2& pos, float width, float height) {
        const float scale = style::uiScale;
        const float rounding = 3.0f * scale;
        const ImVec2 end(pos.x + width, pos.y + height);
        drawList->AddRectFilled(pos, end, kClockBackground, rounding);
        drawList->AddRect(pos, end, kClockBorder, rounding, 0, std::max(1.0f, scale));

        static ClockCache cache;
        updateClock(cache);

        const float fontSize = 9.0f * scale;
        const float rowHeight = 14.0f * scale;
        const float contentWidth = 14.0f * fontSize * 0.62f;
        const float textX = pos.x + (width - contentWidth) * 0.5f;
        const float textY = pos.y + (height - rowHeight * 2.0f) * 0.5f;
        drawFixedCellText(drawList, ImVec2(textX, textY), cache.utc, kClockText, fontSize);
        drawFixedCellText(drawList, ImVec2(textX, textY + rowHeight), cache.local, kClockText, fontSize);
    }
}

namespace receiver_status_panel {
    void draw(ImDrawList* drawList, const ImVec2& position, float levelDbfs, float deltaTime) {
        if (drawList == nullptr) { return; }

        const float scale = style::uiScale;
        const float analogWidth = kAnalogWidth * scale;
        const float clockWidth = kClockWidth * scale;
        const float height = kPanelHeight * scale;
        const float gap = kPanelGap * scale;

        drawAnalog(drawList, position, analogWidth, height, levelDbfs, deltaTime);
        drawClock(drawList, ImVec2(position.x + analogWidth + gap, position.y),
                  clockWidth, height);
    }
}
