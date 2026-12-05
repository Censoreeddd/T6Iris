#pragma once
#include "Components/ExternalMesh.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <glm/geometric.hpp>
#include <stdexcept>

namespace IWXMVM::Components::ExternalMesh::SEModel
{
    // Version 1 stores little-endian scalar arrays without C structure padding.
    class Reader
    {
        std::ifstream file;
        std::size_t left;

    public:
        explicit Reader(const std::filesystem::path& path) : file(path, std::ios::binary)
        {
            const auto bytes = std::filesystem::file_size(path);
            if (!file || bytes > (32u << 20)) throw std::runtime_error("Cannot read SEModel (32 MiB file limit).");
            left = static_cast<std::size_t>(bytes);
        }
        void read(void* out, std::size_t size)
        {
            if (size > left || !file.read(static_cast<char*>(out), size))
                throw std::runtime_error("SEModel ends inside a record.");
            left -= size;
        }
        template<class T> T scalar()
        {
            T result{};
            read(&result, sizeof(result));
            return result;
        }
        float number()
        {
            auto value = scalar<float>();
            if (!std::isfinite(value)) throw std::runtime_error("Invalid SEModel coordinate or weight.");
            return value;
        }
        glm::vec3 vector() { return {number(), number(), number()}; }
        std::string string()
        {
            std::string result;
            while (auto byte = scalar<char>())
            {
                if (result.size() == 4096) throw std::runtime_error("SEModel name too long.");
                result += byte;
            }
            return result;
        }
        std::uint32_t index(std::uint32_t count)
        {
            if (count <= 255) return scalar<std::uint8_t>();
            if (count <= 65535) return scalar<std::uint16_t>();
            return scalar<std::uint32_t>();
        }
    };

