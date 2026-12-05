#if defined(_WIN32) && !defined(IRIS_EXTERNAL_MESH_STANDALONE)
#include "StdInclude.hpp"
#endif
#include "Components/ExternalMesh.hpp"

#include "Components/SEModel.hpp"
#include <cwctype>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <unordered_map>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <tiny_obj_loader.h>

namespace IWXMVM::Components::ExternalMesh
{
    namespace
    {
        // Bound the asset's temporary parse buffers and final vertex upload inside the Win32 game.
        constexpr std::uintmax_t MaxFileBytes = 32ull << 20;
        constexpr std::size_t MaxTriangles = 500000;

        std::filesystem::path AssetPath(std::string text)
        {
            std::replace(text.begin(), text.end(), '\\', '/');
            return std::filesystem::path(std::u8string(text.begin(), text.end()));
        }

        std::string Utf8(const std::filesystem::path& path)
        {
            const auto text = path.u8string();
            return {text.begin(), text.end()};
        }

        std::string_view Trim(std::string_view text)
        {
            const auto begin = text.find_first_not_of(" \t\r");
            return begin == text.npos ? std::string_view{} : text.substr(begin, text.find_last_not_of(" \t\r") - begin + 1);
        }

        std::string Unquote(std::string_view text)
        {
            if (text.size() >= 2 && text.front() == '"' && text.back() == '"')
                text = text.substr(1, text.size() - 2);
            return std::string(text);
        }

        bool RegularFile(const std::filesystem::path& path)
        {
            std::error_code error;
            return std::filesystem::is_regular_file(path, error);
        }

        std::ifstream OpenAsset(const std::filesystem::path& file)
        {
            if (!RegularFile(file))
                throw std::runtime_error("Cannot open asset: " + Utf8(file));
            if (std::filesystem::file_size(file) > MaxFileBytes)
                throw std::runtime_error("OBJ and MTL files may each be up to 32 MiB: " + Utf8(file));
            std::ifstream stream(file, std::ios::binary);
            if (!stream)
                throw std::runtime_error("Cannot read asset: " + Utf8(file));
            // Text editors on Windows may prefix either the OBJ or one of its MTL files with a UTF-8 BOM.
            char bom[3];
            stream.read(bom, sizeof(bom));
            if (stream.gcount() != sizeof(bom) || std::string_view(bom, sizeof(bom)) != "\xef\xbb\xbf")
            {
                stream.clear();
                stream.seekg(0);
            }
            return stream;
        }

        std::vector<std::filesystem::path> LibraryNames(const std::filesystem::path& folder, std::string_view args)
        {
            args = Trim(args);
            // Blender can write an unquoted filename containing spaces. Prefer the complete path when it exists.
            const auto full = folder / AssetPath(Unquote(args));
            if (RegularFile(full))
                return {full};
            std::vector<std::filesystem::path> files;
            std::string token;
            bool quoted = false;
            for (std::size_t i = 0; i < args.size(); ++i)
            {
                const char c = args[i];
                if (c == '"')
                    quoted = !quoted;
                else if (c == '\\' && i + 1 < args.size() && (args[i + 1] == ' ' || args[i + 1] == '\t'))
                    token += args[++i];
                else if (!quoted && (c == ' ' || c == '\t'))
                {
                    if (!token.empty())
                    {
                        files.push_back(folder / AssetPath(token));
                        token.clear();
                    }
                }
                else if (!quoted && c == '#' && token.empty())
                    break;
                else
                    token += c;
            }
            if (!token.empty())
                files.push_back(folder / AssetPath(token));
            return files;
        }

        class Libraries final : public tinyobj::MaterialReader
        {
           public:
            std::vector<std::filesystem::path> files;
            std::vector<std::filesystem::path> materialFolders;

            bool operator()(const std::string& name, std::vector<tinyobj::material_t>* materials,
                            std::map<std::string, int>* ids, std::string* warning, std::string* error) override
            {
                const auto& file = files.at(std::stoul(name));
                if (!RegularFile(file))
                {
                    if (warning)
                        *warning += "Missing material library: " + Utf8(file) + "\n";
                    return false;
                }
                auto input = OpenAsset(file);
                tinyobj::LoadMtl(ids, materials, &input, warning, error);
                if (input.bad())
                    throw std::runtime_error("Could not finish reading material library: " + Utf8(file));
                materialFolders.resize(materials->size(), file.parent_path());
                return true;
            }
        };

