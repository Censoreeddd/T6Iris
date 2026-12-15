#include "StdInclude.hpp"
#include "Test.hpp"

#include <array>
#include <map>

#include "Utilities/SceneOverrides.hpp"

using namespace IWXMVM;
using SceneOverrides::Override;
using SceneOverrides::RawEntry;

namespace
{
    // The renderer's table for a test: entries by index, added the way R_AddImageOverride and the others add them (each points
    // to the one given before it for the same object, -1 for the first)
    struct Table
    {
        std::array<RawEntry, SceneOverrides::TABLE_ENTRIES> entries{};
        std::uint16_t count = 0;

        std::int32_t Add(std::int32_t& slot, std::uint8_t kind, std::uint32_t mask, std::uint32_t material, std::uint32_t from,
                         std::uint32_t to)
        {
            RawEntry entry{};
            entry.previous = static_cast<std::uint16_t>(slot);   // (the 16 bits of the object's last slot: 0xFFFF at the start)
            entry.kind = kind;
            entry.mask = mask;
            entry.material = material;
            entry.from = from;
            entry.to = to;
            entries[count] = entry;
            slot = count++;
            return slot;
        }

        auto Reader()
        {
            return [this](std::uint32_t index, RawEntry& out) {
                if (index >= count)
                    return false;
                out = entries[index];
                return true;
            };
        }
    };

    constexpr std::uint32_t GUN_MATERIAL = 0x1000, OTHER_MATERIAL = 0x2000, CAMO_MATERIAL = 0x3000;
    constexpr std::uint32_t SOLID_BASE = 0xA001, PATTERN_BASE = 0xA002, SOLID_CAMO = 0xB001, PATTERN_CAMO = 0xB002;
}  // namespace

TEST("Overrides: no slot, no chain")
{
    Table table;
    std::vector<Override> out{{1, 1, 0, 5, 6}};
    SceneOverrides::ReadChain(-1, table.Reader(), out);
    CHECK(out.empty());   // (and what was in it is gone)
}

TEST("Overrides: the chain is read from the last entry back to the first")
{
    Table table;
    std::int32_t slot = -1;
    table.Add(slot, 0, 0x6, 0, SOLID_BASE, SOLID_CAMO);
    table.Add(slot, 0, 0x6, 0, PATTERN_BASE, PATTERN_CAMO);
    table.Add(slot, 2, 0x6, 0, 0xB5, 0);   // a constant: not kept
    std::vector<Override> out;
    SceneOverrides::ReadChain(slot, table.Reader(), out);
    CHECK(out.size() == 2);
    CHECK(out[0].from == PATTERN_BASE && out[0].to == PATTERN_CAMO);   // (newest first)
    CHECK(out[1].from == SOLID_BASE && out[1].to == SOLID_CAMO);
    CHECK(out[0].mask == 0x6 && out[0].kind == 0);
}

TEST("Overrides: two objects' chains do not mix")
{
    Table table;
    std::int32_t first = -1, second = -1;
    table.Add(first, 0, 1, 0, SOLID_BASE, SOLID_CAMO);
    table.Add(second, 1, 1, 0, GUN_MATERIAL, CAMO_MATERIAL);
    table.Add(first, 0, 1, 0, PATTERN_BASE, PATTERN_CAMO);
    std::vector<Override> a, b;
    SceneOverrides::ReadChain(first, table.Reader(), a);
    SceneOverrides::ReadChain(second, table.Reader(), b);
    CHECK(a.size() == 2 && a[0].from == PATTERN_BASE && a[1].from == SOLID_BASE);
    CHECK(b.size() == 1 && b[0].kind == 1 && b[0].from == GUN_MATERIAL && b[0].to == CAMO_MATERIAL);
}

TEST("Overrides: a material override has no material restriction, an image override keeps its own")
{
    Table table;
    std::int32_t slot = -1;
    table.Add(slot, 1, 1, 0x77, GUN_MATERIAL, CAMO_MATERIAL);   // (a stray material field on a material entry: ignored)
    table.Add(slot, 0, 1, CAMO_MATERIAL, 0x91, 0x92);
    std::vector<Override> out;
    SceneOverrides::ReadChain(slot, table.Reader(), out);
    CHECK(out.size() == 2);
    CHECK(out[0].kind == 0 && out[0].material == CAMO_MATERIAL);
    CHECK(out[1].kind == 1 && out[1].material == 0);
}

