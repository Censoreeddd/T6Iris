#pragma once

#include <filesystem>
#include <optional>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

namespace IWXMVM::Components::ExternalMesh
{
    struct Vertex
    {
        glm::vec3 position{};
        glm::vec3 normal{};
        glm::vec2 uv{};  // Direct3D texture coordinates
    };

    struct Material
    {
        std::string name;
        glm::vec3 diffuse{1.0f};
        float opacity = 1.0f;
        std::filesystem::path diffuseTexture;
    };

    struct BindTransform
    {
        glm::vec3 position{}; // source centimetres
        std::array<float,4> rotation{}; // xyzw
    };
    struct Bone
    {
        std::string name;
        int parent = -1;
        std::optional<BindTransform> global, local;
        glm::vec3 scale{1.f};
    };
    struct Influence { std::uint32_t bone; float weight; };

    struct Surface
    {
        std::size_t material = 0;
        std::vector<Vertex> vertices;  // independent triangles
        std::vector<unsigned> sourceIndices, skinOffsets;
        std::vector<Influence> weights;
    };

    struct Mesh
    {
        std::vector<Bone> bones;
        std::vector<Surface> surfaces;
        std::vector<Material> materials;
        std::vector<std::string> warnings;
    };

    // Positions retain the OBJ's origin, axes and units. Materials and UVs are resolved for Direct3D.
    // Missing external resources produce warnings. An unreadable or unusable mesh throws std::runtime_error.
    Mesh Load(const std::filesystem::path& objPath);
}
