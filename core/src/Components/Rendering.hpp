#pragma once
#include "Components/CaptureManager.hpp"

namespace IWXMVM::Components::Rendering
{
    Types::RenderingFlags GetRenderingFlags();

    void SetVisibleElements(VisibleElements elements, std::optional<bool> gun = std::nullopt);
    // whether the frames drawn now are a Wireframe pass's (set with a pass, SetVisiblePass). Any thread.
    bool IsWireframe();
    // a Wireframe pass's lines recoloured after the game drew them (white on black): their colour and what is
    // behind them; none while no such pass is drawn, or its lines are in the surfaces' own colours. Any thread.
    struct WireColors
    {
        glm::vec3 line;
        glm::vec3 background;
    };
    std::optional<WireColors> GetWireColors();
    // a pass's: what it draws, and what of the people stays over a Green screen's green
    void SetVisiblePass(const PassData& pass);
    enum GreenScreenKeeps : std::uint32_t
    {
        GreenScreen_Players = 1,
        GreenScreen_Actors = 2,
        GreenScreen_Props = 4,
        GreenScreen_Guns = 8,
        GreenScreen_World = 16,
        GreenScreen_Effects = 32,
    };
    std::uint32_t GetGreenScreenKeeps();
    // the colour of a Green screen's screen, of the pass set last. Any thread.
    glm::vec3 GetKeyColor();
    // only what the game reads when it builds a frame (the first person gun), see CaptureManager::OnFrameHandedOver
    void SetVisibleElementsOfScene(const PassData& pass);
    void ResetVisibleElements();

    void Initialize();
}  // namespace IWXMVM::Components::Rendering