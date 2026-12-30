#include <gui/widgets/frequency_select.h>
#include <gui/widgets/bandplan.h>
#include <gui/widgets/frequency_band_utils.h>
#include <gui/widgets/popup_dialog.h>
#include <config.h>
#include <core.h>
#include <radio_interface.h>
#include <gui/style.h>
#include <gui/gui.h>
#include <backend.h>
#include <utils/hrfreq.h>
#include <cstdlib>
#include <cstring>
#include <cctype>
#include <cmath>
#include <algorithm>
#include <vector>
#ifdef __ANDROID__
#include <android_backend.h>
#endif

#ifndef IMGUI_DEFINE_MATH_OPERATORS
#define IMGUI_DEFINE_MATH_OPERATORS
#endif
#include <imgui/imgui_internal.h>

namespace {
    constexpr int kFirstFrequencyDigit = 2;
    constexpr uint64_t kMaximumFrequencyHz = 9999999999ULL;
}

bool isInArea(ImVec2 val, ImVec2 min, ImVec2 max) {
    return val.x >= min.x && val.x < max.x && val.y >= min.y && val.y < max.y;
}

// Map logical UI coordinates onto the actual framebuffer pixel grid. At
// fractional framebuffer scales the snapped logical coordinate remains
// fractional, preserving subpixel placement without soft physical-pixel edges.
struct FrequencyPixelGrid {
    float scaleX;
    float scaleY;

    static float validScale(float scale) {
        return (std::isfinite(scale) && scale > 0.0f) ? scale : 1.0f;
    }

    explicit FrequencyPixelGrid(const ImVec2& framebufferScale)
        : scaleX(validScale(framebufferScale.x)),
          scaleY(validScale(framebufferScale.y)) {}

    float snapX(float value) const {
        return std::round(value * scaleX) / scaleX;
    }

    float snapY(float value) const {
        return std::round(value * scaleY) / scaleY;
    }

    float physicalScale() const {
        // Framebuffer scales are normally uniform. The geometric mean keeps
        // stroke and antialias quantization stable if a backend reports
        // slightly different horizontal and vertical scale factors.
        return std::sqrt(scaleX * scaleY);
    }

    float onePhysicalPixel() const {
        return 1.0f / physicalScale();
    }

    float snapThickness(float value) const {
        const float scale = physicalScale();
        return std::max(1.0f / scale, std::round(value * scale) / scale);
    }
};

static const uint8_t kSevenSegmentMasks[10] = {
    0x3F, 0x06, 0x5B, 0x4F, 0x66,
    0x6D, 0x7D, 0x07, 0x7F, 0x6F
};

struct FrequencyDisplayPalette {
    ImU32 lit;
    ImU32 dimLit;
    ImU32 glow;
    ImU32 dimGlow;
    ImU32 unlit;
    ImU32 dot;
    ImU32 dimDot;
    ImU32 hoverIncrease;
    ImU32 hoverDecrease;
    ImU32 bezel;
    ImU32 bezelBorder;
    float bezelRounding;
};

static const FrequencyDisplayPalette& getFrequencyDisplayPalette(int style) {
    static const FrequencyDisplayPalette amber = {
        IM_COL32(255, 185, 88, 255), IM_COL32(255, 174, 73, 105),
        IM_COL32(255, 142, 42, 54), IM_COL32(255, 142, 42, 10),
        IM_COL32(255, 147, 55, 24), IM_COL32(255, 185, 88, 235),
        IM_COL32(255, 174, 73, 95), IM_COL32(255, 184, 88, 45),
        IM_COL32(255, 135, 52, 45), IM_COL32(12, 17, 20, 250),
        IM_COL32(126, 88, 43, 165), 5.0f
    };
    static const FrequencyDisplayPalette icom = {
        IM_COL32(211, 234, 255, 255), IM_COL32(165, 204, 232, 112),
        IM_COL32(112, 183, 255, 76), IM_COL32(112, 183, 239, 18),
        IM_COL32(128, 173, 210, 23), IM_COL32(211, 234, 255, 235),
        IM_COL32(165, 204, 232, 105), IM_COL32(125, 190, 245, 42),
        IM_COL32(89, 151, 205, 42), IM_COL32(10, 19, 29, 250),
        IM_COL32(91, 139, 177, 170), 6.0f
    };
    static const FrequencyDisplayPalette kenwood = {
        IM_COL32(91, 239, 226, 255), IM_COL32(75, 211, 204, 108),
        IM_COL32(28, 202, 192, 48), IM_COL32(28, 202, 192, 10),
        IM_COL32(46, 139, 139, 25), IM_COL32(91, 239, 226, 238),
        IM_COL32(75, 211, 204, 100), IM_COL32(43, 206, 197, 45),
        IM_COL32(29, 159, 164, 45), IM_COL32(7, 20, 23, 250),
        IM_COL32(48, 139, 145, 175), 5.0f
    };

    switch (style) {
        case FREQUENCY_DISPLAY_ICOM_LCD: return icom;
        case FREQUENCY_DISPLAY_KENWOOD: return kenwood;
        default: return amber;
    }
}

// Icom uses rounded LCD-like capsules; Amber and Kenwood use faceted
// segments, with Kenwood's heavier geometry and stronger chamfered ends.
static void drawFrequencySegment(ImDrawList* drawList, const ImVec4& rect,
                                 const FrequencyPixelGrid& pixelGrid,
                                 ImU32 color, int style, float glowPad = 0.0f) {
    // Align the segment body to physical pixels, then retain fractional glow
    // expansion so the halo stays soft rather than becoming a hard outline.
    const float left = pixelGrid.snapX(rect.x) - glowPad;
    const float top = pixelGrid.snapY(rect.y) - glowPad;
    const float right = pixelGrid.snapX(rect.z) + glowPad;
    const float bottom = pixelGrid.snapY(rect.w) + glowPad;
    const float width = right - left;
    const float height = bottom - top;

    if (style == FREQUENCY_DISPLAY_ICOM_LCD) {
        const float rounding = height * 0.5f;
        drawList->AddRectFilled(ImVec2(left, top), ImVec2(right, bottom), color, rounding);
        return;
    }

    const bool horizontal = width >= height;
    const float shortSide = std::min(width, height);
    const float bevelFactor = (style == FREQUENCY_DISPLAY_KENWOOD) ? 0.42f : 0.24f;
    const float bevel = shortSide * bevelFactor;
    ImVec2 points[6];

    if (horizontal) {
        const float midY = (top + bottom) * 0.5f;
        points[0] = ImVec2(left + bevel, top);
        points[1] = ImVec2(right - bevel, top);
        points[2] = ImVec2(right, midY);
        points[3] = ImVec2(right - bevel, bottom);
        points[4] = ImVec2(left + bevel, bottom);
        points[5] = ImVec2(left, midY);
    }
    else {
        const float midX = (left + right) * 0.5f;
        points[0] = ImVec2(left, top + bevel);
        points[1] = ImVec2(midX, top);
        points[2] = ImVec2(right, top + bevel);
        points[3] = ImVec2(right, bottom - bevel);
        points[4] = ImVec2(midX, bottom);
        points[5] = ImVec2(left, bottom - bevel);
    }
    drawList->AddConvexPolyFilled(points, 6, color);
}

