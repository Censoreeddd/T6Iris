#pragma once
#include "UI/UIComponent.hpp"

namespace IWXMVM::UI
{
    class Background : public UIComponent
    {
       public:
        void Render() final;
        void Release() final;

        // the first of this frame's vertices that are the side panel's (its card, rail and shadow), which F1's
        // animation slides in with the panel; those before it are the backdrop, which fades
        static inline int panelFrom = -1;

       private:
        void Initialize() final;
    };
}  // namespace IWXMVM::UI