        void ReadObj(const std::filesystem::path& path, Libraries& libraries, std::stringstream& out)
        {
            auto source = OpenAsset(path);
            std::string line;
            while (std::getline(source, line))
            {
                const auto text = Trim(line);
                if (text.starts_with("mtllib") && text.size() > 6 && (text[6] == ' ' || text[6] == '\t'))
                {
                    // The pinned reader tries only the first existing filename in one mtllib directive.
                    // Emit a directive per library, retaining its own directory for its map_Kd paths.
                    for (auto& file : LibraryNames(path.parent_path(), text.substr(7)))
                    {
                        const auto existing = std::find(libraries.files.begin(), libraries.files.end(), file);
                        const auto id = static_cast<std::size_t>(existing - libraries.files.begin());
                        if (existing == libraries.files.end())
                            libraries.files.push_back(std::move(file));
                        out << "mtllib " << id << '\n';
                    }
                }
                else
                    out << line << '\n';
            }
            if (source.bad() || !out)
                throw std::runtime_error("Could not finish reading OBJ: " + Utf8(path));
        }

        float Finite(float value)
        {
            if (!std::isfinite(value))
                throw std::runtime_error("OBJ or material has a non-finite coordinate.");
            return value;
        }

        glm::vec3 Vector3(const std::vector<float>& data, int index)
        {
            if (index < 0 || static_cast<std::size_t>(index) >= data.size() / 3)
                throw std::runtime_error("OBJ refers to an unavailable position or normal.");
            const auto base = static_cast<std::size_t>(index) * 3;
            return {Finite(data[base]), Finite(data[base + 1]), Finite(data[base + 2])};
        }

        std::uint64_t SmoothKey(int vertex, unsigned group)
        {
            return (std::uint64_t(group) << 32) | static_cast<std::uint32_t>(vertex);
        }

        struct PendingNormal
        {
            std::size_t material, vertex;
            std::uint64_t key;
        };
    }