static ImU32 applyDigitOpacity(ImU32 color, float opacity) {
    opacity = std::clamp(opacity, 0.0f, 1.0f);
    if (opacity >= 0.999f) { return color; }
    const ImU32 alpha = (color >> 24) & 0xffu;
    const ImU32 fadedAlpha = (ImU32)std::lround((float)alpha * opacity);
    return (color & 0x00ffffffu) | (fadedAlpha << 24);
}

static void drawDigitalDigit(ImDrawList* drawList, int digit, const ImVec2& cellMin,
                             float cellWidth, float cellHeight, int style,
                             const FrequencyPixelGrid& pixelGrid,
                             const FrequencyDisplayPalette& palette, bool leadingZero,
                             float opacity) {
    digit = std::clamp(digit, 0, 9);

    // Quantize dimensions in framebuffer pixels, not logical UI units. This
    // retains fractional logical coordinates at 1.25x/1.5x/2x framebuffer scale
    // while keeping the segment weight consistent on the actual display.
    const float width = pixelGrid.snapX(cellWidth * ((style == FREQUENCY_DISPLAY_ICOM_LCD) ? 0.85f : 0.88f));
    // Fill the digit cell more fully while keeping balanced gaps and bezel clearance.
    const float height = pixelGrid.snapY(cellHeight * 0.90f);
    const float x = pixelGrid.snapX(cellMin.x + (cellWidth - width) * 0.5f);
    const float y = pixelGrid.snapY(cellMin.y + (cellHeight - height) * 0.5f);
    const float thicknessFactor = (style == FREQUENCY_DISPLAY_ICOM_LCD) ? 0.087f
                                : (style == FREQUENCY_DISPLAY_KENWOOD) ? 0.128f : 0.105f;
    const float thickness = pixelGrid.snapThickness(std::min(width, height) * thicknessFactor);
    const float middle = pixelGrid.snapY(y + height * 0.5f);
    const float right = pixelGrid.snapX(x + width);
    const float bottom = pixelGrid.snapY(y + height);
    const ImU32 litColor = applyDigitOpacity(leadingZero ? palette.dimLit : palette.lit, opacity);
    const ImU32 glowColor = applyDigitOpacity(leadingZero ? palette.dimGlow : palette.glow, opacity);
    const ImU32 unlitColor = applyDigitOpacity(palette.unlit, opacity);

    // Amber remains the everyday/default style, so keep its original
    // AddRectFilled path and segment metrics. This avoids extra polygon
    // tessellation in the normal display path, especially with software GL.
    if (style == FREQUENCY_DISPLAY_AMBER) {
        const float gap = thickness * 0.18f;
        const ImVec2 segmentMin[7] = {
            ImVec2(x + thickness, y),
            ImVec2(right - thickness, y + thickness),
            ImVec2(right - thickness, middle + gap),
            ImVec2(x + thickness, bottom - thickness),
            ImVec2(x, middle + gap),
            ImVec2(x, y + thickness),
            ImVec2(x + thickness, middle - thickness * 0.5f)
        };
        const ImVec2 segmentMax[7] = {
            ImVec2(right - thickness, y + thickness),
            ImVec2(right, middle - gap),
            ImVec2(right, bottom - thickness),
            ImVec2(right - thickness, bottom),
            ImVec2(x + thickness, bottom - thickness),
            ImVec2(x + thickness, middle - gap),
            ImVec2(right - thickness, middle + thickness * 0.5f)
        };

        const float glow = thickness * 0.65f;
        for (int i = 0; i < 7; i++) {
            const bool active = (kSevenSegmentMasks[digit] & (1u << i)) != 0;
            if (active) {
                drawList->AddRectFilled(
                    ImVec2(pixelGrid.snapX(segmentMin[i].x) - glow,
                           pixelGrid.snapY(segmentMin[i].y) - glow),
                    ImVec2(pixelGrid.snapX(segmentMax[i].x) + glow,
                           pixelGrid.snapY(segmentMax[i].y) + glow),
                    glowColor, thickness
                );
            }
            drawList->AddRectFilled(
                ImVec2(pixelGrid.snapX(segmentMin[i].x), pixelGrid.snapY(segmentMin[i].y)),
                ImVec2(pixelGrid.snapX(segmentMax[i].x), pixelGrid.snapY(segmentMax[i].y)),
                active ? litColor : unlitColor, thickness * 0.5f
            );
        }
        return;
    }

    const float verticalGap = thickness * ((style == FREQUENCY_DISPLAY_KENWOOD) ? 0.28f : 0.38f);
    const float horizontalInset = thickness * 0.52f;

    // Icom and Kenwood use their own geometry, but share the same cell center.
    const ImVec4 segments[7] = {
        ImVec4(x + horizontalInset, y, right - horizontalInset, y + thickness),
        ImVec4(right - thickness, y + thickness * 0.52f, right, middle - verticalGap),
        ImVec4(right - thickness, middle + verticalGap, right, bottom - thickness * 0.52f),
        ImVec4(x + horizontalInset, bottom - thickness, right - horizontalInset, bottom),
        ImVec4(x, middle + verticalGap, x + thickness, bottom - thickness * 0.52f),
        ImVec4(x, y + thickness * 0.52f, x + thickness, middle - verticalGap),
        ImVec4(x + horizontalInset, middle - thickness * 0.5f,
               right - horizontalInset, middle + thickness * 0.5f)
    };

    const float glowPad = thickness * ((style == FREQUENCY_DISPLAY_ICOM_LCD) ? 0.50f : 0.42f);
    for (int i = 0; i < 7; i++) {
        const bool active = (kSevenSegmentMasks[digit] & (1u << i)) != 0;
        if (active) {
            drawFrequencySegment(drawList, segments[i], pixelGrid, glowColor, style, glowPad);
        }
        drawFrequencySegment(drawList, segments[i], pixelGrid,
                             active ? litColor : unlitColor, style);
    }
}
FrequencySelect::FrequencySelect() {
}

void FrequencySelect::init() {
    for (int i = 0; i < 12; i++) {
        digits[i] = 0;
        displayedDigits[i] = 0;
        transitionFromDigits[i] = 0;
        digitTransitionStart[i] = -1.0;
    }
    digitAnimationInitialized = false;
}

void FrequencySelect::setDisplayStyle(int style) {
    displayStyle = std::clamp(style, (int)FREQUENCY_DISPLAY_AMBER,
                              (int)FREQUENCY_DISPLAY_KENWOOD);
}

