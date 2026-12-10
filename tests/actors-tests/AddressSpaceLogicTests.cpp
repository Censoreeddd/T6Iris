#include "StdInclude.hpp"
#include "Test.hpp"

#include "Components/AddressSpaceLogic.hpp"

using namespace IWXMVM::Components;

// The game's address space and when it counts as short

namespace
{
    constexpr std::uint64_t MB = 1ull << 20;
}

TEST("address space: short below 512 MB free or a largest block below 256 MB, not at a fresh game's")
{
    // a fresh game, and the end of the 52-scenario batch
    CHECK(!AddressSpaceLogic::IsShort({1524 * MB, 1452 * MB}));
    CHECK(AddressSpaceLogic::IsShort({425 * MB, 325 * MB}));
    // the floors themselves are not short
    CHECK(!AddressSpaceLogic::IsShort({512 * MB, 256 * MB}));
    CHECK(AddressSpaceLogic::IsShort({511 * MB, 400 * MB}));
    // plenty free in pieces: what a load or a heap's growth needs in one piece is gone
    CHECK(AddressSpaceLogic::IsShort({900 * MB, 255 * MB}));
    // another floor (the harness's)
    CHECK(AddressSpaceLogic::IsShort({1524 * MB, 1452 * MB}, 4000 * MB));
    CHECK(!AddressSpaceLogic::IsShort({425 * MB, 325 * MB}, 128 * MB));
}

TEST("address space: described in whole MB")
{
    CHECK(AddressSpaceLogic::Describe({425 * MB + 7, 325 * MB}) == "425 MB free, the largest block 325 MB");
}

// The note that the game is nearly out of memory: its largest free block below 40 MB

TEST("nearly out of memory: noted as the largest block falls below 40 MB, again only after a minute while it stays")
{
    AddressSpaceLogic::NearlyOutNote note;
    // nothing measured yet, a fresh game's block, and the line itself (not below it)
    CHECK(!AddressSpaceLogic::ShouldNoteNearlyOut(note, std::nullopt, 1000));
    CHECK(!AddressSpaceLogic::ShouldNoteNearlyOut(note, 1019 * MB, 2000));
    CHECK(!AddressSpaceLogic::ShouldNoteNearlyOut(note, 40 * MB, 3000));
    // below it: noted once
    CHECK(AddressSpaceLogic::ShouldNoteNearlyOut(note, 12 * MB, 4000));
    CHECK(!AddressSpaceLogic::ShouldNoteNearlyOut(note, 12 * MB, 9000));
    CHECK(!AddressSpaceLogic::ShouldNoteNearlyOut(note, 30 * MB, 63999));
    // still there a minute after the note: again, and then a minute again
    CHECK(AddressSpaceLogic::ShouldNoteNearlyOut(note, 12 * MB, 64000));
    CHECK(!AddressSpaceLogic::ShouldNoteNearlyOut(note, 12 * MB, 70000));
    CHECK(AddressSpaceLogic::ShouldNoteNearlyOut(note, 12 * MB, 124000));
}

TEST("nearly out of memory: a block that hovers at the line isn't noted again, one that has recovered is")
{
    AddressSpaceLogic::NearlyOutNote note;
    CHECK(AddressSpaceLogic::ShouldNoteNearlyOut(note, 30 * MB, 1000));
    // up past the line but not over the recovered one, and down again: the same fall
    CHECK(!AddressSpaceLogic::ShouldNoteNearlyOut(note, 41 * MB, 2000));
    CHECK(!AddressSpaceLogic::ShouldNoteNearlyOut(note, 39 * MB, 3000));
    CHECK(!AddressSpaceLogic::ShouldNoteNearlyOut(note, 63 * MB, 4000));
    CHECK(!AddressSpaceLogic::ShouldNoteNearlyOut(note, 20 * MB, 5000));
    // over the recovered line: the next fall is a new one, noted at once
    CHECK(!AddressSpaceLogic::ShouldNoteNearlyOut(note, 64 * MB, 6000));
    CHECK(AddressSpaceLogic::ShouldNoteNearlyOut(note, 10 * MB, 7000));
    // a moment with nothing measured changes nothing
    CHECK(!AddressSpaceLogic::ShouldNoteNearlyOut(note, std::nullopt, 8000));
    CHECK(!AddressSpaceLogic::ShouldNoteNearlyOut(note, 10 * MB, 9000));
}

TEST("nearly out of memory: the note gives the largest piece in whole MB and says to restart")
{
    const auto text = AddressSpaceLogic::DescribeNearlyOut(12 * MB + 700000);
    CHECK(text.find("12 MB") != std::string::npos);
    CHECK(text.find("restart") != std::string::npos);
}

// A capture at another size has ReShade make its effects again (see AddressSpaceLogic::GetRenderNeed)

