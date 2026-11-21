#include "StdInclude.hpp"
#include "Background.hpp"

#include "Mod.hpp"
#include "imgui_internal.h"
#include "UI/Layout.hpp"
#include "UI/Theme.hpp"

namespace IWXMVM::UI
{
    void Background::Initialize()
    {
        SetPosition(0, 0);
        SetSize(ImGui::GetIO().DisplaySize);
    }

    void Background::Render()
    {
        ImGui::SetNextWindowPos(GetPosition());
        ImGui::SetNextWindowSize(GetSize());

        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
        ImGui::Begin("Background", NULL,
                     ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoInputs |
                         ImGuiWindowFlags_NoBringToFrontOnFocus);

        ImGuiWindow* window = ImGui::GetCurrentWindow();
        window->DrawList->PushClipRectFullScreen();
        window->DrawList->AddRectFilled(ImVec2(0, 0), GetSize(), ImGui::GetColorU32(ImVec4(0, 0, 0, 1)), 0,
                                        ImDrawCornerFlags_None);

        // the side panel: its area and the icon rail in the background's colour, and the card the tabs show on,
        // raised a little with a soft shadow under it
        const auto area = Layout::GetPanelArea();
        const auto rail = Layout::GetRail();
        const auto card = Layout::GetPanel();
        if (area.GetWidth() > 0 && area.GetHeight() > 0)
        {
            const auto& palette = Theme::Current();
            auto* draw = window->DrawList;
            draw->AddRectFilled(area.Min, ImVec2(rail.Max.x, area.Max.y), Theme::U32(palette.bg));
            const auto rounding = ImGui::GetStyle().WindowRounding;
            const auto fontSize = ImGui::GetFontSize();
            for (int i = 3; i >= 1; --i)
            {
                const auto spread = fontSize * 0.12f * static_cast<float>(i);
                draw->AddRectFilled(ImVec2(card.Min.x - spread, card.Min.y - spread * 0.5f),
                                    ImVec2(card.Max.x + spread, card.Max.y + spread * 1.5f),
                                    Theme::U32({0x000000}, 0.07f), rounding + spread);
            }
            draw->AddRectFilled(card.Min, card.Max, Theme::U32(palette.surface), rounding);
            draw->AddRect(card.Min, card.Max, Theme::U32(Palettes::Mix(palette.surface, palette.text, 0.06f)),
                          rounding);
        }

        ImGui::End();
        ImGui::PopStyleColor();
    }

    void Background::Release()
    {
    }
}  // namespace IWXMVM::UI