void FrequencySelect::onPosChange() {
    // Round the glyph metrics (fractional at fractional UI scales) so this
    // computation stays identical to getWidth() — both must produce the same
    // cachedWidth_ or the top-bar layout shifts whenever the other one runs.
    ImVec2 digitSz = ImGui::CalcTextSize("0");
    ImVec2 commaSz = ImGui::CalcTextSize(".");
    int digitHeight = (int)roundf(digitSz.y);
    int digitWidth = (int)roundf(digitSz.x);
    int commaWidth = (int)roundf(commaSz.x);
    int commaOffset = 0;
    for (int i = firstDigit; i < 12; i++) {
        int pos = i - firstDigit;
        digitTopMins[i] = ImVec2(widgetPos.x + (pos * digitWidth) + commaOffset, widgetPos.y);
        digitBottomMins[i] = ImVec2(widgetPos.x + (pos * digitWidth) + commaOffset, widgetPos.y + (digitHeight / 2));

        digitTopMaxs[i] = ImVec2(widgetPos.x + (pos * digitWidth) + commaOffset + digitWidth, widgetPos.y + (digitHeight / 2));
        digitBottomMaxs[i] = ImVec2(widgetPos.x + (pos * digitWidth) + commaOffset + digitWidth, widgetPos.y + digitHeight);

        if ((i + 1) % 3 == 0 && i < 11) {
            commaOffset += commaWidth;
        }
    }
    // commaOffset now holds the total accumulated comma width — reuse it for the
    // width cache rather than recomputing with a separate PushFont/CalcTextSize pair.
    cachedWidth_ = (12 - firstDigit) * digitWidth + commaOffset + style::dp(21.0f);
}

void FrequencySelect::incrementDigit(int i) {
    if (i < firstDigit || i >= 12) {
        return;
    }

    // Check the value before changing any digit so carrying cannot wrap
    // the ten-digit display from 9,999,999,999 back to zero.
    uint64_t current = 0;
    for (int j = firstDigit; j < 12; j++) {
        current = (current * 10) + (uint64_t)digits[j];
    }

    uint64_t step = 1;
    for (int j = i + 1; j < 12; j++) {
        step *= 10;
    }
    if (current > kMaximumFrequencyHz - step) {
        return;
    }

    if (digits[i] < 9) {
        digits[i]++;
    }
    else {
        digits[i] = 0;
        incrementDigit(i - 1);
    }
    frequencyChanged = true;
}

void FrequencySelect::decrementDigit(int i) {
    if (i < firstDigit || i >= 12) {
        return;
    }
    if (digits[i] > 0) {
        digits[i]--;
    }
    else {
        if (i == firstDigit) { return; }

        // Check whether a more significant visible digit is non-zero.
        bool otherNoneZero = false;
        for (int j = i - 1; j >= firstDigit; j--) {
            if (digits[j] > 0) {
                otherNoneZero = true;
                break;
            }
        }
        if (!otherNoneZero) { return; }

        digits[i] = 9;
        decrementDigit(i - 1);
    }
    frequencyChanged = true;
}

void FrequencySelect::moveCursorToDigit(int i) {
    double xpos, ypos;
    backend::getMouseScreenPos(xpos, ypos);
    double nxpos = (digitTopMaxs[i].x + digitTopMins[i].x) / 2.0;
    backend::setMouseScreenPos(nxpos, ypos);
}

float FrequencySelect::getWidth() {
    // getWidth() is called during top-bar layout before draw() runs, so it
    // must refresh the cache itself when the scale changes — otherwise the
    // first scaled frame reserves space using old-scale digit widths.
    uint64_t currentScaleEpoch = style::scaleEpoch();
    if (currentScaleEpoch != lastScaleEpoch || cachedWidth_ == 0.0f) {
        ImGui::PushFont(style::bigFont);
        // Same rounded metrics as onPosChange() — the two must agree exactly.
        int digitWidth = (int)roundf(ImGui::CalcTextSize("0").x);
        int commaWidth = (int)roundf(ImGui::CalcTextSize(".").x);
        ImGui::PopFont();
        int commaCount = 0;
        for (int i = firstDigit; i < 11; i++) {
            if ((i + 1) % 3 == 0) { commaCount++; }
        }
        cachedWidth_ = (12 - firstDigit) * digitWidth + commaCount * commaWidth + style::dp(21.0f);
        // Don't update lastScaleEpoch here — draw() still needs to see the
        // change to recompute the digit position arrays.
    }
    return cachedWidth_;
}

