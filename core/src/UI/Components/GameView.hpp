#pragma once
#include "Renderer.hpp"
#include "UI/SceneList.hpp"
#include "UI/UIComponent.hpp"

namespace IWXMVM::UI
{
    class GameView : public UIComponent
    {
       public:
        void Render() final;
        void Release() final;

        ImVec2 GetViewportPosition()
        {
            return viewportPosition;
        }

        ImVec2 GetViewportSize()
        {
            return viewportSize;
        }

        // whether the mouse is over what is drawn over the picture (the gizmo's buttons at its top left, the mode
        // strip and the messages along its bottom), which takes its own clicks, so the view's picking and gizmo leave
        // them
        bool IsMouseOverOverlay() const;
        bool IsOverOverlay(ImVec2 point) const;

       private:
        void Initialize() final;
        void DrawTopBar();

        void LockMouse();

        void RegisterCommands();
        void DrawGizmoControls(bool viewHovered);
        // The row of buttons for the selected point of an actor's path (take it out, insert one, add after it), from at
        void DrawPathPointRow(bool viewHovered, ImVec2 at, bool gizmoShown, bool onPath);
        // What a built-in look puts in the gizmo row's place (UI/LookWidgets.hpp): a strip of buttons down the picture's
        // left edge with Add (the view's menu for where the camera looks), Fly and the gizmo's modes, and the chips
        // along the picture's foot, over its bar of shortcuts, with what is being recorded, the output and the time
        void DrawToolStrip(bool viewHovered);
        float DrawReadouts(float bottom);
        // whether the looks' strip is up, not the Classic row: a built-in look is in use, and its switch is on
        static bool UsesToolStrip();
        static bool UsesReadouts();
        // The scene list (UI/SceneList.hpp) beside the strip, while it is open: PlaceSceneList finds its card's place
        // for the room the picture leaves it and draws its pane with the picture, DrawSceneList draws its rows after
        // it, as a child window of the view's, and does what they ask. It needs the strip.
        static bool UsesSceneList();
        void PlaceSceneList(ImVec2 topLeft);
        void DrawSceneList();
        void UpdateSceneItems();
        void PutGizmoAwayOnClick();
        float DrawModeStrip(ImVec2 min, ImVec2 max, bool viewHovered);

        // a placeholder for the black frames the game shows while it switches render sizes for a capture
        void DrawRenderSizeSwitch();

        Renderer::GameViewTexture texture;
        ImVec2 textureSize = ImVec2(0, 0);

        ImVec2 viewportPosition = ImVec2(0, 0);
        ImVec2 viewportSize = ImVec2(0, 0);

        // flying while the right mouse button is held in the view, until it is let go
        bool flyingWhileHeld = false;

        // a right-click in the view, which opens the view's menu (UI::ViewMenu) if let go at once without moving, else
        // flies (see HandleRightClick)
        struct RightPress
        {
            double time = 0.0;
            ImVec2 position;
            float moved = 0.0f;  // pixels the mouse moved meanwhile
            std::optional<std::uint32_t> actor;
            glm::vec3 origin{}, direction{};
            bool menu = false;  // it can open the menu there
            bool held = false;  // it is a hold, not a click
            // the selected actor's path point or line under the mouse, whose menu it opens
            std::optional<std::size_t> point;
            std::optional<std::size_t> line;
        };
        std::optional<RightPress> rightPress;
        bool HandleRightClick(bool pressed);

        // where the gizmo's buttons, the strip and the messages were drawn last, as min and max
        std::vector<std::pair<ImVec2, ImVec2>> overlay;

        // the scene list's card this frame, as min and max (none while it is closed or has no room), how far its right
        // edge was from the picture's left as last drawn (for what is drawn beside it), and the actors it lists, kept
        // until the actors change
        std::optional<std::pair<ImVec2, ImVec2>> sceneList;
        float sceneListRight = 0.0f;
        std::vector<SceneList::Item> sceneItems;
        std::optional<std::uint32_t> sceneItemsGeneration;
    };
}  // namespace IWXMVM::UI