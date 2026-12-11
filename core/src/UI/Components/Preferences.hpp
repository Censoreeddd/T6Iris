#pragma once
#include "UI/UIComponent.hpp"

namespace IWXMVM::UI
{
    class Preferences : public UIComponent
    {
       public:
        void Render() final;
        void Release() final;

        void ToggleVisibility() { visible = !visible; }
        // opens the window at a page (the tabs' order: Look, Animation, Picture, People, General)
        void ShowPage(int page);

       private:
        void Initialize() final;

        bool visible = false;
    };
}  // namespace IWXMVM::UI