void FrequencySelect::draw() {
    auto window = ImGui::GetCurrentWindow();
    auto io = ImGui::GetIO();
    const FrequencyPixelGrid pixelGrid(io.DisplayFramebufferScale);
    widgetPos = ImGui::GetWindowContentRegionMin();
    ImVec2 cursorPos = ImGui::GetCursorPos();
    widgetPos.x += window->Pos.x + cursorPos.x;
    ImGui::PushFont(style::bigFont);
    ImVec2 digitSz = ImGui::CalcTextSize("0");
    ImVec2 commaSz = ImGui::CalcTextSize(".");
    // Align the origin to framebuffer pixels while retaining fractional
    // logical coordinates whenever the framebuffer scale is fractional.
    widgetPos.x = pixelGrid.snapX(widgetPos.x + style::dp(4.0f));
    widgetPos.y = pixelGrid.snapY(window->Pos.y + cursorPos.y -
                                  ((digitSz.y / 2.0f) - ceilf(15 * style::uiScale) - 5));

    // The readout always uses ten digits (one + three groups of three).
    firstDigit = kFirstFrequencyDigit;

    uint64_t currentScaleEpoch = style::scaleEpoch();
    if (widgetPos.x != lastWidgetPos.x || widgetPos.y != lastWidgetPos.y || currentScaleEpoch != lastScaleEpoch) {
        lastWidgetPos = widgetPos;
        lastScaleEpoch = currentScaleEpoch;
        onPosChange();
    }

    const FrequencyDisplayPalette& palette = getFrequencyDisplayPalette(displayStyle);
    const float displayPadX = style::dp(4.0f);
    const float displayPadY = style::dp(3.0f);
    const ImVec2 displayMin(pixelGrid.snapX(widgetPos.x - displayPadX),
                            pixelGrid.snapY(widgetPos.y - displayPadY));
    const ImVec2 displayMax(pixelGrid.snapX(digitBottomMaxs[11].x + displayPadX),
                            pixelGrid.snapY(digitBottomMaxs[11].y + displayPadY));

    // Keep high-quality filled-edge and line antialiasing for this custom
    // vector readout even if a theme changes the application's global style.
    const ImDrawListFlags previousDrawListFlags = window->DrawList->Flags;
    const float previousFringeScale = window->DrawList->_FringeScale;
    window->DrawList->Flags |= ImDrawListFlags_AntiAliasedFill | ImDrawListFlags_AntiAliasedLines;
    window->DrawList->_FringeScale = pixelGrid.onePhysicalPixel();
    window->DrawList->AddRectFilled(displayMin, displayMax, palette.bezel, style::dp(palette.bezelRounding));
    window->DrawList->AddRect(displayMin, displayMax, palette.bezelBorder,
                              style::dp(palette.bezelRounding), 0, style::dp(1.0f));
    ImGui::ItemSize(ImRect(displayMin, displayMax));

    // Same rounded metrics as onPosChange() so the seven-segment digits stay
    // aligned with the original click, wheel and keyboard hitboxes.
    int digitWidth = (int)roundf(digitSz.x);
    int digitHeight = (int)roundf(digitSz.y);
    int commaWidth = (int)roundf(commaSz.x);
    int commaOffset = 0;
    bool zeros = true;
    // A short, eased crossfade keeps digit changes responsive without a hard visual snap.
    constexpr double digitTransitionSeconds = 0.045;
    const double animationTime = ImGui::GetTime();

    if (!digitAnimationInitialized) {
        for (int i = 0; i < 12; i++) {
            displayedDigits[i] = digits[i];
            transitionFromDigits[i] = digits[i];
            digitTransitionStart[i] = -1.0;
        }
        digitAnimationInitialized = true;
    }

    for (int i = firstDigit; i < 12; i++) {
        if (digits[i] != 0) {
            zeros = false;
        }
        int pos = i - firstDigit;
        if (digits[i] != displayedDigits[i]) {
            // Keep an in-flight transition's origin/time stable while tuning
            // quickly; only its target digit follows the live dial value.
            if (digitTransitionStart[i] < 0.0) {
                transitionFromDigits[i] = displayedDigits[i];
                digitTransitionStart[i] = animationTime;
            }
            displayedDigits[i] = digits[i];
        }

        float transition = 1.0f;
        if (digitTransitionStart[i] >= 0.0) {
            const float linear = std::clamp(
                (float)((animationTime - digitTransitionStart[i]) / digitTransitionSeconds),
                0.0f, 1.0f);
            transition = linear * linear * (3.0f - 2.0f * linear);
            if (linear >= 1.0f) { digitTransitionStart[i] = -1.0; }
        }

        const ImVec2 digitPos(widgetPos.x + (pos * digitWidth) + commaOffset, widgetPos.y);
        if (transition < 1.0f) {
            drawDigitalDigit(window->DrawList, transitionFromDigits[i], digitPos,
                             (float)digitWidth, (float)digitHeight,
                             displayStyle, pixelGrid, palette, zeros, 1.0f - transition);
            drawDigitalDigit(window->DrawList, digits[i], digitPos,
                             (float)digitWidth, (float)digitHeight,
                             displayStyle, pixelGrid, palette, zeros, transition);
        }
        else {
            drawDigitalDigit(window->DrawList, digits[i], digitPos,
                             (float)digitWidth, (float)digitHeight,
                             displayStyle, pixelGrid, palette, zeros, 1.0f);
        }

        if ((i + 1) % 3 == 0 && i < 11) {
            const float dotX = pixelGrid.snapX(widgetPos.x + ((pos + 1) * digitWidth) + commaOffset + (commaWidth * 0.5f));
            // Keep the group dots aligned with the enlarged digits' lower baseline.
            const float dotY = pixelGrid.snapY(widgetPos.y + (digitHeight * 0.92f));
            ImU32 dotColor = zeros ? palette.dimDot : palette.dot;
            window->DrawList->AddCircleFilled(ImVec2(dotX, dotY), style::dp(1.5f), dotColor);
            commaOffset += commaWidth;
        }
    }

    window->DrawList->Flags = previousDrawListFlags;
    window->DrawList->_FringeScale = previousFringeScale;

    bool hovered = false;
    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_None) &&
        !gui::mainWindow.lockWaterfallControls)
    {
        ImVec2 mousePos = ImGui::GetMousePos();
        bool leftClick = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
        bool rightClick = ImGui::IsMouseClicked(ImGuiMouseButton_Right);
        // Precision touchpads report fractional wheel deltas; accumulate and
        // step digits on whole notches instead of truncating them away.
        wheelAccum += io.MouseWheel;
        int mw = (int)wheelAccum;
        wheelAccum -= (float)mw;
        bool onDigit = false;

        for (int i = firstDigit; i < 12; i++) {
            onDigit = false;
            if (isInArea(mousePos, digitTopMins[i], digitTopMaxs[i])) {
                window->DrawList->AddRectFilled(digitTopMins[i], digitTopMaxs[i], palette.hoverIncrease);
                if (leftClick) {
                    pressDigit = i;
                    pressDir = 1;
                    longPressDone = false;
                }
                onDigit = true;
            }
            if (isInArea(mousePos, digitBottomMins[i], digitBottomMaxs[i])) {
                window->DrawList->AddRectFilled(digitBottomMins[i], digitBottomMaxs[i], palette.hoverDecrease);
                if (leftClick) {
                    pressDigit = i;
                    pressDir = -1;
                    longPressDone = false;
                }
                onDigit = true;
            }
            if (onDigit) {
                hovered = true;
                if (rightClick || ImGui::IsKeyPressed(ImGuiKey_Delete) || PopupDialog::confirmKeyPressed()) {
                    for (int j = i; j < 12; j++) {
                        digits[j] = 0;
                    }

                    frequencyChanged = true;
                }
                if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) {
                    incrementDigit(i);
                }
                if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) {
                    decrementDigit(i);
                }
                if ((ImGui::IsKeyPressed(ImGuiKey_LeftArrow) || ImGui::IsKeyPressed(ImGuiKey_Backspace)) && i > firstDigit) {
                    moveCursorToDigit(i - 1);
                }
                if (ImGui::IsKeyPressed(ImGuiKey_RightArrow) && i < 11) {
                    moveCursorToDigit(i + 1);
                }

                auto chars = io.InputQueueCharacters;

                // For each keyboard characters, type it
                for (int j = 0; j < chars.Size; j++) {
                    if (chars[j] >= '0' && chars[j] <= '9') {
                        if ((i + j) > 11) { break; }
                        digits[i + j] = chars[j] - '0';
                        if ((i + j) < 11) { moveCursorToDigit(i + j + 1); }
                        frequencyChanged = true;
                    }
                }

                if (mw != 0) {
                    int count = abs(mw);
                    for (int j = 0; j < count; j++) {
                        mw > 0 ? incrementDigit(i) : decrementDigit(i);
                    }
                }
            }
        }

        // A press armed on a digit half steps it on a quick release; held
        // motionless past the threshold it opens the F-INP keypad instead.
        // Stepping waits for the release so the two can't both fire.
        if (pressDigit >= 0) {
            if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                float slop = 10.0f * style::uiScale;
                float dx = mousePos.x - io.MouseClickedPos[ImGuiMouseButton_Left].x;
                float dy = mousePos.y - io.MouseClickedPos[ImGuiMouseButton_Left].y;
                if ((dx * dx) + (dy * dy) > (slop * slop)) {
                    pressDigit = -1; // moved away: neither a tap nor a long press
                }
                else if (!longPressDone && io.MouseDownDuration[ImGuiMouseButton_Left] >= 0.5f) {
                    longPressDone = true;
                    keypadRequestOpen = true;
#ifdef __ANDROID__
                    backend::hapticTick();
#endif
                }
            }
            else if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
                if (!longPressDone) {
                    if (pressDir > 0 && isInArea(mousePos, digitTopMins[pressDigit], digitTopMaxs[pressDigit])) {
                        incrementDigit(pressDigit);
                    }
                    else if (pressDir < 0 && isInArea(mousePos, digitBottomMins[pressDigit], digitBottomMaxs[pressDigit])) {
                        decrementDigit(pressDigit);
                    }
                }
                pressDigit = -1;
            }
            else {
                pressDigit = -1; // press was lost without a release event
            }
        }

        if (isInArea(mousePos, digitTopMins[firstDigit], digitBottomMaxs[11])) {
            bool shortcutKey = io.ConfigMacOSXBehaviors ? (io.KeyMods == ImGuiKeyModFlags_Super) : (io.KeyMods == ImGuiKeyModFlags_Ctrl);
            bool ctrlOnly = (io.KeyMods == ImGuiKeyModFlags_Ctrl);
            bool shiftOnly = (io.KeyMods == ImGuiKeyModFlags_Shift);
            bool copy  = ((shortcutKey && ImGui::IsKeyPressed(ImGuiKey_C)) || (ctrlOnly  && ImGui::IsKeyPressed(ImGuiKey_Insert)));
            bool paste = ((shortcutKey && ImGui::IsKeyPressed(ImGuiKey_V)) || (shiftOnly && ImGui::IsKeyPressed(ImGuiKey_Insert)));
            if (copy) {
                // Convert the freqency to a string
                std::string freqStr = hrfreq::toString(frequency);

                // Write it to the clipboard
                ImGui::SetClipboardText(freqStr.c_str());
            }
            if (paste) {
                // Attempt to parse the clipboard as a number
                const char* clip = ImGui::GetClipboardText();

                // If the clipboard is not empty, attempt to parse it
                if (clip) {
                    double newFreq;
                    if (hrfreq::fromString(clip, newFreq)) {
                        setFrequency(abs(newFreq));
                        frequencyChanged = true;
                    }
                }
            }
        }
    }
    // Assigned outside the hover-gated block: leaving the window while over a
    // digit used to leave digitHovered stuck true, blocking the arrow-key
    // tuning in main_window. Partial wheel notches are also dropped once the
    // cursor is off the digits so they can't discharge into a step later.
    digitHovered = hovered;
    if (!hovered) { wheelAccum = 0.0f; }

    uint64_t freq = 0;
    for (int i = firstDigit; i < 12; i++) {
        freq = (freq * 10) + (uint64_t)digits[i];
    }
    frequency = std::min(freq, kMaximumFrequencyHz);

    ImGui::PopFont();

    ImGui::SetCursorPosX(digitBottomMaxs[11].x + (float)style::scale(17.0f));

    drawKeypad();
}

