#include "CBackground.h"

#include <imgui.h>
#include <algorithm>

#include "Plugin.h"
#include "CTextureManager.h"

void CBackground::draw() {
    auto tex = Plugin::getInstance().getTexs();

    CTexture* bg = tex->getTexture("background");
    if (bg == nullptr || bg->getTexture() == nullptr || bg->getWidth() <= 0 ||
        bg->getHeight() <= 0)
        return;

    const ImVec2 windowSize = ImGui::GetWindowSize();
    if (windowSize.x <= 0.0f || windowSize.y <= 0.0f)
        return;

    // Draw with the window's draw list instead of ImGui::Image():
    // ImGui::Image() is a real item that reserves layout space and pushes every
    // following widget down, which is what produced the offset "box" artifact.
    // A draw-list call has no layout impact and is clipped to the window rect.
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    if (drawList == nullptr)
        return;

    const ImVec2 origin = ImGui::GetWindowPos();

    const float imgW = static_cast<float>(bg->getWidth());
    const float imgH = static_cast<float>(bg->getHeight());

    // Cover-fit: the image must always fully cover the window. Scaling by
    // "max" instead of per-axis means no uncovered strip can show through, so
    // no visible rectangular edge appears regardless of zoom or aspect ratio.
    const float coverScale =
        std::max(windowSize.x / imgW, windowSize.y / imgH);
    const float scale = coverScale * zoom;

    const float drawW = imgW * scale;
    const float drawH = imgH * scale;

    // Centre the image, then apply the user's offsets, then clamp so the image
    // edges can never move inside the window (which would expose a gap).
    float x = (windowSize.x - drawW) * 0.5f + center_x;
    float y = (windowSize.y - drawH) * 0.5f + center_y;

    if (drawW >= windowSize.x)
        x = std::clamp(x, windowSize.x - drawW, 0.0f);
    else
        x = (windowSize.x - drawW) * 0.5f;

    if (drawH >= windowSize.y)
        y = std::clamp(y, windowSize.y - drawH, 0.0f);
    else
        y = (windowSize.y - drawH) * 0.5f;

    const ImVec2 p0(origin.x + x, origin.y + y);
    const ImVec2 p1(p0.x + drawW, p0.y + drawH);

    ImTextureID textureID = reinterpret_cast<ImTextureID>(bg->getTexture());

    // AddImage() ignores ImGuiStyleVar_Alpha, so the transparency has to be
    // baked into the vertex colour: IM_COL32(255,255,255,a).
    const int alpha = static_cast<int>(
        std::clamp(transparency, 0.0f, 1.0f) * 255.0f + 0.5f);
    drawList->AddImage(textureID, p0, p1, ImVec2(0, 0), ImVec2(1, 1),
                       IM_COL32(255, 255, 255, alpha));
}
