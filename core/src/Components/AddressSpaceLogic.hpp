#pragma once
#include <cstdint>
#include <optional>
#include <string>

namespace IWXMVM::Components::AddressSpaceLogic
{
    // The game's 32-bit address space. The game's own steps take tens of MB of it
    // at a time and never give them back (the process's heap keeps the size of its peaks): a level's load 25 to 80 MB,
    // a restart of the renderer up to 46. In one long game of maps, characters and captures it fell from 1,524 MB free
    // to 425.
    struct AddressSpace
    {
        std::uint64_t free = 0;     // in all
        std::uint64_t largest = 0;  // the largest free block
    };

    // Below this much free, or a largest block below half of it, the space is short: what the mod keeps that nothing
    // needs (character zones no actor uses) goes.
    inline constexpr std::uint64_t FREE_FLOOR = 512ull << 20;

    bool IsShort(const AddressSpace& space, std::uint64_t freeFloor = FREE_FLOOR);

    // "425 MB free, the largest block 325 MB"
    std::string Describe(const AddressSpace& space);

    // ---- the note that the game is nearly out of memory ----
    // With the largest free block of the address space this small, what wants a piece of that size fails: a big image,
    // a heap's growth, a capture's frame. The game then ends or goes on without what it couldn't make (one crash was a
    // Map that wanted 12 MB, with 132 MB free in pieces). The note says so as the block falls below NEARLY_OUT_BLOCK,
    // again every NEARLY_OUT_REPEAT_MS while it stays there, and anew once it has been over RECOVERED_BLOCK (a good deal
    // above, so a block that hovers at the line doesn't note it again and again).
    inline constexpr std::uint64_t NEARLY_OUT_BLOCK = 40ull << 20;
    inline constexpr std::uint64_t RECOVERED_BLOCK = 64ull << 20;
    inline constexpr std::uint64_t NEARLY_OUT_REPEAT_MS = 60000;

    struct NearlyOutNote
    {
        bool low = false;  // the block fell below NEARLY_OUT_BLOCK and hasn't been over RECOVERED_BLOCK since
        std::optional<std::uint64_t> shownAt;
    };

    // Whether to show the note now: the largest free block as the game last measured it (none before it has, or in a
    // game that doesn't) and now in milliseconds
    bool ShouldNoteNearlyOut(NearlyOutNote& note, std::optional<std::uint64_t> largestBlock, std::uint64_t now);

    // What the note says
    std::string DescribeNearlyOut(std::uint64_t largestBlock);

    // ---- a capture's render size ----
    // A capture that renders at another size than the window's (2K, 4K) has ReShade make all its effects again at that
    // size: each is compiled at it (none is in ReShade's cache at a size it hasn't had), on a thread for each core of the
    // PC, and its textures and shaders made. With a full ReShade folder loaded ("Load only enabled effects" off: 1,044
    // effects) that wants more of the game's address space than a game with its models and animations has left. A 2,560
    // x 1,440 render with 293 MB free (77 MB in one piece) died in ReShade's bad allocation as the load ended; a 3,840
    // x 2,160 one with 164 MB free ran out of it while the effects compiled. The check is for those: it holds the
    // capture back, saying why, and the next press of the button goes ahead anyway.

    // ReShade with this many effects loaded or more is what takes the memory (a few effects don't)
    inline constexpr std::uint32_t HEAVY_EFFECTS = 64;
    // what a render at a size wants, for each pixel of it: of the address space in all, and in one piece (what its
    // largest textures and arrays are made of: the capture's own frames too)
    inline constexpr std::uint64_t RENDER_FREE_PER_PIXEL = 60;
    inline constexpr std::uint64_t RENDER_BLOCK_PER_PIXEL = 32;

    struct RenderNeed
    {
        std::uint64_t free = 0;
        std::uint64_t largest = 0;

        // none: ReShade has too few effects loaded to make the check worth it
        bool None() const
        {
            return free == 0 && largest == 0;
        }
    };

    // What a render at width x height wants with ReShade's `effects` loaded (none below HEAVY_EFFECTS)
    RenderNeed GetRenderNeed(std::int32_t width, std::int32_t height, std::uint32_t effects);
    // Whether the address space is short of it (no need is never short)
    bool IsShortForRender(const AddressSpace& space, const RenderNeed& need);

    // The capture that was held back: its size and when (ms of the clock), for the next press to go ahead. It goes ahead
    // once a moment has passed (not the second click of a double click) and not long after.
    struct Warning
    {
        std::int32_t width = 0;
        std::int32_t height = 0;
        std::uint64_t at = 0;
    };
    inline constexpr std::uint64_t CONFIRM_AFTER_MS = 1500;
    inline constexpr std::uint64_t CONFIRM_WITHIN_MS = 120000;

    // Whether a press for this size at `now` is the one after a warning of it
    bool Confirms(const std::optional<Warning>& warned, std::int32_t width, std::int32_t height, std::uint64_t now);
    // The warning once this size is held back at `now`: the one before's if it is of the same size and still counts (so
    // a press too soon after it doesn't push the time on), else a new one
    Warning Warn(const std::optional<Warning>& warned, std::int32_t width, std::int32_t height, std::uint64_t now);
    // Whether the warning is still to be shown (and counts for a press to go ahead)
    bool IsLive(const std::optional<Warning>& warned, std::uint64_t now);

    // What to tell the person: why the capture was held back, and what to do, in lines
    std::string DescribeHeldBack(std::int32_t width, std::int32_t height, std::uint32_t effects, const AddressSpace& space,
                                 const RenderNeed& need);
}  // namespace IWXMVM::Components::AddressSpaceLogic
