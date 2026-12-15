#pragma once
// How a weapon's camo reaches the screen in Black Ops 2. The game does not change the weapon's materials: as it hands an
// object to the renderer (R_AddDObjToScene) it passes a chain of "overrides", entries it filled in the renderer's frame
// data (R_AddImageOverride, R_AddMaterialOverride and the others), and the renderer swaps an image, or a whole material, as
// it draws the object's models. The ray tracer draws the same surfaces from their materials' own textures, so it needs the
// chain to know which surfaces the game draws differently (those take their colour from the game's picture).
// Pure logic with no game or Direct3D in it, so it is tested natively (tests/actors-tests/SceneOverridesTests.cpp).
#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>

namespace IWXMVM::SceneOverrides
{
    // One of the game's overrides, as the ray tracer needs it
    struct Override
    {
        std::uint8_t kind = 0;            // 0: an image replaced by another, 1: a material replaced by another
        std::uint32_t mask = 0;           // the object's models it is for: bit i is its i-th model
        std::uint32_t material = 0;       // kind 0: the one material it is limited to (0: every material)
        std::uint32_t from = 0, to = 0;   // the game's pointers (images, or materials)
    };

    // One entry as the renderer keeps it, 32 bytes, at the offsets its code reads them (t6mpv43.exe 0x728210 for materials,
    // 0x773870 for images): the one before in the chain (a 16-bit index, negative: the chain's start), the kind (0 an image,
    // 1 a material, 2 a constant), the models' mask, the material an image override is limited to, and what is replaced by
    // what. A constant's entry holds a code and four numbers where 'from' and 'to' are.
    struct RawEntry
    {
        std::uint16_t previous;
        std::uint8_t kind, padding;
        std::uint32_t mask, material, from, to;
        std::uint8_t rest[12];
    };
    static_assert(sizeof(RawEntry) == 32);

    constexpr std::uint32_t TABLE_ENTRIES = 1024;   // the renderer's room for them in a frame
    constexpr std::size_t MAX_CHAIN = 64;           // a camo is a handful of entries: a longer chain is not followed

    // The chain a DObj was given, from 'slot' (the last entry added: the 'overrides' argument of R_AddDObjToScene, -1 for none)
    // back to its start. fetch(index, entry) reads the renderer's entry (false: it is not readable, so the chain ends there).
    // Only images and materials are kept: constants change numbers, not what is drawn.
    template <class Fetch>
    void ReadChain(std::int32_t slot, Fetch&& fetch, std::vector<Override>& out)
    {
        out.clear();
        for (std::size_t steps = 0; slot >= 0 && static_cast<std::uint32_t>(slot) < TABLE_ENTRIES && steps < MAX_CHAIN; ++steps)
        {
            RawEntry entry{};
            if (!fetch(static_cast<std::uint32_t>(slot), entry))
                break;
            if (entry.kind <= 1 && entry.mask != 0 && entry.from != 0 && entry.to != 0 && entry.from != entry.to)
                out.push_back({entry.kind, entry.mask, entry.kind == 0 ? entry.material : 0u, entry.from, entry.to});
            slot = static_cast<std::int16_t>(entry.previous);
        }
    }

    // Whether the game draws a surface of the DObj's model number 'model' with something other than its material's own textures:
    // its material is replaced by another, or one of the images of its material is. 'images' are the images the material lists.
    inline bool ChangesSurface(std::span<const Override> overrides, unsigned model, std::uint32_t material,
                               std::span<const std::uint32_t> images)
    {
        // (the renderer's masks have a bit for each of the object's first 16 models)
        if (model >= 16 || material == 0)
            return false;
        const std::uint32_t bit = 1u << model;
        for (const auto& o : overrides)
        {
            if (!(o.mask & bit))
                continue;
            if (o.kind == 1)
            {
                if (o.from == material)
                    return true;
            }
            else if (o.kind == 0 && (o.material == 0 || o.material == material) &&
                     std::find(images.begin(), images.end(), o.from) != images.end())
                return true;
        }
        return false;
    }
}  // namespace IWXMVM::SceneOverrides
