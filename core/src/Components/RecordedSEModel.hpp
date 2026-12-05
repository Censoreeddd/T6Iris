#pragma once
#include "Components/CameraRecording.hpp"
#include "Components/ExternalClipPose.hpp"
#include "Components/SEModel.hpp"

namespace IWXMVM::Components
{
    struct RecordedSEModel
    {
        ExternalMesh::Mesh skeleton;
        ExternalMesh::Skin::Rig rig;
        std::shared_ptr<const RecordingRig> names;

        explicit RecordedSEModel(const std::filesystem::path& path)
        {
            skeleton.bones = ExternalMesh::SEModel::Load(path).bones;
            if (skeleton.bones.empty()) return;
            rig = ExternalMesh::Skin::Prepare(skeleton.bones);
            auto labels = std::make_shared<RecordingRig>();
            auto stem = path.stem().u8string();
            labels->model.assign(stem.begin(), stem.end());
            for (const auto& bone : skeleton.bones) labels->bones.push_back(bone.name);
            if (labels->bones.size() > 255) throw std::runtime_error("T6GR supports up to 255 bones per model.");
            names = std::move(labels);
        }

        RecordedCharacter Sample(std::uint32_t id, const glm::mat4& world, const Types::AnimationPose* base,
                                 const Types::AnimationPose* upper) const
        {
            const auto palette = ExternalMesh::Skin::ClipPose(skeleton, rig, base, upper);
            RecordedCharacter result{id, names, {}};
            result.worldBones.reserve(rig.parents.size());
            for (std::size_t j = 0; j < rig.parents.size(); ++j)
            {
                const auto m = world * palette.positions[j] * glm::inverse(rig.inverseBind[j]);
                result.worldBones.push_back({m[3].x,m[3].y,m[3].z, m[0].x,m[0].y,m[0].z,
                                             m[1].x,m[1].y,m[1].z, m[2].x,m[2].y,m[2].z});
            }
            return result;
        }
    };
}