namespace
{
    constexpr std::int32_t W1080 = 1920, H1080 = 1080;
    constexpr std::int32_t W2K = 2560, H2K = 1440;
    constexpr std::int32_t W4K = 3840, H4K = 2160;
    constexpr std::uint32_t FULL_FOLDER = 1044;  // the effects of a full ReShade folder, as the log showed

    bool Short(std::int32_t w, std::int32_t h, std::uint32_t effects, std::uint64_t freeMB, std::uint64_t largestMB)
    {
        return AddressSpaceLogic::IsShortForRender({freeMB * MB, largestMB * MB},
                                                   AddressSpaceLogic::GetRenderNeed(w, h, effects));
    }
}  // namespace

TEST("render size: no need with few effects loaded, a need that grows with the pixels with many")
{
    CHECK(AddressSpaceLogic::GetRenderNeed(W4K, H4K, 0).None());
    CHECK(AddressSpaceLogic::GetRenderNeed(W4K, H4K, 3).None());
    CHECK(AddressSpaceLogic::GetRenderNeed(W4K, H4K, AddressSpaceLogic::HEAVY_EFFECTS - 1).None());
    CHECK(!AddressSpaceLogic::GetRenderNeed(W4K, H4K, AddressSpaceLogic::HEAVY_EFFECTS).None());
    // no size, no need
    CHECK(AddressSpaceLogic::GetRenderNeed(0, H4K, FULL_FOLDER).None());
    CHECK(AddressSpaceLogic::GetRenderNeed(W4K, -1, FULL_FOLDER).None());

    const auto p1080 = AddressSpaceLogic::GetRenderNeed(W1080, H1080, FULL_FOLDER);
    const auto p2k = AddressSpaceLogic::GetRenderNeed(W2K, H2K, FULL_FOLDER);
    const auto p4k = AddressSpaceLogic::GetRenderNeed(W4K, H4K, FULL_FOLDER);
    CHECK(p1080.free < p2k.free && p2k.free < p4k.free);
    CHECK(p1080.largest < p2k.largest && p2k.largest < p4k.largest);
    CHECK(p2k.free == 2560ull * 1440 * AddressSpaceLogic::RENDER_FREE_PER_PIXEL);
    CHECK(p4k.largest == 3840ull * 2160 * AddressSpaceLogic::RENDER_BLOCK_PER_PIXEL);
    // the same however many effects past the heavy ones
    CHECK(AddressSpaceLogic::GetRenderNeed(W2K, H2K, 65).free == p2k.free);
    // (a 32 bit int's product of a big size doesn't wrap)
    CHECK(AddressSpaceLogic::GetRenderNeed(65536, 65536, FULL_FOLDER).free == 65536ull * 65536 * AddressSpaceLogic::RENDER_FREE_PER_PIXEL);
}

TEST("render size: short for what the log showed crashing, not for what has the room")
{
    // the 2,560 x 1,440 capture that died in ReShade's bad allocation: 293 MB free, the largest block 77 MB
    CHECK(Short(W2K, H2K, FULL_FOLDER, 293, 77));
    // the 3,840 x 2,160 one that ran out of the address space as the effects compiled: 164 MB free, 99 MB in a piece
    CHECK(Short(W4K, H4K, FULL_FOLDER, 164, 99));
    // a fresh game's, which 4K was fine in (1,545 MB free, a block of 1,019)
    CHECK(!Short(W4K, H4K, FULL_FOLDER, 1545, 1019));
    CHECK(!Short(W2K, H2K, FULL_FOLDER, 1545, 1019));
    // room enough for 2K with the film loaded (322 MB free, the largest block 156): not held back
    CHECK(!Short(W2K, H2K, FULL_FOLDER, 322, 156));
    // the free space of 2K but not its piece (the log's blocks of 99 and 102 MB were what a 4K one had to make do with)
    CHECK(Short(W2K, H2K, FULL_FOLDER, 322, 99));
    // 1080p wanted little: every state the log showed has it
    for (const auto& [freeMB, largestMB] : std::vector<std::pair<std::uint64_t, std::uint64_t>>{
             {164, 99}, {182, 102}, {184, 79}, {293, 77}, {383, 219}})
        CHECK(!Short(W1080, H1080, FULL_FOLDER, freeMB, largestMB));
    // few effects (Load only enabled effects: 3 of them): nothing to check, whatever is left
    CHECK(!Short(W4K, H4K, 3, 35, 9));
}

TEST("render size: short when either the free space or its largest block is, at the very number")
{
    const auto need = AddressSpaceLogic::GetRenderNeed(W2K, H2K, FULL_FOLDER);
    CHECK(!AddressSpaceLogic::IsShortForRender({need.free, need.largest}, need));
    CHECK(AddressSpaceLogic::IsShortForRender({need.free - 1, need.largest}, need));
    CHECK(AddressSpaceLogic::IsShortForRender({need.free, need.largest - 1}, need));
    // plenty free in pieces too small, or one big piece and little else
    CHECK(AddressSpaceLogic::IsShortForRender({need.free * 4, need.largest - 1}, need));
    CHECK(AddressSpaceLogic::IsShortForRender({need.free - 1, need.largest * 4}, need));
    // no need is never short
    CHECK(!AddressSpaceLogic::IsShortForRender({0, 0}, {}));
}

