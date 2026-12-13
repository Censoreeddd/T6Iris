#pragma once
#include "UI/UIComponent.hpp"

namespace IWXMVM::UI
{
    class CameraMenu : public UIComponent
    {
       public:
        void Initialize() final;
        void Render() final;
        void Release() final;

        // The sections of the Lens tab that are the camera's, with the depth of field (VisualsMenu::RenderLensTab): the
        // lens flare and the lens dirt. Nothing is drawn in a game that hasn't the feature. (The Lens section, a focal
        // length and how it bends the picture, is the Camera tab's)
        static void RenderLensFlareSection();
        static void RenderLensDirtSection();

       private:
        void RenderHotkeyOverlay();
    };
}  // namespace IWXMVM::UI