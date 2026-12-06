#pragma once
#include <cstdint>
#include <filesystem>
#include <vector>

#include "CampathTransform.hpp"

namespace IWXMVM::Components
{
    // The campath's commands: add a node where the camera is (K), update one (U), play it in the dolly camera (J),
    // clear it, and switch to first person and back (F2); and the campath as a whole: kept in a file to load on another
    // map, and moved and turned as one piece
    class CampathManager
    {
       public:
        static CampathManager& Get()
        {
            static CampathManager instance;
            return instance;
        }

        CampathManager(CampathManager const&) = delete;
        void operator=(CampathManager const&) = delete;

        void Initialize();

        // removes every node, as one step to undo, and says so
        void ClearNodes();

        // ---- The campath in a file of its own (File menu, the Camera tab's Save and Load) ----
        // The edited camera's nodes, with the dolly's look-at target keys where there are some. Both say what went
        // wrong, and return whether they did it.
        bool Save(const std::filesystem::path& path);
        // Replaces the edited camera's nodes (and the look-at targets, when the file has them) with the file's, the
        // first node at the playhead: one step to undo. The nodes become the timeline's selection. With atCamera the
        // path is also put with its first node where the camera is, facing the way it does (as StartAtCamera does,
        // within the same step), so a path saved on one map starts where you've flown to on another; without it, the
        // path is where it was saved.
        bool Load(const std::filesystem::path& path, bool atCamera);
        // where the campaths are kept, made when asked (the file dialogs open there)
        static std::filesystem::path GetFolder();

        // ---- Moving and turning the path ----
        // The nodes a move or turn is on (their ids): those selected on the timeline when two or more are, else all
        std::vector<std::int32_t> GetTransformNodes() const;
        // A drag of the Move or Turn fields. Begin takes the nodes as they are (with the look-at targets, when they go
        // with the path: it has to be all of it); Preview puts them moved and turned from there, about the pivot, with
        // nothing yet a step; End makes the whole drag one step to undo, Cancel puts them back. The turn is
        // pitch, yaw and roll in degrees (see CampathTransform::Change).
        void BeginTransform(bool aimFollows);
        void PreviewTransform(CampathTransform::Pivot pivot, glm::vec3 turn, glm::vec3 move);
        void EndTransform();
        void CancelTransform();
        bool IsTransforming() const;
        // The whole path with its first node where the camera is, turned about it to face the way the camera does:
        // one step to undo. False when there is no path or nothing to do, and it says so.
        bool StartAtCamera(bool aimFollows);
        // every node of the edited camera's path is the timeline's selection
        void SelectAllNodes();

       private:
        CampathManager()
        {
        }
    };
}  // namespace IWXMVM::Components
