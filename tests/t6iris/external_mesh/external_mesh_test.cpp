#include "Components/ExternalMesh.hpp"
#include "Components/SEModelSkin.hpp"
#include <cassert>
#include <cmath>
#include <fstream>
#include <iostream>
#include <string_view>

using namespace IWXMVM::Components::ExternalMesh;
namespace fs = std::filesystem;

namespace
{
    void Write(const fs::path& path, std::string_view data)
    {
        fs::create_directories(path.parent_path());
        std::ofstream out(path, std::ios::binary);
        out << data;
        out.close();
        assert(out);
    }

    bool Near(float a, float b)
    {
        return std::abs(a - b) < 0.00001f;
    }

    void ExpectInvalid(const fs::path& path)
    {
        bool rejected = false;
        try { (void)Load(path); }
        catch (const std::runtime_error&) { rejected = true; }
        assert(rejected);
    }
}

int main(int argc, char** argv)
{
    assert(argc == 2 || argc == 3);
    const fs::path folder = fs::absolute(argv[1]);
    const auto tree = Load(folder / "tree.SEMODEL");
    assert(tree.bones.size() == 2 && tree.bones[1].name == "hand" && tree.bones[1].parent == 0);
    assert(tree.bones[1].local && Near(tree.bones[1].local->position.z, 2.54f));
    const auto& leaf = tree.surfaces.at(0);
    assert(leaf.sourceIndices == std::vector<unsigned>({0,2,1}));
    assert(leaf.skinOffsets == std::vector<unsigned>({0,1,2,3}) && leaf.weights[2].bone == 1);
    assert(Near(leaf.vertices[2].position.x, 1) && Near(leaf.vertices[1].uv.y, 1));
    assert(tree.materials.at(leaf.material).name == "Leaves");
    const auto rig = Skin::Prepare(tree.bones);
    auto local = rig.restLocal;
    auto posed = Skin::Deform(leaf, Skin::Evaluate(rig, local));
    for (unsigned i = 0; i < posed.size(); ++i)
        assert(glm::length(posed[i].position - leaf.vertices[i].position) < 1e-5f);
    local[1][3].x += 2.f;
    posed = Skin::Deform(leaf, Skin::Evaluate(rig, local));
    assert(Near(posed[0].position.x, leaf.vertices[0].position.x));
    assert(Near(posed[1].position.x, leaf.vertices[1].position.x + 2.f));
    assert(Near(posed[2].position.x, leaf.vertices[2].position.x + 2.f));
    ExpectInvalid(folder / "bad.semodel");
    const auto obj = folder / "Prop model.obj";
    const auto mtl = folder / "materials"/"Surface library.mtl";
    const auto image = folder / "images"/"paint diffuse.png";
    Write(image, "image resolution belongs to the renderer");
    Write(mtl, "\xef\xbb\xbfnewmtl Painted\nKd 0.7 0.5 0.3\nd 0.8\nmap_Kd -s 2 3 1 -o .1 .2 0 ../images/paint diffuse.png\n");
    Write(folder / "second.mtl", "newmtl Unresolved\nKd .25 .5 .75\nmap_Kd absent.png\n");
    const std::string header = "v 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\nv 0 0 2\n";
    Write(obj, "\xef\xbb\xbfmtllib \"materials/Surface library.mtl\" second.mtl\n" + header +
               "vt .25 .2\nvn 0 0 7\nusemtl Painted\nf 1/1/1 2/1/1 3/1/1 4/1/1\nusemtl Unresolved\nf -5 -4 -1\n");
    auto mesh = Load(obj);
    assert(mesh.surfaces.size() == 2);
    const auto& first = mesh.surfaces[0];
    assert(first.vertices.size() == 6);
    const auto& painted = mesh.materials.at(first.material);
    assert(painted.diffuseTexture == image && painted.name == "Painted");
    assert(Near(painted.diffuse.x, .7f) && Near(painted.diffuse.y, .5f) && Near(painted.opacity, .8f));
    for (const auto& corner : first.vertices)
    {
        assert(Near(corner.normal.z, 1.0f) && Near(corner.normal.x, 0.0f));
        assert(Near(corner.uv.x, .6f) && Near(corner.uv.y, .2f));
    }
    const auto& second = mesh.surfaces[1];
    assert(second.vertices.size() == 3 && Near(second.vertices[2].position.z, 2));
    assert(Near(second.vertices[0].normal.y, -1) && Near(second.vertices[0].normal.z, 0));
    assert(mesh.materials.at(second.material).diffuseTexture.filename() == "absent.png");
    assert(!mesh.warnings.empty());

    // A single unquoted mtllib commonly has spaces in Blender exports, including below a subfolder.
    Write(obj, "mtllib materials/Surface library.mtl\n" + header + "usemtl Painted\nf 1 2 3\n");
    mesh = Load(obj);
    assert(mesh.materials.at(mesh.surfaces[0].material).diffuseTexture == image);

    // s off uses flat face normals. One smooth group averages across shared positions, weighting by face area.
    Write(obj, header + "s 1\nf 1 2 3\nf 1 5 2\ns off\nf 1 5 2\nf 1 1 1\n");
    mesh = Load(obj);
    const auto& v = mesh.surfaces.at(0).vertices;
    assert(v.size() == 9 && Near(v[0].normal.y, 2.0f / std::sqrt(5.0f)));
    assert(Near(v[0].normal.z, 1.0f / std::sqrt(5.0f)) && Near(v[2].normal.z, 1));
    assert(Near(v[6].normal.y, 1) && Near(v[6].normal.z, 0));
    assert(!mesh.warnings.empty() && mesh.materials.at(0).diffuse == glm::vec3(1));

    Write(obj, "mtllib missing.mtl\n" + header + "usemtl Missing\nf 1 2 3\n");
    mesh = Load(obj);
    assert(mesh.surfaces.at(0).material == 0 && !mesh.warnings.empty());
    Write(obj, header + "f 1/9 2/9 3/9\n");
    ExpectInvalid(obj);
    Write(obj, header + "f 1 2 99\n");
    ExpectInvalid(obj);
    Write(obj, header + "f 1 1 1\n");
    ExpectInvalid(obj);
    Write(obj, "v 0 0 0\n");
    ExpectInvalid(obj);
    ExpectInvalid(folder / "missing.obj");

    if (argc == 3)
    {
        auto slate = Load(fs::absolute(argv[2]));
        std::size_t vertices = 0;
        for (const auto& surface : slate.surfaces)
            vertices += surface.vertices.size();
        assert(vertices / 3 == 48 && slate.surfaces.size() == 2 && slate.warnings.empty());
        bool foundPaint = false;
        for (const auto& mat : slate.materials)
            if (mat.name == "SlatePaint")
                foundPaint = fs::is_regular_file(mat.diffuseTexture);
        assert(foundPaint);
        std::cout << "Sample slate: 48 triangles, two painted/metal surfaces, diffuse image located.\n";
    }
    std::cout << "Passed native OBJ triangulation, material libraries, UVs, flat/smooth normals, missing assets and invalid inputs.\n";
}
