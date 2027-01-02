#include "receiver_status_panel.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>

#include <gui/style.h>

namespace {
    constexpr float kMeterRangeDb = 90.0f;
    constexpr float kAnalogWidth = 174.0f;
    constexpr float kClockWidth = 124.0f;
    constexpr float kPanelHeight = 42.0f;
    constexpr float kPanelGap = 8.0f;

    constexpr ImU32 kBezel = IM_COL32(54, 43, 31, 255);
    constexpr ImU32 kBezelHighlight = IM_COL32(255, 216, 145, 255);
    constexpr ImU32 kAmberTopLeft = IM_COL32(255, 195, 82, 255);
    constexpr ImU32 kAmberTopRight = IM_COL32(246, 171, 57, 255);
    constexpr ImU32 kAmberBottomRight = IM_COL32(218, 126, 35, 255);
    constexpr ImU32 kAmberBottomLeft = IM_COL32(235, 151, 43, 255);
    constexpr ImU32 kGraphite = IM_COL32(39, 34, 28, 255);
    constexpr ImU32 kNeedle = IM_COL32(190, 28, 25, 255);
    constexpr ImU32 kNeedleShadow = IM_COL32(55, 25, 17, 150);
    constexpr ImU32 kPivot = IM_COL32(44, 39, 34, 255);
    constexpr ImU32 kPivotCenter = IM_COL32(224, 211, 185, 255);
    constexpr ImU32 kGreen = IM_COL32(38, 151, 63, 255);
    constexpr ImU32 kYellow = IM_COL32(237, 183, 39, 255);
    constexpr ImU32 kRed = IM_COL32(205, 43, 35, 255);

    constexpr ImU32 kClockFrameTopLeft = IM_COL32(83, 91, 91, 255);
    constexpr ImU32 kClockFrameTopRight = IM_COL32(177, 187, 184, 255);
    constexpr ImU32 kClockFrameBottomRight = IM_COL32(62, 69, 70, 255);
    constexpr ImU32 kClockFrameBottomLeft = IM_COL32(119, 129, 126, 255);
    constexpr ImU32 kClockScreenTopLeft = IM_COL32(225, 230, 222, 255);
    constexpr ImU32 kClockScreenTopRight = IM_COL32(198, 207, 201, 255);
    constexpr ImU32 kClockScreenBottomRight = IM_COL32(139, 150, 145, 255);
    constexpr ImU32 kClockScreenBottomLeft = IM_COL32(176, 187, 179, 255);
    constexpr ImU32 kClockText = IM_COL32(31, 38, 36, 255);
    constexpr ImU32 kClockTextHighlight = IM_COL32(247, 250, 244, 115);

    struct ClockCache {
        std::time_t second = static_cast<std::time_t>(-1);
        char utc[10] = "UTC --:--";
        char local[12] = "LOCAL --:--";
    };

    void updateClock(ClockCache& cache) {
        const std::time_t now = std::time(nullptr);
        if (now == cache.second) { return; }
        cache.second = now;

        std::tm utcTime{};
        std::tm localTime{};
        if (gmtime_r(&now, &utcTime) == nullptr ||
            localtime_r(&now, &localTime) == nullptr) {
            std::snprintf(cache.utc, sizeof(cache.utc), "UTC --:--");
            std::snprintf(cache.local, sizeof(cache.local), "LOCAL --:--");
            return;
        }

        char utcClock[6]{};
        char localClock[6]{};
        std::strftime(utcClock, sizeof(utcClock), "%H:%M", &utcTime);
        std::strftime(localClock, sizeof(localClock), "%H:%M", &localTime);
        std::snprintf(cache.utc, sizeof(cache.utc), "UTC %s", utcClock);
        std::snprintf(cache.local, sizeof(cache.local), "LOCAL %s", localClock);
    }

    void drawCenteredClockLine(ImDrawList* drawList, ImFont* font,
                               const ImVec2& pos, float width, float fontSize,
                               const char* text) {
        const ImVec2 textSize = font->CalcTextSizeA(fontSize, 10000.0f, 0.0f, text);
        const ImVec2 textPos(pos.x + (width - textSize.x) * 0.5f, pos.y);
        drawList->AddText(font, fontSize,
                          ImVec2(textPos.x, textPos.y - 0.5f),
                          kClockTextHighlight, text);
        drawList->AddText(font, fontSize, textPos, kClockText, text);
    }