TEST("Overrides: junk is not kept and does not hang the reader")
{
    Table table;
    std::int32_t slot = -1;
    table.Add(slot, 0, 0, 0, SOLID_BASE, SOLID_CAMO);       // no model: not kept
    table.Add(slot, 0, 1, 0, 0, SOLID_CAMO);                // nothing replaced: not kept
    table.Add(slot, 0, 1, 0, SOLID_BASE, 0);                // by nothing: not kept
    table.Add(slot, 0, 1, 0, SOLID_BASE, SOLID_BASE);       // by itself: not kept
    table.Add(slot, 7, 1, 0, SOLID_BASE, SOLID_CAMO);       // an unknown kind: not kept
    table.Add(slot, 0, 1, 0, PATTERN_BASE, PATTERN_CAMO);   // the one that is
    std::vector<Override> out;
    SceneOverrides::ReadChain(slot, table.Reader(), out);
    CHECK(out.size() == 1 && out[0].from == PATTERN_BASE);

    // a chain that points back at itself ends at the limit
    Table loop;
    loop.entries[0] = RawEntry{};
    loop.entries[0].kind = 0; loop.entries[0].mask = 1; loop.entries[0].from = 1; loop.entries[0].to = 2;
    loop.entries[0].previous = 0;
    loop.count = 1;
    std::vector<Override> looped;
    SceneOverrides::ReadChain(0, loop.Reader(), looped);
    CHECK(looped.size() == SceneOverrides::MAX_CHAIN);

    // a slot outside the table, or an entry that cannot be read, ends it
    std::vector<Override> far;
    SceneOverrides::ReadChain(static_cast<std::int32_t>(SceneOverrides::TABLE_ENTRIES), table.Reader(), far);
    CHECK(far.empty());
    SceneOverrides::ReadChain(5, [](std::uint32_t, RawEntry&) { return false; }, far);
    CHECK(far.empty());
}

TEST("Overrides: an image swap marks the surfaces whose material lists that image")
{
    const std::vector<Override> camo{{0, 0x6, 0, SOLID_BASE, SOLID_CAMO}, {0, 0x6, 0, PATTERN_BASE, PATTERN_CAMO}};
    const std::array<std::uint32_t, 4> gun{0x11, 0x12, SOLID_BASE, PATTERN_BASE}, other{0x21, 0x22}, patternOnly{0x31, PATTERN_BASE};
    CHECK(SceneOverrides::ChangesSurface(camo, 1, GUN_MATERIAL, gun));
    CHECK(SceneOverrides::ChangesSurface(camo, 2, GUN_MATERIAL, gun));
    CHECK(SceneOverrides::ChangesSurface(camo, 1, OTHER_MATERIAL, patternOnly));   // (either image is enough)
    CHECK(!SceneOverrides::ChangesSurface(camo, 1, OTHER_MATERIAL, other));        // (a material without the camo's images: its own textures)
    CHECK(!SceneOverrides::ChangesSurface(camo, 0, GUN_MATERIAL, gun));            // (the model the camo is not for: bit 0 is not in 0x6)
    CHECK(!SceneOverrides::ChangesSurface(camo, 3, GUN_MATERIAL, gun));
}

TEST("Overrides: a material swap marks the surfaces of that material only")
{
    const std::vector<Override> gold{{1, 0x1, 0, GUN_MATERIAL, CAMO_MATERIAL}};
    const std::array<std::uint32_t, 1> none{0};
    CHECK(SceneOverrides::ChangesSurface(gold, 0, GUN_MATERIAL, none));
    CHECK(!SceneOverrides::ChangesSurface(gold, 0, OTHER_MATERIAL, none));
    CHECK(!SceneOverrides::ChangesSurface(gold, 1, GUN_MATERIAL, none));   // (another model of the object)
}

TEST("Overrides: an image swap limited to a material marks that material's surfaces only")
{
    const std::vector<Override> kept{{0, 0x1, CAMO_MATERIAL, 0x91, 0x92}};
    const std::array<std::uint32_t, 2> images{0x90, 0x91};
    CHECK(SceneOverrides::ChangesSurface(kept, 0, CAMO_MATERIAL, images));
    CHECK(!SceneOverrides::ChangesSurface(kept, 0, GUN_MATERIAL, images));
}

TEST("Overrides: no overrides, no models past the 16th, no material: nothing changes")
{
    const std::array<std::uint32_t, 1> images{SOLID_BASE};
    CHECK(!SceneOverrides::ChangesSurface({}, 0, GUN_MATERIAL, images));
    const std::vector<Override> everything{{0, 0xFFFFFFFFu, 0, SOLID_BASE, SOLID_CAMO}};
    CHECK(SceneOverrides::ChangesSurface(everything, 15, GUN_MATERIAL, images));
    CHECK(!SceneOverrides::ChangesSurface(everything, 16, GUN_MATERIAL, images));   // (the renderer's masks stop at 16 bits)
    CHECK(!SceneOverrides::ChangesSurface(everything, 0, 0, images));
}

TEST("Overrides: a camo's chain read from a table marks the gun and not the sling")
{
    Table table;
    std::int32_t slot = -1;
    table.Add(slot, 0, 0x2, 0, SOLID_BASE, SOLID_CAMO);
    table.Add(slot, 0, 0x2, 0, PATTERN_BASE, PATTERN_CAMO);
    table.Add(slot, 2, 0x2, 0, 0xB5, 0);
    std::vector<Override> chain;
    SceneOverrides::ReadChain(slot, table.Reader(), chain);
    const std::array<std::uint32_t, 3> gun{1, SOLID_BASE, PATTERN_BASE}, sling{2, 3, 4};
    CHECK(SceneOverrides::ChangesSurface(chain, 1, GUN_MATERIAL, gun));
    CHECK(!SceneOverrides::ChangesSurface(chain, 1, OTHER_MATERIAL, sling));
    CHECK(!SceneOverrides::ChangesSurface(chain, 0, GUN_MATERIAL, gun));   // (the body is model 0, the camo is for model 1)
}
