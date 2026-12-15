#pragma once
#include "UI/UIComponent.hpp"
#include "Addons/Addons.hpp"

namespace IWXMVM::UI
{
    // The Addons tab: the features that are downloaded when they are wanted (Ray Tracing is the first). Each has its card:
    // what it is, whether it is installed, on, or needs an update, the buttons for those, and, while it is on, its own
    // controls. Nothing is downloaded until a button is clicked, and the click is asked about once more.
    class AddonsMenu : public UIComponent
    {
       public:
        void Render() final;
        void Release() final;

       private:
        void Initialize() final;
        void DrawHeader(const Addons::Activity& activity, bool any);
        void DrawAddon(const Addons::View& view, const Addons::Activity& activity);
        void DrawQuestion(const Addons::Activity& activity);
        void DrawRemoval();
        void ChooseFile();
        void OpenFolder();

        // the addon whose removal is being asked about, and whether its popup has been opened
        std::string removing;
        bool removalOpened = false;
        bool removalSeen = false;
        // the question's popup has been opened, and has been seen open (a popup closed by Escape is an answer)
        bool questionOpened = false;
        bool questionSeen = false;
    };
}  // namespace IWXMVM::UI
