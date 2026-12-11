#pragma once
#include "StdInclude.hpp"
#include <limits>

#include "Graphics/Resource.hpp"
#include "Resources.hpp"
#include "Types/Keyframe.hpp"
#include "Types/Actor.hpp"
#include "Components/CaptureManager.hpp"
#include "Components/KeyframeLogic.hpp"
#include "Graphics/GizmoState.hpp"

namespace IWXMVM::GFX
{
    INCBIN_EXTERN(GIZMO_TRANSLATE_MODEL);
    INCBIN_EXTERN(GIZMO_ROTATE_MODEL);

    enum GizmoMode
    {
        TranslateLocal,
        TranslateGlobal,
        Rotate,
        Count
    };

    struct TranslationGizmoData
    {
        std::int32_t axisIndex{};
        glm::vec3 objectOffset{};
        // a ring held: where the mouse was around the gizmo's middle on the screen (degrees, NaN for none), how far it
        // has turned since it was grabbed, and how it was turned then
        float lastAngle = std::numeric_limits<float>::quiet_NaN();
        float turned = 0.0f;
        glm::vec3 startTurn{};
        glm::vec3 rotationStart{};
        std::optional<glm::vec3> rotationAxis;
        std::optional<glm::vec3> previousRadial;
        float rotationTravel = 0.0f;
        // what the refined look shows of a drag: where the gizmo's middle was when a handle was taken hold of, and
        // which way from it the ring was taken hold of
        glm::vec3 grabbedAt{};
        std::optional<glm::vec3> grabbedDirection;
    };

    class GraphicsManager
    {
       public:
        static GraphicsManager& Get()
        {
            static GraphicsManager instance;
            return instance;
        }

        GraphicsManager(GraphicsManager const&) = delete;
        void operator=(GraphicsManager const&) = delete;

        void Initialize();
        void Uninitialize();
        void Render();
        // A D3D11 game's view lines (Render draws a D3D9 game's into its frame): the campath's line and nodes, and the
        // orbit camera's axes, drawn by ImGui over the game view's picture, into its window's draw list. Nodes are
        // picked by a click as in Render; there's no gizmo, and no depth (they show through walls).
        void DrawOverlay(ImDrawList* drawList);
        void DrawShaderForPassIndex(int32_t passIndex);

        std::optional<int32_t> GetSelectedNodeId() const { return selectedNodeId; }
        bool WasObjectHoveredThisFrame() const { return objectHoveredThisFrame; }
        bool IsMouseOverView() const { return mouseOverView; }
        bool WasObjectDraggedThisFrame() const { return heldAxis.has_value(); }
        // whether a gizmo was drawn last frame
        bool IsGizmoShown() const { return gizmoShown; }
        // how strong the view's lines are now, 1 but while the camera flies
        float GetLineDim() const { return lineDim; }
        GizmoTarget GetGizmoTarget() const { return gizmoTarget; }
        // the actor under the mouse (free and orbit cameras), which a click selects
        std::optional<std::uint32_t> GetHoveredActor() const { return hoveredActor; }
        // the selected actor's path point under the mouse (a click selects it, a right-click opens its menu), else the
        // line from one (a right-click opens its menu)
        std::optional<std::size_t> GetHoveredPoint() const
        {
            return hoveredPoint;
        }
        std::optional<std::size_t> GetHoveredLine() const
        {
            return hoveredLine;
        }
        // the actor whose name the mouse is over in the actors list: lit up like one under the mouse in the view
        void SetListHoveredActor(std::optional<std::uint32_t> id)
        {
            listHoveredActor = id;
        }
        // the same for the scene list over the view (a field of its own, as the two lists are drawn in either order)
        void SetOutlinerHoveredActor(std::optional<std::uint32_t> id)
        {
            outlinerHoveredActor = id;
        }
        // a stretch of an actor's path the timeline's path bar has the mouse over: drawn lit up, with where the actor
        // is at the tick under the mouse
        void SetHighlightedStretch(std::optional<std::pair<std::uint32_t, std::size_t>> stretch,
                                   std::optional<std::uint32_t> tick = std::nullopt)
        {
            highlightedStretch = stretch;
            highlightedTick = tick;
        }
        // while points are placed: the ground under the mouse as a plane through the last point guesses it, how long
        // the stretch to it takes and at which gait, for the hint by the mouse
        struct PlacingPreview
        {
            glm::vec2 mouse;
            float seconds = 0.0f;
            std::string gait;
        };
        std::optional<PlacingPreview> GetPlacingPreview() const
        {
            return placingPreview;
        }

