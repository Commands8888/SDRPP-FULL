#pragma once

#include <imgui/imgui.h>

namespace receiver_status_panel {
    // Draws the optional-space receiver instruments without creating ImGui
    // windows or changing the layout/cursor state of the existing toolbar.
    void draw(ImDrawList* drawList, const ImVec2& position, float levelDbfs, float deltaTime);
}