// Format a frequency in Hz with '.' group separators, matching the widget.
static std::string groupHz(uint64_t hz) {
    std::string s = std::to_string(hz);
    for (int pos = (int)s.size() - 3; pos > 0; pos -= 3) {
        s.insert(pos, ".");
    }
    return s;
}

static int digitCount(uint64_t value) {
    int count = 1;
    while (value >= 10) {
        value /= 10;
        count++;
    }
    return count;
}

// Keypad input is expressed in MHz; four integer digits cover the full
// ten-digit readout range (up to 9,999.999999 MHz).
static int keypadIntegerDigitLimit() {
    return digitCount(kMaximumFrequencyHz / 1000000);
}

static uint64_t clampKeypadHz(double hz) {
    if (!std::isfinite(hz) || hz < 0.0) { hz = 0.0; }
    hz = std::min(hz, (double)kMaximumFrequencyHz);
    return (uint64_t)hz;
}

void FrequencySelect::keypadKey(char key) {
    if (key >= '0' && key <= '9') {
        size_t dot = entry.find('.');
        if (dot == std::string::npos) {
            if (entry == "0") { entry.clear(); }
            if ((int)entry.size() < keypadIntegerDigitLimit()) { entry += key; }
        }
        else if (entry.size() - dot - 1 < 6) { // down to 1 Hz
            entry += key;
        }
    }
    else if (key == '.') {
        if (entry.empty()) {
            // IC-705 shorthand: [.] first re-enters the current MHz digits, so
            // retuning within the band is just [.] plus the kHz digits.
            uint64_t currentHz = clampKeypadHz((double)frequency);
            entry = std::to_string(currentHz / 1000000) + '.';
        }
        else if (entry.find('.') == std::string::npos) {
            entry += '.';
        }
    }
}

void FrequencySelect::commitEntry() {
    if (entry.empty()) { return; }
    // The entry is a decimal number in MHz; digits left blank below the last
    // entered one become zeros, same as the IC-705's [ENT].
    uint64_t hz = clampKeypadHz(round(atof(entry.c_str()) * 1e6));
    setFrequency((int64_t)hz);
    frequencyChanged = true;
}

// Coarse filter bucket for the band picker's category row.
static const char* bandCategory(const std::string& type) {
    return frequency_band_utils::categoryForType(type);
}

static int radioModeFromString(const std::string& mode) {
    // Index order matches the RADIO_IFACE_MODE_* enum.
    static const char* names[] = { "NFM", "WFM", "AM", "DSB", "USB", "CW", "LSB", "RAW", "CWR" };
    for (int i = 0; i < 9; i++) {
        if (mode == names[i]) { return i; }
    }
    return -1;
}

// Band-type/frequency mode convention applied when a band carries no def_mode.
// Keep in sync with heuristic_mode() in scripts/enrich_bandplans.py.
static int heuristicRadioMode(const bandplan::Band_t& b) {
    if (b.type == "amateur" || b.type == "amateur1") {
        if (b.end <= 600000.0) { return RADIO_IFACE_MODE_CW; }                            // 2200 m / 630 m
        if (b.start >= 5200000.0 && b.start <= 5500000.0) { return RADIO_IFACE_MODE_USB; } // 60 m channels
        if (b.start < 10000000.0) { return RADIO_IFACE_MODE_LSB; }
        if (b.start < 100000000.0) { return RADIO_IFACE_MODE_USB; }                       // 30 m .. 6 m/4 m
        return RADIO_IFACE_MODE_NFM;                                                      // 2 m and up: repeaters
    }
    if (b.type == "broadcast") {
        return (b.start >= 30000000.0) ? RADIO_IFACE_MODE_WFM : RADIO_IFACE_MODE_AM;
    }
    if (b.type == "aviation" || b.type == "aircraft") {
        return (b.start < 30000000.0) ? RADIO_IFACE_MODE_USB : RADIO_IFACE_MODE_AM;
    }
    if (b.type == "marine" || b.type == "marine1") {
        return (b.start < 30000000.0) ? RADIO_IFACE_MODE_USB : RADIO_IFACE_MODE_NFM;
    }
    return -1; // no mode change for other band types
}

