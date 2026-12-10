#include "StdInclude.hpp"
#include "AddressSpaceLogic.hpp"

namespace IWXMVM::Components::AddressSpaceLogic
{
    bool IsShort(const AddressSpace& space, std::uint64_t freeFloor)
    {
        return space.free < freeFloor || space.largest < freeFloor / 2;
    }

    std::string Describe(const AddressSpace& space)
    {
        return std::format("{} MB free, the largest block {} MB", space.free >> 20, space.largest >> 20);
    }

    bool ShouldNoteNearlyOut(NearlyOutNote& note, std::optional<std::uint64_t> largestBlock, std::uint64_t now)
    {
        if (!largestBlock)
            return false;
        if (*largestBlock >= RECOVERED_BLOCK)
        {
            note = {};
            return false;
        }
        // (between the two lines nothing changes: low stays low, and what isn't low yet isn't)
        if (*largestBlock >= NEARLY_OUT_BLOCK)
            return false;
        if (note.low && note.shownAt && now - *note.shownAt < NEARLY_OUT_REPEAT_MS)
            return false;
        note.low = true;
        note.shownAt = now;
        return true;
    }

    std::string DescribeNearlyOut(std::uint64_t largestBlock)
    {
        return std::format("The game is nearly out of memory (its largest free piece is {} MB). Save your work and "
                           "restart the game: it may crash",
                           largestBlock >> 20);
    }

    RenderNeed GetRenderNeed(std::int32_t width, std::int32_t height, std::uint32_t effects)
    {
        if (effects < HEAVY_EFFECTS || width <= 0 || height <= 0)
            return {};
        const auto pixels = static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height);
        return {.free = pixels * RENDER_FREE_PER_PIXEL, .largest = pixels * RENDER_BLOCK_PER_PIXEL};
    }

    bool IsShortForRender(const AddressSpace& space, const RenderNeed& need)
    {
        return !need.None() && (space.free < need.free || space.largest < need.largest);
    }

    bool IsLive(const std::optional<Warning>& warned, std::uint64_t now)
    {
        return warned && now >= warned->at && now - warned->at <= CONFIRM_WITHIN_MS;
    }

    bool Confirms(const std::optional<Warning>& warned, std::int32_t width, std::int32_t height, std::uint64_t now)
    {
        return IsLive(warned, now) && warned->width == width && warned->height == height &&
               now - warned->at >= CONFIRM_AFTER_MS;
    }

    Warning Warn(const std::optional<Warning>& warned, std::int32_t width, std::int32_t height, std::uint64_t now)
    {
        if (IsLive(warned, now) && warned->width == width && warned->height == height)
            return *warned;
        return {.width = width, .height = height, .at = now};
    }

    std::string DescribeHeldBack(std::int32_t width, std::int32_t height, std::uint32_t effects, const AddressSpace& space,
                                 const RenderNeed& need)
    {
        return std::format(
            "The game would most likely crash rendering at {}x{} with {} ReShade effects loaded: ReShade makes all of "
            "them again at that size, which takes about {} MB of the game's free memory ({} MB in one piece), and the "
            "game has {} MB ({} MB in one piece).\n"
            "To fix it: in ReShade's menu (Home), Settings, General, tick \"Load only enabled effects\".\n"
            "To try anyway: press the button again.",
            width, height, effects, need.free >> 20, need.largest >> 20, space.free >> 20, space.largest >> 20);
    }
}  // namespace IWXMVM::Components::AddressSpaceLogic