        // An explicit scene list selection or gizmo control can bring up the viewport handles.
        void FocusActor(std::optional<std::uint32_t> showGizmoFor = std::nullopt)
        {
            gizmoTarget = GizmoTarget::Actor;
            heldAxis = std::nullopt;
            if (showGizmoFor)
                viewPickedActor = showGizmoFor;
        }

        // a campath node selected elsewhere (the timeline): the gizmo moves it
        void SelectNode(std::int32_t id)
        {
            if (selectedNodeId != id)
                gizmoMode = GizmoMode::TranslateLocal;
            selectedNodeId = id;
            gizmoTarget = GizmoTarget::CampathNode;
            heldAxis = std::nullopt;
        }

        void ResetSelection()
        {
            viewPickedActor = std::nullopt;
            selectedNodeId = std::nullopt;
            heldAxis = std::nullopt;
            gizmoTarget = GizmoTarget::None;
        }

        // (D3D11's overlay) the actor or prop with viewport handles requested.
        std::optional<std::uint32_t> viewPickedActor;

        GizmoMode GetGizmoMode() const { return gizmoMode; }
        void SetGizmoMode(GizmoMode mode)
        {
            if (!heldAxis)
                gizmoMode = mode;
        }
        bool UsesWorldRotation() const { return worldRotation; }
        void SetWorldRotation(bool world)
        {
            if (!heldAxis)
                worldRotation = world;
        }

        // While on, a click on the world adds a point to the selected actor's path where it hits the ground. Goes off
        // with Escape, or when the actor doesn't walk a path or the actors tab closes.
        bool IsPlacingPathPoints() const { return placingPathPoints; }
        void SetPlacingPathPoints(bool placing)
        {
            placingPathPoints = placing;
            placingGait.reset();
        }
        // while placing: the gait the next stretch goes at, picked with 1, 2, 3;
        // none for the path's last
        std::optional<std::pair<Types::ActorGait, bool>> placingGait;

       private:
        GraphicsManager()
            : gizmo_translate_x(GIZMO_TRANSLATE_MODEL_data, GIZMO_TRANSLATE_MODEL_size),
              gizmo_translate_y(GIZMO_TRANSLATE_MODEL_data, GIZMO_TRANSLATE_MODEL_size),
              gizmo_translate_z(GIZMO_TRANSLATE_MODEL_data, GIZMO_TRANSLATE_MODEL_size),
              gizmo_rotate_x(GIZMO_ROTATE_MODEL_data, GIZMO_ROTATE_MODEL_size),
              gizmo_rotate_y(GIZMO_ROTATE_MODEL_data, GIZMO_ROTATE_MODEL_size),
              gizmo_rotate_z(GIZMO_ROTATE_MODEL_data, GIZMO_ROTATE_MODEL_size),
              campath(),
              actorPath(),
              actorRing(),
              lightLines(),
              gizmoLines()
        {
        }

        bool MouseIntersects(ImVec2 mousePos, Mesh& mesh, glm::mat4 model);
        bool MouseIntersectsSphereAt(ImVec2 mousePos, glm::vec3 pos, float radius);
        void DrawGizmoComponent(Mesh& mesh, glm::mat4 model, int32_t axisIndex);
        // scale 3 is the arrows' 48 units
        void DrawTranslationGizmo(glm::vec3& position, glm::mat4 translation, glm::mat4 rotation, float scale = 3.0f);
        void DrawRotationGizmo(glm::vec3& rotation, glm::mat4 translation, float scale = 3.0f);

        void DrawStreamsShader(Components::PassType passType, bool onlyDrawViewmodel, bool greenscreenBackground = false) const;
        