// "40m Ham Band" -> "40m"; empty when the name has no wavelength token.
static std::string wavelengthToken(const std::string& name) {
    size_t n = name.size();
    for (size_t i = 0; i < n; i++) {
        if (!isdigit((unsigned char)name[i])) { continue; }
        if (i > 0 && isalnum((unsigned char)name[i - 1])) { continue; }
        size_t j = i;
        while (j < n && (isdigit((unsigned char)name[j]) || name[j] == '.')) { j++; }
        size_t k = j;
        while (k < n && isalpha((unsigned char)name[k])) { k++; }
        std::string unit = name.substr(j, k - j);
        if (unit == "m" || unit == "cm" || unit == "mm") {
            return name.substr(i, k - i);
        }
        i = k;
    }
    return "";
}

// Compact MHz main label for a band key: "1.8", "10.1", "144".
static std::string mhzLabel(double hz) {
    double mhz = hz / 1e6;
    char buf[16];
    if (mhz >= 20.0) { snprintf(buf, sizeof(buf), "%.0f", mhz); }
    else if (mhz >= 1.0) { snprintf(buf, sizeof(buf), "%.1f", mhz); }
    else { snprintf(buf, sizeof(buf), "%.2f", mhz); }
    if (strchr(buf, '.')) {
        char* end = buf + strlen(buf) - 1;
        while (*end == '0') { *end-- = 0; }
        if (*end == '.') { *end = 0; }
    }
    return buf;
}

// Centered AddText that shrinks the font size to fit maxWidth. bigFont only
// covers '.'-'9', so callers pass baseFont for any label containing letters.
static void centeredLabel(ImDrawList* dl, ImFont* font, float size, ImVec2 center, float maxWidth, ImU32 col, const char* text) {
    ImVec2 ts = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text);
    if (ts.x > maxWidth && ts.x > 0.0f) {
        size *= maxWidth / ts.x;
        ts = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text);
    }
    dl->AddText(font, size, ImVec2(center.x - ts.x / 2.0f, center.y - ts.y / 2.0f), col, text);
}

// Segmented-control button: the selected segment is drawn pressed.
static bool segButton(const char* label, bool selected, ImVec2 size) {
    if (selected) { ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive)); }
    bool clicked = ImGui::Button(label, size);
    if (selected) { ImGui::PopStyleColor(); }
    return clicked;
}

void FrequencySelect::drawKeypad() {
    if (keypadRequestOpen) {
        keypadRequestOpen = false;
        entry.clear();
        // Last-used page/category, and the selected band plan (independent of
        // the bandPlanEnabled display toggle).
        core::configManager.acquire();
        auto& conf = core::configManager.conf;
        page = (conf.value("freqEntryPage", "keypad") == "band") ? 0 : 1;
        category = conf.value("freqEntryCategory", "Ham");
        planName = conf.value("bandPlan", "Geral");
        core::configManager.release();
        ImGui::OpenPopup("F-INP##sdrpp_freq_keypad");
    }

    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal("F-INP##sdrpp_freq_keypad", NULL, ImGuiWindowFlags_AlwaysAutoResize)) { return; }

    // Page toggle, sized to the keypad grid width so the popup width matches
    // on both pages.
    ImVec2 tsp = ImGui::GetStyle().ItemSpacing;
    float totalWidth = 3.0f * style::dp(56.0f) + 3.0f * tsp.x + style::dp(84.0f);
    float halfWidth = (totalWidth - tsp.x) / 2.0f;
    ImVec2 toggleSz(halfWidth, style::dp(34.0f));
    int newPage = page;
    if (segButton("BAND##sdrpp_finp_page", page == 0, toggleSz)) { newPage = 0; }
    ImGui::SameLine();
    if (segButton("F-INP##sdrpp_finp_page", page == 1, toggleSz)) { newPage = 1; }
    if (newPage != page) {
        page = newPage;
        core::configManager.acquire();
        core::configManager.conf["freqEntryPage"] = (page == 0) ? "band" : "keypad";
        core::configManager.release(true);
    }
    ImGui::Spacing();

    bool close = false;
    if (page == 0) { drawBandPage(close, totalWidth); }
    else { drawKeypadPage(close); }

    if (PopupDialog::cancelKeyPressed()) { close = true; }
    if (close) { ImGui::CloseCurrentPopup(); }
    ImGui::EndPopup();
}

void FrequencySelect::drawKeypadPage(bool& close) {
    ImGuiIO& kio = ImGui::GetIO();
    ImVec2 keySz(style::dp(56.0f), style::dp(42.0f));
    double rawHz = 0.0;
    uint64_t targetHz = 0;
    if (!entry.empty()) {
        rawHz = round(atof(entry.c_str()) * 1e6);
        targetHz = clampKeypadHz(rawHz);
    }

    // Entered value in MHz; before any key, the current frequency dimmed.
    ImGui::PushFont(style::bigFont);
    if (entry.empty()) {
        char cur[32];
        snprintf(cur, sizeof(cur), "%.6f", (double)frequency / 1e6);
        char* end = cur + strlen(cur) - 1;
        while (*end == '0') { *end-- = 0; }
        if (*end == '.') { *end = 0; }
        ImGui::TextDisabled("%s", cur);
    }
    else {
        ImGui::TextUnformatted(entry.c_str());
    }
    ImGui::PopFont();

    if (entry.empty()) {
        ImGui::TextDisabled("Enter frequency in MHz");
    }
    else {
        ImGui::Text("= %s Hz", groupHz(targetHz).c_str());
    }
    ImGui::Spacing();

    // 4x4 grid, placed explicitly since the double-height ENT would otherwise
    // stretch its row: digit block with the backspace at its bottom-right
    // (Android PIN-pad convention), function column CE / Cancel / tall ENT.
    ImVec2 sp = ImGui::GetStyle().ItemSpacing;
    float fnW = style::dp(84.0f);
    ImVec2 origin = ImGui::GetCursorPos();
    auto cellPos = [&](int r, int c) {
        return ImVec2(origin.x + c * (keySz.x + sp.x), origin.y + r * (keySz.y + sp.y));
    };

    const char* dig[4][3] = {
        { "7", "8", "9" },
        { "4", "5", "6" },
        { "1", "2", "3" },
        { ".", "0", NULL } // NULL = backspace, drawn below
    };
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 3; c++) {
            if (!dig[r][c]) { continue; }
            ImGui::SetCursorPos(cellPos(r, c));
            if (ImGui::Button(dig[r][c], keySz)) { keypadKey(dig[r][c][0]); }
        }
    }

    // Backspace key: undoes the last keypress. Roboto-Medium ships no arrow or
    // erase glyph, so the icon is drawn by hand; GetColorU32 picks up the
    // disabled-state alpha automatically.
    ImGui::SetCursorPos(cellPos(3, 2));
    ImGui::BeginDisabled(entry.empty());
    bool bksp = ImGui::Button("##sdrpp_finp_bksp", keySz);
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec2 bmin = ImGui::GetItemRectMin();
        ImVec2 bmax = ImGui::GetItemRectMax();
        ImVec2 ctr((bmin.x + bmax.x) / 2.0f, (bmin.y + bmax.y) / 2.0f);
        float iw = style::dp(11.0f);    // icon half-width
        float ih = style::dp(7.0f);     // icon half-height
        float notch = style::dp(7.0f);  // depth of the pointed tip
        float th = style::dp(1.5f);
        ImU32 col = ImGui::GetColorU32(ImGuiCol_Text);
        ImVec2 pts[5] = {
            ImVec2(ctr.x - iw, ctr.y),
            ImVec2(ctr.x - iw + notch, ctr.y - ih),
            ImVec2(ctr.x + iw, ctr.y - ih),
            ImVec2(ctr.x + iw, ctr.y + ih),
            ImVec2(ctr.x - iw + notch, ctr.y + ih)
        };
        dl->AddPolyline(pts, 5, col, ImDrawFlags_Closed, th);
        float bx = ctr.x + notch / 2.0f; // center of the icon body
        float xr = style::dp(3.0f);
        dl->AddLine(ImVec2(bx - xr, ctr.y - xr), ImVec2(bx + xr, ctr.y + xr), col, th);
        dl->AddLine(ImVec2(bx - xr, ctr.y + xr), ImVec2(bx + xr, ctr.y - xr), col, th);
    }
    ImGui::EndDisabled();
    if (bksp) { entry.pop_back(); }

    ImGui::SetCursorPos(cellPos(0, 3));
    if (ImGui::Button("CE", ImVec2(fnW, keySz.y))) { entry.clear(); }
    ImGui::SetCursorPos(cellPos(1, 3));
    if (ImGui::Button("Cancel##sdrpp_finp", ImVec2(fnW, keySz.y))) { close = true; }
    ImGui::SetCursorPos(cellPos(2, 3));
    if (ImGui::Button("ENT##sdrpp_finp", ImVec2(fnW, 2.0f * keySz.y + sp.y))) {
        commitEntry();
        close = true;
    }

    // Hardware keyboard: digits, '.', Backspace, Enter (Escape is handled
    // page-independently in drawKeypad).
    for (int j = 0; j < kio.InputQueueCharacters.Size; j++) {
        char c = (char)kio.InputQueueCharacters[j];
        if ((c >= '0' && c <= '9') || c == '.') { keypadKey(c); }
        else if (c == ',') { keypadKey('.'); }
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Backspace) && !entry.empty()) { entry.pop_back(); }
    if (PopupDialog::confirmKeyPressed()) {
        commitEntry();
        close = true;
    }
}