    void drawAnalog(ImDrawList* drawList, const ImVec2& pos, float width,
                    float height, float levelDbfs, float deltaTime) {
        const float scale = style::uiScale;
        const float rounding = 4.0f * scale;
        const ImVec2 end(pos.x + width, pos.y + height);
        const ImVec2 shadowMin(pos.x + 1.0f * scale, pos.y + 1.5f * scale);
        const ImVec2 shadowMax(end.x + 1.0f * scale, end.y + 1.5f * scale);

        drawList->AddRectFilled(shadowMin, shadowMax,
                                IM_COL32(0, 0, 0, 65), rounding);
        drawList->AddRectFilled(pos, end, kBezel, rounding);

        const float inset = 2.5f * scale;
        const ImVec2 faceMin(pos.x + inset, pos.y + inset);
        const ImVec2 faceMax(end.x - inset, end.y - inset);
        drawList->AddRectFilledMultiColor(faceMin, faceMax,
                                          kAmberTopLeft, kAmberTopRight,
                                          kAmberBottomRight, kAmberBottomLeft);
        drawList->AddRect(faceMin, faceMax, kBezelHighlight,
                          rounding * 0.72f, 0, std::max(1.0f, scale));
        drawList->AddLine(ImVec2(faceMin.x + 5.0f * scale, faceMin.y + 1.0f * scale),
                          ImVec2(faceMax.x - 5.0f * scale, faceMin.y + 1.0f * scale),
                          IM_COL32(255, 232, 181, 155), std::max(1.0f, scale));

        const float left = pos.x + 11.0f * scale;
        const float right = end.x - 11.0f * scale;
        const float pivotX = (left + right) * 0.5f;
        const float pivotY = end.y - 7.0f * scale;
        static constexpr float tickFractions[] = {
            0.00f, 0.12f, 0.24f, 0.36f, 0.48f, 0.65f, 0.82f, 1.00f
        };
        static const char* tickLabels[] = {
            "S1", "S3", "S5", "S7", "S9", "+20", "+40", "+60"
        };
        const float labelFontSize = 7.8f * scale;
        const float labelY = pos.y + 21.0f * scale;
        ImFont* font = ImGui::GetFont();

        ImVec2 arcPoints[33];
        for (int i = 0; i < 33; ++i) {
            const float t = static_cast<float>(i) / 32.0f;
            const float x = left + (right - left) * t;
            const float y = pos.y + 18.0f * scale -
                            std::sin(3.14159265358979323846f * t) * 11.0f * scale;
            arcPoints[i] = ImVec2(x, y);
        }
        drawList->AddPolyline(arcPoints, 33, IM_COL32(255, 224, 159, 165),
                              false, std::max(2.0f, 2.0f * scale));
        drawList->AddPolyline(arcPoints, 33, kGraphite,
                              false, std::max(1.0f, 1.25f * scale));

        for (int i = 0; i < 8; ++i) {
            const float t = tickFractions[i];
            const float x = left + (right - left) * t;
            const float y = pos.y + 18.0f * scale -
                            std::sin(3.14159265358979323846f * t) * 11.0f * scale;
            const ImU32 tickColor = i >= 5 ? kRed : kGraphite;
            const float tickLength = (i == 0 || i == 4 || i == 7) ? 3.5f : 2.5f;
            drawList->AddLine(ImVec2(x, y - 1.0f * scale),
                              ImVec2(x, y + tickLength * scale),
                              tickColor, std::max(1.0f, 1.25f * scale));
            const ImVec2 textSize = font->CalcTextSizeA(
                labelFontSize, 1000.0f, 0.0f, tickLabels[i]);
            drawList->AddText(font, labelFontSize,
                              ImVec2(x - textSize.x * 0.5f, labelY),
                              tickColor, tickLabels[i]);
        }

        const float barX = pos.x + 10.0f * scale;
        const float barY = end.y - 5.0f * scale;
        const float barWidth = width - 20.0f * scale;
        const float barHeight = 2.5f * scale;
        drawList->AddRectFilled(ImVec2(barX - 0.5f * scale, barY - 0.5f * scale),
                                ImVec2(barX + barWidth + 0.5f * scale,
                                       barY + barHeight + 0.5f * scale),
                                kGraphite);
        drawList->AddRectFilled(ImVec2(barX, barY),
                                ImVec2(barX + barWidth * 0.36f, barY + barHeight), kGreen);
        drawList->AddRectFilled(ImVec2(barX + barWidth * 0.36f, barY),
                                ImVec2(barX + barWidth * 0.48f, barY + barHeight), kYellow);
        drawList->AddRectFilled(ImVec2(barX + barWidth * 0.48f, barY),
                                ImVec2(barX + barWidth, barY + barHeight), kRed);

        float target = 0.0f;
        if (std::isfinite(levelDbfs)) {
            target = std::clamp((levelDbfs + kMeterRangeDb) / kMeterRangeDb, 0.0f, 1.0f);
        }
        static float needlePosition = 0.0f;
        const float dt = std::clamp(deltaTime, 0.0f, 0.1f);
        const float smoothing = 1.0f - std::exp(-dt * 18.0f);
        needlePosition += (target - needlePosition) * smoothing;

        const float needleX = left + (right - left) * needlePosition;
        const float needleY = pos.y + 18.0f * scale -
                              std::sin(3.14159265358979323846f * needlePosition) * 11.0f * scale;
        const ImVec2 needleTip(needleX, needleY);
        drawList->AddLine(ImVec2(pivotX + 0.5f * scale, pivotY + 0.7f * scale),
                          ImVec2(needleTip.x + 0.5f * scale, needleTip.y + 0.7f * scale),
                          kNeedleShadow, std::max(2.5f, 2.5f * scale));
        drawList->AddLine(ImVec2(pivotX, pivotY), needleTip,
                          kNeedle, std::max(1.7f, 1.7f * scale));
        drawList->AddCircleFilled(needleTip, 1.6f * scale, kNeedle);
        drawList->AddCircleFilled(ImVec2(pivotX, pivotY),
                                  3.1f * scale, kPivot);
        drawList->AddCircleFilled(ImVec2(pivotX, pivotY),
                                  1.45f * scale, kPivotCenter);
    }

