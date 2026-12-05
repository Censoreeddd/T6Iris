#pragma once
#include "Components/ExternalMesh.hpp"
#include <span>
#include <stdexcept>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

namespace IWXMVM::Components::ExternalMesh::Skin
{
    // All matrices here use BO2 model-space inches and column vectors.
    inline glm::mat4 Matrix(const BindTransform& t, glm::vec3 scale)
    {
        const auto& q = t.rotation;
        glm::quat rotation(q[3], q[0], q[1], q[2]);
        if (glm::dot(rotation, rotation) < 1e-12f)
            throw std::runtime_error("Invalid SEModel bind rotation.");
        return glm::translate(glm::mat4(1), t.position / 2.54f) *
               glm::mat4_cast(glm::normalize(rotation)) * glm::scale(glm::mat4(1), scale);
    }

    struct Rig
    {
        std::vector<unsigned> order;
        std::vector<int> parents;
        std::vector<glm::mat4> restLocal, inverseBind;
    };

    inline Rig Prepare(const std::vector<Bone>& bones)
    {
        Rig rig;
        const auto n = bones.size();
        rig.parents.resize(n);
        rig.restLocal.resize(n);
        rig.inverseBind.resize(n);
        std::vector<glm::mat4> global(n);
        std::vector<unsigned char> state(n);
        std::vector<unsigned> chain;
        for (std::size_t start = 0; start < n; ++start)
        {
            int node = static_cast<int>(start);
            while (node >= 0 && !state.at(node))
            {
                chain.push_back(node);
                state[node] = 1;
                node = bones[node].parent;
            }
            if (node >= 0 && state[node] == 1) throw std::runtime_error("Cyclic SEModel skeleton.");
            while (!chain.empty())
            {
                const auto j = chain.back();
                chain.pop_back();
                const auto& b = bones[j];
                rig.parents[j] = b.parent;
                const auto parent = b.parent < 0 ? glm::mat4(1) : global[b.parent];
                if (b.local)
                {
                    rig.restLocal[j] = Matrix(*b.local, b.scale);
                    global[j] = parent * rig.restLocal[j];
                }
                else if (b.global)
                {
                    global[j] = Matrix(*b.global, b.scale);
                    rig.restLocal[j] = glm::inverse(parent) * global[j];
                }
                else throw std::runtime_error("SEModel bone lacks a bind transform.");
                const float determinant = glm::determinant(glm::mat3(global[j]));
                if (!std::isfinite(determinant) || std::abs(determinant) < 1e-12f)
                    throw std::runtime_error("SEModel bind transform is singular.");
                rig.inverseBind[j] = glm::inverse(global[j]);
                rig.order.push_back(j);
                state[j] = 2;
            }
        }
        return rig;
    }

    struct Palette
    {
        std::vector<glm::mat4> positions;
        std::vector<glm::mat3> normals;
    };

    inline Palette Evaluate(const Rig& rig, std::span<const glm::mat4> local)
    {
        if (local.size() != rig.parents.size()) throw std::runtime_error("Pose and skeleton bone counts differ.");
        Palette result;
        result.positions.resize(local.size());
        result.normals.resize(local.size());
        std::vector<glm::mat4> global(local.size());
        for (auto j : rig.order)
        {
            const auto p = rig.parents[j];
            global[j] = p < 0 ? local[j] : global[p] * local[j];
            result.positions[j] = global[j] * rig.inverseBind[j];
            const glm::mat3 linear(result.positions[j]);
            const auto det = glm::determinant(linear);
            if (!std::isfinite(det) || std::abs(det) < 1e-12f) throw std::runtime_error("Animated bone has singular scale.");
            result.normals[j] = glm::transpose(glm::inverse(linear));
        }
        return result;
    }

    inline std::vector<Vertex> Deform(const Surface& surface, const Palette& pose)
    {
        auto vertices = surface.vertices;
        if (surface.skinOffsets.empty()) return vertices;
        for (std::size_t i = 0; i < vertices.size(); ++i)
        {
            const auto index = surface.sourceIndices.at(i);
            auto& v = vertices[i];
            glm::vec3 position(0), normal(0);
            float total = 0;
            for (unsigned k = surface.skinOffsets.at(index); k < surface.skinOffsets.at(index+1); ++k)
            {
                const auto& w = surface.weights.at(k);
                position += w.weight * glm::vec3(pose.positions.at(w.bone) * glm::vec4(v.position, 1));
                normal += w.weight * (pose.normals.at(w.bone) * v.normal);
                total += w.weight;
            }
            if (total > 0)
            {
                v.position = position / total;
                if (glm::dot(normal, normal) > 1e-12f) v.normal = glm::normalize(normal);
            }
        }
        return vertices;
    }
}