void FrequencySelect::drawBandPage(bool& close, float totalWidth) {
    ImVec2 sp = ImGui::GetStyle().ItemSpacing;
    ImVec2 cancelSz(totalWidth, style::dp(42.0f));

    // Resolve the selected plan deterministically. "Geral" is the Brazilian
    // default; the first loaded plan is only a fallback for custom installs.
    auto it = bandplan::bandplans.find(planName);
    if (it == bandplan::bandplans.end()) { it = bandplan::bandplans.find("Geral"); }
    if (it == bandplan::bandplans.end() && !bandplan::bandplans.empty()) { it = bandplan::bandplans.begin(); }
    if (it == bandplan::bandplans.end()) {
        ImGui::TextDisabled("No band plan loaded");
        if (ImGui::Button("Cancel##sdrpp_band_cancel", cancelSz)) { close = true; }
        return;
    }
    const bandplan::BandPlan_t& plan = it->second;

    // Keep the whole plan visible. Source limits affect whether a band key can
    // be selected, not whether its category or band is listed.
    json bandMemory = json::object();
    core::configManager.acquire();
    if (core::configManager.conf.contains("bandMemory")
        && core::configManager.conf["bandMemory"].is_object()) {
        bandMemory = core::configManager.conf["bandMemory"];
    }
    core::configManager.release();

    struct BandEntry {
        const bandplan::Band_t* band;
        const char* cat;
        bool tunable;
    };
    std::vector<BandEntry> avail;
    avail.reserve(plan.bands.size());
    for (const auto& b : plan.bands) {
        bool hasRememberedFrequency = false;
        double rememberedFrequency = 0.0;
        auto saved = bandMemory.find(b.name);
        if (saved != bandMemory.end() && saved->is_object()) {
            auto savedFrequency = saved->find("freq");
            if (savedFrequency != saved->end() && savedFrequency->is_number()) {
                hasRememberedFrequency = true;
                rememberedFrequency = savedFrequency->get<double>();
            }
        }

        const double targetFrequency = frequency_band_utils::selectionFrequency(
            b.start, b.end, b.defFreq,
            hasRememberedFrequency, rememberedFrequency,
            limitFreq, minFreq, maxFreq);
        const bool tunable = frequency_band_utils::isWithinTuningRange(
            targetFrequency, limitFreq, minFreq, maxFreq);
        avail.push_back({ &b, bandCategory(b.type), tunable });
    }

    // Categories are derived from the complete plan, never from the current
    // hardware window. This keeps HAM/PX discoverable while using converters.
    static const char* buckets[] = { "Ham", "PX", "Bcast", "Air", "Marine", "Util" };
    bool present[6] = {};
    for (const auto& e : avail) {
        for (int i = 0; i < 6; i++) {
            if (!strcmp(e.cat, buckets[i])) { present[i] = true; break; }
        }
    }

    std::string effective = "All";
    for (int i = 0; i < 6; i++) {
        if (present[i] && category == buckets[i]) { effective = category; }
    }

    // Six categories plus All are laid out as four compact columns. This
    // avoids squeezing the labels or pushing the last buttons outside F-INP.
    std::vector<const char*> categoryButtons;
    for (int i = 0; i < 6; i++) {
        if (present[i]) { categoryButtons.push_back(buckets[i]); }
    }
    categoryButtons.push_back("All");

    const float categoryButtonWidth = (totalWidth - 3.0f * sp.x) / 4.0f;
    const ImVec2 categoryButtonSize(categoryButtonWidth, style::dp(30.0f));
    std::string newCategory;
    for (int i = 0; i < (int)categoryButtons.size(); i++) {
        if ((i % 4) != 0) { ImGui::SameLine(); }
        else if (i > 0) { ImGui::Spacing(); }

        const char* label = categoryButtons[i];
        if (segButton(label, effective == label, categoryButtonSize)) {
            newCategory = label;
        }
    }

    if (!newCategory.empty() && newCategory != category) {
        category = newCategory;
        effective = newCategory;
        core::configManager.acquire();
        core::configManager.conf["freqEntryCategory"] = category;
        core::configManager.release(true);
    }
    ImGui::Spacing();

    std::vector<const BandEntry*> shown;
    for (const auto& e : avail) {
        if (effective == "All" || effective == e.cat) { shown.push_back(&e); }
    }

    if (shown.empty()) {
        ImGui::TextDisabled("No bands in this category");
    }
    else {
        // Four-column grid, capped at ~4.5 rows; longer plans scroll inside
        // the child without changing the overall F-INP dialog dimensions.
        float keyW = (totalWidth - 3.0f * sp.x) / 4.0f;
        float keyH = style::dp(52.0f);
        int rows = ((int)shown.size() + 3) / 4;
        bool scrolls = rows > 4;
        float gridH = scrolls ? 4.5f * (keyH + sp.y) : rows * (keyH + sp.y) - sp.y;
        float childW = totalWidth + (scrolls ? ImGui::GetStyle().ScrollbarSize : 0.0f);
        ImGui::BeginChild("##sdrpp_band_grid", ImVec2(childW, gridH), false);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        char id[32];
        for (int i = 0; i < (int)shown.size(); i++) {
            const BandEntry& item = *shown[i];
            const bandplan::Band_t& b = *item.band;
            ImGui::SetCursorPos(ImVec2((i % 4) * (keyW + sp.x), (i / 4) * (keyH + sp.y)));
            snprintf(id, sizeof(id), "##sdrpp_band_%d", i);

            // Disabled bands remain visible but cannot trigger a retune. The
            // label and tooltip explain why without modifying source limits.
            ImGui::BeginDisabled(!item.tunable);
            const bool clicked = ImGui::Button(id, ImVec2(keyW, keyH));
            ImVec2 bmin = ImGui::GetItemRectMin();
            ImVec2 bmax = ImGui::GetItemRectMax();
            float cx = (bmin.x + bmax.x) / 2.0f;
            float maxW = keyW - style::dp(8.0f);
            std::string main = mhzLabel(b.start);
            std::string sub;
            if (!item.tunable) {
                sub = "OUT OF RANGE";
            }
            else {
                sub = wavelengthToken(b.name);
                if (sub.empty() && strcmp(bandCategory(b.type), "Ham")) { sub = b.name; }
            }

            ImU32 mainCol = ImGui::GetColorU32(ImGuiCol_Text);
            ImU32 subCol = ImGui::GetColorU32(ImGuiCol_Text, 0.75f);
            dl->PushClipRect(bmin, bmax, true);
            if (sub.empty()) {
                centeredLabel(dl, style::bigFont, style::dp(22.0f),
                              ImVec2(cx, (bmin.y + bmax.y) / 2.0f),
                              maxW, mainCol, main.c_str());
            }
            else {
                centeredLabel(dl, style::bigFont, style::dp(22.0f),
                              ImVec2(cx, bmin.y + keyH * 0.36f),
                              maxW, mainCol, main.c_str());
                centeredLabel(dl, style::baseFont, style::dp(12.0f),
                              ImVec2(cx, bmin.y + keyH * 0.76f),
                              maxW, subCol, sub.c_str());
            }
            dl->PopClipRect();

            if (!item.tunable && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                ImGui::SetTooltip("Unavailable with the current source.\nDial range: %.3f - %.3f MHz",
                                  (double)minFreq / 1e6, (double)maxFreq / 1e6);
            }
            ImGui::EndDisabled();

            if (clicked) {
                selectBand(b, plan);
                close = true;
            }
        }
        ImGui::EndChild();
    }

    if (ImGui::Button("Cancel##sdrpp_band_cancel", cancelSz)) { close = true; }
}