    void drawClock(ImDrawList* drawList, const ImVec2& pos, float width, float height) {
        const float scale = style::uiScale;
        const float rounding = 4.0f * scale;
        const ImVec2 end(pos.x + width, pos.y + height);
        const ImVec2 shadowMin(pos.x + 1.0f * scale, pos.y + 1.5f * scale);
        const ImVec2 shadowMax(end.x + 1.0f * scale, end.y + 1.5f * scale);
        drawList->AddRectFilled(shadowMin, shadowMax,
                                IM_COL32(0, 0, 0, 55), rounding);
        drawList->AddRectFilled(pos, end, IM_COL32(48, 55, 55, 255), rounding);
        const float frameInset = 1.5f * scale;
        const ImVec2 frameMin(pos.x + frameInset, pos.y + frameInset);
        const ImVec2 frameMax(end.x - frameInset, end.y - frameInset);
        drawList->AddRectFilledMultiColor(frameMin, frameMax,
                                          kClockFrameTopLeft, kClockFrameTopRight,
                                          kClockFrameBottomRight, kClockFrameBottomLeft);
        drawList->AddRect(pos, end, IM_COL32(39, 46, 46, 255),
                          rounding, 0, std::max(1.0f, scale));

        const float inset = 5.0f * scale;
        const ImVec2 screenMin(pos.x + inset, pos.y + inset);
        const ImVec2 screenMax(end.x - inset, end.y - inset);
        drawList->AddRectFilledMultiColor(screenMin, screenMax,
                                          kClockScreenTopLeft, kClockScreenTopRight,
                                          kClockScreenBottomRight, kClockScreenBottomLeft);
        drawList->AddRect(screenMin, screenMax, IM_COL32(75, 84, 81, 220),
                          1.5f * scale, 0, std::max(1.0f, scale));
        drawList->AddLine(ImVec2(screenMin.x + 3.0f * scale, screenMin.y + 1.0f * scale),
                          ImVec2(screenMax.x - 3.0f * scale, screenMin.y + 1.0f * scale),
                          IM_COL32(255, 255, 245, 120), std::max(1.0f, scale));

        static ClockCache cache;
        updateClock(cache);

        ImFont* font = ImGui::GetFont();
        const float fontSize = 10.2f * scale;
        const float rowGap = 1.0f * scale;
        const ImVec2 utcSize = font->CalcTextSizeA(fontSize, 10000.0f, 0.0f, cache.utc);
        const ImVec2 localSize = font->CalcTextSizeA(fontSize, 10000.0f, 0.0f, cache.local);
        const float contentHeight = utcSize.y + rowGap + localSize.y;
        const float textY = screenMin.y +
                            ((screenMax.y - screenMin.y) - contentHeight) * 0.5f;
        drawCenteredClockLine(drawList, font, ImVec2(screenMin.x, textY),
                              screenMax.x - screenMin.x, fontSize, cache.utc);
        drawCenteredClockLine(drawList, font, ImVec2(screenMin.x, textY + utcSize.y + rowGap),
                              screenMax.x - screenMin.x, fontSize, cache.local);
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

        // Keep the approved left-to-right order: clock, analog meter, digital meter.
        drawClock(drawList, position, clockWidth, height);
        drawAnalog(drawList, ImVec2(position.x + clockWidth + gap, position.y),
                   analogWidth, height, levelDbfs, deltaTime);
    }
}