    Mesh Load(const std::filesystem::path& objPath)
    {
        auto extension = objPath.extension().wstring();
        std::transform(extension.begin(), extension.end(), extension.begin(), [](wchar_t c) { return std::towlower(c); });
        if (extension == L".semodel") return SEModel::Load(objPath);
        Libraries libraries;
        std::stringstream source;
        ReadObj(std::filesystem::absolute(objPath).lexically_normal(), libraries, source);
        tinyobj::attrib_t attrib;
        std::vector<tinyobj::shape_t> shapes;
        std::vector<tinyobj::material_t> materials;
        std::string warning, error;
        if (!tinyobj::LoadObj(&attrib, &shapes, &materials, &warning, &error, &source, &libraries, true, false) ||
            !error.empty())
            throw std::runtime_error(error.empty() ? "Cannot parse OBJ geometry." : error);
        Mesh result;
        if (!warning.empty())
            result.warnings.push_back(warning);
        result.materials.push_back({"Default", glm::vec3(1.0f), 1.0f, {}});
        for (std::size_t i = 0; i < materials.size(); ++i)
        {
            const auto& sourceMaterial = materials[i];
            Material material;
            material.name = sourceMaterial.name;
            material.diffuse = glm::clamp(glm::vec3(Finite(sourceMaterial.diffuse[0]), Finite(sourceMaterial.diffuse[1]),
                                                    Finite(sourceMaterial.diffuse[2])), glm::vec3(0.0f), glm::vec3(1.0f));
            material.opacity = std::clamp(Finite(sourceMaterial.dissolve), 0.0f, 1.0f);
            if (!sourceMaterial.diffuse_texname.empty())
            {
                material.diffuseTexture = (libraries.materialFolders.at(i) /
                    AssetPath(Unquote(Trim(sourceMaterial.diffuse_texname)))).lexically_normal();
                if (!RegularFile(material.diffuseTexture))
                    result.warnings.push_back("Missing diffuse texture: " + Utf8(material.diffuseTexture));
            }
            result.materials.push_back(std::move(material));
        }

        // Exporters commonly supply every corner normal. In that case no adjacency cache is needed.
        const bool generateSmooth = std::any_of(shapes.begin(), shapes.end(), [](const auto& shape) {
            return std::any_of(shape.mesh.indices.begin(), shape.mesh.indices.end(),
                [](const auto& index) { return index.normal_index < 0; });
        });
        std::unordered_map<std::uint64_t, glm::dvec3> normals;
        std::vector<PendingNormal> pending;
        std::vector<Surface> surfaces(result.materials.size());
        std::size_t triangleCount = 0, degenerate = 0;
        for (const auto& shape : shapes)
        {
            const auto& mesh = shape.mesh;
            const auto faces = mesh.num_face_vertices.size();
            if (faces > MaxTriangles - triangleCount)
                throw std::runtime_error("The triangulated OBJ exceeds 500,000 triangles.");
            triangleCount += faces;
            if (mesh.indices.size() != faces * 3 || mesh.material_ids.size() != faces ||
                mesh.smoothing_group_ids.size() != faces)
                throw std::runtime_error("OBJ contains incomplete triangulated faces.");
            for (std::size_t face = 0; face < faces; ++face)
            {
                if (mesh.num_face_vertices[face] != 3)
                    throw std::runtime_error("Could not triangulate an OBJ face.");
                const int materialId = mesh.material_ids[face];
                if (materialId < -1 || (materialId >= 0 && static_cast<std::size_t>(materialId) >= materials.size()))
                    throw std::runtime_error("OBJ refers to an unavailable material.");
                const auto material = static_cast<std::size_t>(materialId + 1);
                auto& surface = surfaces[material];
                surface.material = material;
                const auto* indices = mesh.indices.data() + face * 3;
                std::array<Vertex, 3> tri{};
                for (std::size_t k = 0; k < tri.size(); ++k)
                    tri[k].position = Vector3(attrib.vertices, indices[k].vertex_index);
                const auto p = glm::dvec3(tri[0].position);
                const auto area = glm::cross(glm::dvec3(tri[1].position) - p, glm::dvec3(tri[2].position) - p);
                const auto length = glm::length(area);
                if (length == 0.0)
                {
                    ++degenerate;
                    continue;
                }
                const auto flat = glm::vec3(area / length);
                const auto group = mesh.smoothing_group_ids[face];
                for (std::size_t k = 0; k < tri.size(); ++k)
                {
                    const auto index = indices[k];
                    auto& vertex = tri[k];
                    const auto smoothKey = SmoothKey(index.vertex_index, group);
                    if (group != 0 && generateSmooth)
                        normals.try_emplace(smoothKey, glm::dvec3(0.0)).first->second += area;
                    vertex.normal = flat;
                    auto normal = index.normal_index < 0 ? glm::dvec3(0.0) : glm::dvec3(Vector3(attrib.normals, index.normal_index));
                    const double normalLength = glm::length(normal);
                    if (normalLength > 0.0)
                        vertex.normal = glm::vec3(normal / normalLength);
                    else if (group != 0 && generateSmooth)
                        pending.push_back({material, surface.vertices.size() + k, smoothKey});

                    if (index.texcoord_index >= 0)
                    {
                        const auto id = static_cast<std::size_t>(index.texcoord_index);
                        if (id >= attrib.texcoords.size() / 2)
                            throw std::runtime_error("OBJ refers to an unavailable UV.");
                        float u = Finite(attrib.texcoords[id * 2]), v = Finite(attrib.texcoords[id * 2 + 1]);
                        if (materialId >= 0)
                        {
                            const auto& options = materials[materialId].diffuse_texopt;
                            u = Finite(u * options.scale[0] + options.origin_offset[0]);
                            v = Finite(v * options.scale[1] + options.origin_offset[1]);
                        }
                        vertex.uv = {u, 1.0f - v};
                    }
                }
                surface.vertices.insert(surface.vertices.end(), tri.begin(), tri.end());
            }
        }

        for (const auto& vertex : pending)
        {
            const auto& sum = normals.at(vertex.key);
            const auto length = glm::length(sum);
            if (length > 0.0)
                surfaces[vertex.material].vertices[vertex.vertex].normal = glm::vec3(sum / length);
        }
        if (degenerate)
            result.warnings.push_back("Skipped " + std::to_string(degenerate) + " zero-area triangles.");
        for (auto& surface : surfaces)
            if (!surface.vertices.empty())
                result.surfaces.push_back(std::move(surface));
        if (result.surfaces.empty())
            throw std::runtime_error("OBJ contains no drawable triangles.");
        return result;
    }
}