    inline Mesh Load(const std::filesystem::path& path)
    {
        Reader r(path);
        char magic[7];
        r.read(magic, sizeof(magic));
        if (std::memcmp(magic,"SEModel",7) || r.scalar<std::uint16_t>() != 1 || r.scalar<std::uint16_t>() != 20)
            throw std::runtime_error("Expected a version 1 SEModel.");
        const auto flags = r.scalar<std::uint8_t>(), rigFlags = r.scalar<std::uint8_t>(), attrs = r.scalar<std::uint8_t>();
        const auto bones = r.scalar<std::uint32_t>(), meshes = r.scalar<std::uint32_t>(), materials = r.scalar<std::uint32_t>();
        std::array<char,3> reserved{};
        r.read(reserved.data(), reserved.size());
        if (bones > 65535 || meshes > 8192 || materials > 65535 || !meshes || !(flags & 2) ||
            (bones && !(flags & 1)) || (materials && !(flags & 4)))
            throw std::runtime_error("Invalid or unsupported SEModel section counts.");

        Mesh model;
        model.bones.resize(bones);
        for (auto& bone : model.bones) bone.name = r.string();
        for (auto& bone : model.bones)
        {
            r.scalar<std::uint8_t>();
            bone.parent = r.scalar<std::int32_t>();
            if (bone.parent < -1 || bone.parent >= static_cast<int>(bones)) throw std::runtime_error("Invalid SEModel bone parent.");
            auto transform = [&] {
                BindTransform t;
                t.position = r.vector();
                t.rotation = {r.number(), r.number(), r.number(), r.number()};
                return t;
            };
            if (rigFlags & 1) bone.global = transform();
            if (rigFlags & 2) bone.local = transform();
            if (rigFlags & 4) bone.scale = r.vector();
        }
        // Walk each parent chain once, including rigs whose parents come after their children.
        std::vector<unsigned char> visited(bones);
        for (std::uint32_t i = 0; i < bones; ++i)
        {
            int node = static_cast<int>(i);
            while (node >= 0 && !visited[node]) { visited[node] = 1; node = model.bones[node].parent; }
            if (node >= 0 && visited[node] == 1) throw std::runtime_error("Cyclic SEModel skeleton.");
            node = static_cast<int>(i);
            while (node >= 0 && visited[node] == 1) { visited[node] = 2; node = model.bones[node].parent; }
        }
        std::size_t triangles = 0, totalVertices = 0;
        for (std::uint32_t part = 0; part < meshes; ++part)
        {
            r.scalar<std::uint8_t>();
            auto layers = r.scalar<std::uint8_t>(), influences = r.scalar<std::uint8_t>();
            if (!(attrs & 1)) layers = 0;
            if (!(attrs & 8)) influences = 0;
            auto count = r.scalar<std::uint32_t>(), faces = r.scalar<std::uint32_t>();
            if (count > 500000 - totalVertices || faces > 500000 - triangles || influences > 32)
                throw std::runtime_error("SEModel exceeds the Win32 mesh budget.");
            totalVertices += count;
            triangles += faces;
            std::vector<Vertex> vertices(count);
            for (auto& v : vertices) v.position = r.vector() / 2.54f; // Greyhound centimetres to BO2 inches
            for (auto& v : vertices)
                for (unsigned layer = 0; layer < layers; ++layer)
                {
                    glm::vec2 uv{r.number(), r.number()};
                    if (!layer) v.uv = uv;
                }
            if (attrs & 2) for (auto& v : vertices) v.normal = r.vector();
            if (attrs & 4) for (unsigned i = 0; i < count; ++i) r.scalar<std::uint32_t>();
            auto& surface = model.surfaces.emplace_back();
            if (influences)
            {
                surface.skinOffsets.reserve(count + 1);
                for (unsigned vertex = 0; vertex < count; ++vertex)
                {
                    surface.skinOffsets.push_back(static_cast<unsigned>(surface.weights.size()));
                    for (unsigned slot = 0; slot < influences; ++slot)
                    {
                        const auto bone = r.index(bones);
                        const float w = r.number();
                        if (w < 0 || (w > 0 && bone >= bones)) throw std::runtime_error("Invalid SEModel bone influence.");
                        if (w > 0) surface.weights.push_back({bone,w});
                    }
                }
                surface.skinOffsets.push_back(static_cast<unsigned>(surface.weights.size()));
            }
            for (unsigned face = 0; face < faces; ++face)
            {
                std::array<unsigned,3> idx{r.index(count),r.index(count),r.index(count)};
                if (*std::max_element(idx.begin(),idx.end()) >= count) throw std::runtime_error("Invalid SEModel triangle.");
                std::swap(idx[1],idx[2]);
                const auto n = glm::cross(vertices[idx[1]].position - vertices[idx[0]].position,
                                          vertices[idx[2]].position - vertices[idx[0]].position);
                for (auto index : idx)
                {
                    auto v = vertices[index];
                    if (!(attrs & 2) && glm::dot(n,n) > 0) v.normal = glm::normalize(n);
                    surface.vertices.push_back(v);
                    if (influences) surface.sourceIndices.push_back(index);
                }
            }
            for (unsigned layer = 0; layer < layers; ++layer)
            {
                auto m = r.scalar<std::int32_t>();
                if (m < -1 || m >= static_cast<int>(materials)) throw std::runtime_error("Invalid SEModel material reference.");
                if (!layer) surface.material = static_cast<std::size_t>(m + 1);
            }
        }
        if (!triangles) throw std::runtime_error("The SEModel has no triangles.");
        model.materials.push_back({"Default"});
        for (unsigned i = 0; i < materials; ++i)
        {
            auto& m = model.materials.emplace_back();
            m.name = r.string();
            if (!r.scalar<std::uint8_t>()) continue;
            auto image = r.string();
            r.string(); // normal and specular channels await a corresponding renderer
            r.string();
            std::replace(image.begin(),image.end(),'\\','/');
            if (!image.empty()) m.diffuseTexture = (path.parent_path()/std::filesystem::path(std::u8string(image.begin(), image.end()))).lexically_normal();
        }
        if (bones)
            model.warnings.push_back(std::to_string(bones) + " bones loaded. This placement displays the bind pose.");
        return model;
    }
}
