#include "Components/ExternalPropPath.hpp"

#include <iostream>
#include <stdexcept>

namespace path = IWXMVM::Components::ExternalPropPath;
namespace fs = std::filesystem;
static void Check(bool passed, const char* label)
{
    if (!passed)
        throw std::runtime_error(label);
}

int main()
{
    // No fixture files are necessary. Missing assets must retain resolvable paths for relinking.
    const auto root = fs::absolute("first location").lexically_normal();
    const auto moved = fs::absolute("moved location").lexically_normal();
    const auto film = fs::path("films") / "take.demo";
    const auto obj = fs::path(u8"assets/décor/small stool.obj");
    const auto reference = path::Store(root / film, root / obj);
    Check(reference == path::Utf8(fs::path("..") / obj), "store relative UTF-8");
    Check(path::Resolve(root / film, reference) == root / obj, "resolve original reference");
    Check(path::Resolve(moved / film, reference) == moved / obj, "move film and asset as a unit");
    Check(path::Resolve({}, reference).empty(), "no film to resolve the reference");
    Check(path::Resolve(root / film, {}).empty(), "legacy map prop has no external path");
    Check(path::Store(root / film, {}).empty(), "no asset reference");
    const auto absolute = path::Store({}, root / obj);
    Check(path::Resolve({}, absolute) == root / obj, "absolute fallback for an unidentified film");
#ifdef _WIN32
    const fs::path other = L"Q:\\props\\stool.obj";
    const auto crossVolume = path::Store(L"R:\\film\\demo.dm_6", other);
    Check(path::Resolve({}, crossVolume) == other, "keep different-volume references absolute");
#endif
    std::cout << "External OBJ path and relocation checks passed\n";
}
