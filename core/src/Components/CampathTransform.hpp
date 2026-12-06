#pragma once
#include <algorithm>
#include <cmath>
#include <span>
#include <vector>

#include "glm/gtx/euler_angles.hpp"
#include "Types/Keyframe.hpp"

// A campath moved and turned as one piece: every node's position goes round a pivot and then along, and its angles turn
// with it, so the path keeps its shape and what it looks at (and the look-at targets of the dolly, which are points of
// the map, go the same way). Pure maths for the Camera tab's Move and Turn (CampathManager) and its tests.
namespace IWXMVM::Components::CampathTransform
{
    // what a turn goes round
    enum class Pivot
    {
        FirstNode,  // the path's first node: it stays where it is, as a path placed there turns about its start
        Middle,     // the middle of the nodes' positions
        Camera,     // where the camera is
    };

    struct Change
    {
        glm::vec3 pivot{0.0f};
        // pitch, yaw and roll in degrees, as a camera's angles are: the turn glm::eulerAngleZYX(yaw, pitch, roll)
        // makes of the map's axes, so a yaw alone turns the path about the vertical, which is the path's heading
        glm::vec3 turn{0.0f};
        // then along the map's axes
        glm::vec3 move{0.0f};

        bool IsNone() const
        {
            return turn == glm::vec3(0.0f) && move == glm::vec3(0.0f);
        }
    };

    // the turn of angles (pitch, yaw, roll), the way the gizmo and the view's axes have it: its columns are the
    // forward, left and up axes the angles turn the map's axes to
    inline glm::mat3 TurnMatrix(glm::vec3 angles)
    {
        return glm::mat3(glm::eulerAngleZYX(glm::radians(angles.y), glm::radians(angles.x), glm::radians(angles.z)));
    }

    // a point of the map as the change puts it
    inline glm::vec3 Apply(glm::vec3 point, const Change& change)
    {
        return change.pivot + TurnMatrix(change.turn) * (point - change.pivot) + change.move;
    }

    // A node as the change puts it: its position as a point's, its angles turned with it, its field of view as it was.
    // nearestAngles(turn, previous) gives the angles of a turn nearest the previous ones (MathUtils::NearestAngles),
    // so a path turned past straight up or past half a turn goes on smoothly. A yaw alone adds to the node's yaw as it
    // is, its pitch and roll (and the whole turns its angles are kept with) as they were.
    template <typename NearestAngles>
    Types::CameraData Apply(const Types::CameraData& node, const Change& change, NearestAngles nearestAngles)
    {
        auto turned = node;
        turned.position = Apply(node.position, change);
        if (change.turn == glm::vec3(0.0f))
            return turned;
        if (change.turn.x == 0.0f && change.turn.z == 0.0f)
        {
            turned.rotation.y = node.rotation.y + change.turn.y;
            return turned;
        }
        turned.rotation = nearestAngles(TurnMatrix(change.turn) * TurnMatrix(node.rotation), node.rotation);
        return turned;
    }

    // the node at the path's start: the one with the earliest tick
    inline const Types::Keyframe* GetFirst(std::span<const Types::Keyframe> nodes)
    {
        const auto first = std::ranges::min_element(nodes, {}, &Types::Keyframe::tick);
        return first == nodes.end() ? nullptr : &*first;
    }

    // where the pivot is (the camera when there are no nodes)
    inline glm::vec3 GetPivot(Pivot pivot, std::span<const Types::Keyframe> nodes, glm::vec3 camera)
    {
        if (nodes.empty() || pivot == Pivot::Camera)
            return camera;
        if (pivot == Pivot::Middle)
        {
            glm::vec3 sum(0.0f);
            for (const auto& node : nodes)
                sum += node.value.cameraData.position;
            return sum / static_cast<float>(nodes.size());
        }
        return GetFirst(nodes)->value.cameraData.position;
    }

    // What puts a path's first node where the camera is and turns the path about it to face the way the camera does
    // (its heading: the yaw, the short way round)
    inline Change StartAt(const Types::CameraData& first, glm::vec3 cameraPosition, float cameraYaw)
    {
        Change change;
        change.pivot = first.position;
        change.turn.y = static_cast<float>(std::remainder(static_cast<double>(cameraYaw - first.rotation.y), 360.0));
        change.move = cameraPosition - first.position;
        return change;
    }

    // A path that isn't in the map yet (one read from a file) put as the change puts it: its nodes, and the dolly's
    // look-at targets with them (they are points of the map, so they go the same way).
    template <typename NearestAngles>
    void Place(std::vector<Types::Keyframe>& nodes, std::vector<Types::Keyframe>& aim, const Change& change,
               NearestAngles nearestAngles)
    {
        for (auto& node : nodes)
            node.value.cameraData = Apply(node.value.cameraData, change, nearestAngles);
        for (auto& target : aim)
            target.value = Types::KeyframeValue(Apply(target.value.vector3, change));
    }

    // That path started at the camera: its first node where the camera is, facing the way the camera does (see
    // StartAt). False, and nothing moved, when it has no nodes or already starts there.
    template <typename NearestAngles>
    bool PlaceAtCamera(std::vector<Types::Keyframe>& nodes, std::vector<Types::Keyframe>& aim,
                       glm::vec3 cameraPosition, float cameraYaw, NearestAngles nearestAngles)
    {
        const auto first = GetFirst(nodes);
        if (!first)
            return false;
        const auto change = StartAt(first->value.cameraData, cameraPosition, cameraYaw);
        if (change.IsNone())
            return false;
        Place(nodes, aim, change, nearestAngles);
        return true;
    }
}  // namespace IWXMVM::Components::CampathTransform