TEST("render size: the press after a warning goes ahead, once a moment has passed and not long after")
{
    using Warned = std::optional<AddressSpaceLogic::Warning>;
    const Warned none;
    CHECK(!AddressSpaceLogic::Confirms(none, W2K, H2K, 5000));
    CHECK(!AddressSpaceLogic::IsLive(none, 5000));

    const Warned warned = AddressSpaceLogic::Warn(none, W2K, H2K, 10000);
    CHECK(warned->width == W2K && warned->height == H2K && warned->at == 10000);
    CHECK(AddressSpaceLogic::IsLive(warned, 10000));
    // the second click of a double click isn't it
    CHECK(!AddressSpaceLogic::Confirms(warned, W2K, H2K, 10000));
    CHECK(!AddressSpaceLogic::Confirms(warned, W2K, H2K, 10000 + AddressSpaceLogic::CONFIRM_AFTER_MS - 1));
    CHECK(AddressSpaceLogic::Confirms(warned, W2K, H2K, 10000 + AddressSpaceLogic::CONFIRM_AFTER_MS));
    CHECK(AddressSpaceLogic::Confirms(warned, W2K, H2K, 10000 + AddressSpaceLogic::CONFIRM_WITHIN_MS));
    CHECK(!AddressSpaceLogic::Confirms(warned, W2K, H2K, 10000 + AddressSpaceLogic::CONFIRM_WITHIN_MS + 1));
    CHECK(!AddressSpaceLogic::IsLive(warned, 10000 + AddressSpaceLogic::CONFIRM_WITHIN_MS + 1));
    // another size is not what was warned of
    CHECK(!AddressSpaceLogic::Confirms(warned, W4K, H4K, 20000));
    CHECK(!AddressSpaceLogic::Confirms(warned, H2K, W2K, 20000));
    // nor one that has the width or the height alone of it
    CHECK(!AddressSpaceLogic::Confirms(warned, W2K, H1080, 20000));
    CHECK(!AddressSpaceLogic::Confirms(warned, W1080, H2K, 20000));
    // (a clock that went back is no warning, and doesn't wrap)
    CHECK(!AddressSpaceLogic::IsLive(warned, 9999));
    CHECK(!AddressSpaceLogic::Confirms(warned, W2K, H2K, 9999));
}

TEST("render size: a press held back again keeps the warning's time, another size or an old one makes a new warning")
{
    using Warned = std::optional<AddressSpaceLogic::Warning>;
    const Warned first = AddressSpaceLogic::Warn(std::nullopt, W2K, H2K, 10000);
    // pressed again too soon: held back again, and the time it counts from stays, so a press a moment later goes ahead
    const Warned again = AddressSpaceLogic::Warn(first, W2K, H2K, 10600);
    CHECK(again->at == 10000);
    CHECK(AddressSpaceLogic::Confirms(again, W2K, H2K, 11600));
    // 4K after 2K: its own warning
    const Warned other = AddressSpaceLogic::Warn(first, W4K, H4K, 10600);
    CHECK(other->width == W4K && other->at == 10600);
    CHECK(!AddressSpaceLogic::Confirms(other, W4K, H4K, 11000));
    CHECK(!AddressSpaceLogic::Confirms(other, W2K, H2K, 12100));
    // an old one has lapsed: held back again from the new time
    const auto lapsed = 10000 + AddressSpaceLogic::CONFIRM_WITHIN_MS + 1;
    const Warned renewed = AddressSpaceLogic::Warn(first, W2K, H2K, lapsed);
    CHECK(renewed->at == lapsed);
    CHECK(!AddressSpaceLogic::Confirms(renewed, W2K, H2K, lapsed));
}

TEST("render size: what the person is told has the size, the effects, the memory and what to do")
{
    const AddressSpaceLogic::AddressSpace space{293 * MB, 77 * MB};
    const auto need = AddressSpaceLogic::GetRenderNeed(W2K, H2K, FULL_FOLDER);
    const auto text = AddressSpaceLogic::DescribeHeldBack(W2K, H2K, FULL_FOLDER, space, need);
    CHECK(text.find("2560x1440") != std::string::npos);
    CHECK(text.find("1044 ReShade effects") != std::string::npos);
    // 2,560 x 1,440 x 60 bytes is 210 MB, x 32 is 112 MB; what the game has is said in the same way
    CHECK(text.find("about 210 MB of the game's free memory (112 MB in one piece)") != std::string::npos);
    CHECK(text.find("the game has 293 MB (77 MB in one piece)") != std::string::npos);
    CHECK(text.find("tick \"Load only enabled effects\"") != std::string::npos);
    CHECK(text.find("press the button again") != std::string::npos);
}