void FrequencySelect::selectBand(const bandplan::Band_t& band, const bandplan::BandPlan_t& plan) {
    std::string vfoName = gui::waterfall.selectedVFO;
    bool isRadio = !vfoName.empty() && core::modComManager.interfaceExists(vfoName)
                && core::modComManager.getModuleName(vfoName) == "radio";
    int curMode = -1;
    if (isRadio) {
        core::modComManager.callInterface(vfoName, RADIO_IFACE_CMD_GET_MODE, NULL, &curMode);
    }

    double targetFreq = 0.0;
    double rememberedFrequency = 0.0;
    bool hasRememberedFrequency = false;
    bool rememberedFrequencyUsable = false;
    int targetMode = -1;

    core::configManager.acquire();
    auto& mem = core::configManager.conf["bandMemory"];
    // Save the frequency/mode of the band being left so returning restores it.
    for (const auto& b : plan.bands) {
        if ((double)frequency >= b.start && (double)frequency <= b.end) {
            mem[b.name] = { { "freq", (double)frequency }, { "mode", curMode } };
            break;
        }
    }

    // Memory is keyed by band name; revalidate both band membership and the
    // active source range before restoring it.
    auto mit = mem.find(band.name);
    if (mit != mem.end() && mit->is_object()) {
        auto savedFrequency = mit->find("freq");
        if (savedFrequency != mit->end() && savedFrequency->is_number()) {
            hasRememberedFrequency = true;
            rememberedFrequency = savedFrequency->get<double>();
            rememberedFrequencyUsable =
                rememberedFrequency >= band.start && rememberedFrequency <= band.end
                && frequency_band_utils::isWithinTuningRange(
                    rememberedFrequency, limitFreq, minFreq, maxFreq);
        }
        if (rememberedFrequencyUsable) {
            auto savedMode = mit->find("mode");
            if (savedMode != mit->end() && savedMode->is_number_integer()) {
                int mode = savedMode->get<int>();
                if (mode >= RADIO_IFACE_MODE_NFM && mode <= RADIO_IFACE_MODE_CWR) {
                    targetMode = mode;
                }
            }
        }
    }

    targetFreq = frequency_band_utils::selectionFrequency(
        band.start, band.end, band.defFreq,
        hasRememberedFrequency, rememberedFrequency,
        limitFreq, minFreq, maxFreq);
    core::configManager.release(true);

    // Last-line guard: even if the source range changes between drawing and
    // activation, never send an out-of-range frequency to the tuner.
    if (!frequency_band_utils::isWithinTuningRange(
            targetFreq, limitFreq, minFreq, maxFreq)) {
        return;
    }

    if (targetMode < 0) {
        targetMode = radioModeFromString(band.defMode);
        if (targetMode < 0) { targetMode = heuristicRadioMode(band); }
    }

    setFrequency((int64_t)round(targetFreq));
    frequencyChanged = true;
    if (isRadio && targetMode >= 0) {
        core::modComManager.callInterface(vfoName, RADIO_IFACE_CMD_SET_MODE, &targetMode, NULL);
    }
    // Channelized bands set the VFO snap after the mode change, which would
    // otherwise reset the snap to the mode default.
    if (band.chan > 0.0 && !vfoName.empty()) {
        auto vit = gui::waterfall.vfos.find(vfoName);
        if (vit != gui::waterfall.vfos.end() && vit->second) { vit->second->setSnapInterval(band.chan); }
    }
#ifdef __ANDROID__
    backend::hapticTick();
#endif
}

void FrequencySelect::setFrequency(int64_t freq) {
    freq = std::clamp<int64_t>(freq, 0, (int64_t)kMaximumFrequencyHz);
    int i = 11;
    for (uint64_t f = freq; i >= 0; i--) {
        digits[i] = f % 10;
        f -= digits[i];
        f /= 10;
    }
    frequency = freq;
}