        std::vector<glm::vec3> GetCampathLine();
        void DrawActorMovement(const Types::Actor& actor);
        void DrawLights(std::optional<std::uint32_t> selected);
        void DrawOtherPaths(std::optional<std::uint32_t> selected);
        void DrawActorGizmo(Types::Actor& actor, std::uint32_t tick);
        void DrawLightGizmo(Types::Actor& actor);
        void DrawPropPath(std::optional<std::uint32_t> selected);
        void DrawMortarPoints(std::optional<std::uint32_t> selected);
        void DrawPropGizmo(Types::Actor& actor);
        std::optional<std::uint32_t> PickActor(std::uint32_t tick) const;
        void DrawActorRings(std::optional<std::uint32_t> selected, std::uint32_t tick);
        // Over the world, or at full strength where nothing is in front of them and faint where something is (AY1)
        enum class LineDepth
        {
            Over,
            Faint,
        };
        // Lines of the view's width times a weight, with a dark edge, and solid triangles of the colour, at the view's
        // strength
        void DrawLines(Mesh& mesh, const std::vector<std::vector<glm::vec3>>& lines, D3DCOLOR color, float weight = 1.0f,
                       LineDepth depth = LineDepth::Over, std::span<const std::array<glm::vec3, 3>> fills = {});
        // a ring of a point on a path, facing the view, filled when it is selected
        void DrawPoint(glm::vec3 point, D3DCOLOR color, bool filled, float radiusPixels);
        // red, green and blue lines through a point along its axes, to a length either way
        void DrawAxes(glm::vec3 position, const glm::mat3& axes, float length);
        void SetupRenderState() const noexcept;

        void CreateGraphicsResources();
        void DestroyGraphicsResources();
        IDirect3DPixelShader9* pixelShader = nullptr;
        IDirect3DVertexShader9* vertexShader = nullptr;
        IDirect3DVertexDeclaration9* vertexDeclaration = nullptr;

        void CreateDepthPassResources();
        void DestroyDepthPassResources();
        IDirect3DPixelShader9* depthPassPS = nullptr;
        IDirect3DVertexShader9* depthPassVS = nullptr;
        IDirect3DVertexDeclaration9* depthPassVDecl = nullptr;
        IDirect3DVertexBuffer9* depthPassVertices = nullptr;

        Mesh gizmo_translate_x;
        Mesh gizmo_translate_y;
        Mesh gizmo_translate_z;
        Mesh gizmo_rotate_x;
        Mesh gizmo_rotate_y;
        Mesh gizmo_rotate_z;
        Mesh campath;
        Mesh actorPath;
        Mesh actorRing;
        Mesh lightLines;
        Mesh gizmoLines;

        std::optional<int32_t> selectedNodeId = std::nullopt;
        std::optional<TranslationGizmoData> heldAxis = std::nullopt;
        // a node's gizmo held: one step to undo when it's let go
        KeyframeLogic::KeyDrag nodeDrag;
        bool objectHoveredThisFrame = false;
        // the mouse is over the view's image (not a panel, the strip or a message) this frame
        bool mouseOverView = false;
        GizmoMode gizmoMode = GizmoMode::TranslateLocal;
        bool worldRotation = false;
        GizmoTarget gizmoTarget = GizmoTarget::None;
        bool gizmoShown = false;
        // how lit each of the gizmo's handles is, 0 to 1, as the mouse comes to one and goes (the refined look)
        std::array<float, 3> handleLit{};
        float lineDim = 1.0f;
        // the actor selection last seen, to move the gizmo to an actor when one is selected
        std::optional<std::uint32_t> seenActor;
        std::optional<std::size_t> seenWaypoint;
        std::optional<std::uint32_t> hoveredActor;
        std::optional<std::size_t> hoveredPoint;
        std::optional<std::size_t> hoveredLine;
        std::optional<std::uint32_t> listHoveredActor;
        std::optional<std::uint32_t> outlinerHoveredActor;
        std::optional<std::pair<std::uint32_t, std::size_t>> highlightedStretch;
        std::optional<std::uint32_t> highlightedTick;
        std::optional<PlacingPreview> placingPreview;
        bool placingPathPoints = false;

        void PickPathPoint(const Types::Actor& actor);
        void PickOtherPathPoint(std::optional<std::uint32_t> selected);

        void PlacePathPoint(const Types::Actor& actor);
    };
}  // namespace IWXMVM
