#pragma once
#include "Components/SEModelSkin.hpp"
#include "Types/AnimationPose.hpp"
#include <unordered_map>

namespace IWXMVM::Components::ExternalMesh::Skin
{
    // Sampled BO2 poses are model-space. Convert the overlay back to local space so
    // the animated upper body follows the lower clip's pelvis instead of the donor's.
    inline Palette ClipPose(const Mesh& mesh, const Rig& rig, const Types::AnimationPose* base,
                            const Types::AnimationPose* upper)
    {
        struct Tracks
        {
            std::unordered_map<std::string_view, glm::mat4> global;
            explicit Tracks(const Types::AnimationPose* pose)
            {
                if (!pose) return;
                for (std::size_t i = 0; i < pose->names.size(); ++i)
                    global.emplace(pose->names[i], glm::translate(glm::mat4(1), pose->positions.at(i)) *
                                                   glm::mat4_cast(pose->rotations.at(i)));
            }
        };
        const Tracks body(base), overlay(upper);
        auto local = rig.restLocal;
        std::vector<glm::mat4> composed(local.size());
        std::vector<bool> masked(local.size());
        for (auto j : rig.order)
        {
            const int parent = rig.parents[j];
            const auto& name = mesh.bones[j].name;
            masked[j] = name == "j_spinelower" || (parent >= 0 && masked[parent]);
            const auto parentPose = parent < 0 ? glm::mat4(1) : composed[parent];
            if (auto it = body.global.find(name); it != body.global.end())
            {
                auto ancestor = parent < 0 ? body.global.end() : body.global.find(mesh.bones[parent].name);
                local[j] = glm::inverse(ancestor == body.global.end() ? parentPose : ancestor->second) * it->second;
            }
            if (masked[j] && parent >= 0)
            {
                auto child = overlay.global.find(name);
                auto ancestor = overlay.global.find(mesh.bones[parent].name);
                if (child != overlay.global.end() && ancestor != overlay.global.end())
                    local[j] = glm::inverse(ancestor->second) * child->second;
            }
            composed[j] = parentPose * local[j];
        }
        return Evaluate(rig, local);
    }
}
