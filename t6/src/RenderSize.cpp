#include "StdInclude.hpp"
#include "RenderSize.hpp"

#include "Addresses.hpp"
#include "D3D11.hpp"
#include "Functions.hpp"
#include "Utilities/HookManager.hpp"

namespace IWXMVM::T6::RenderSize
{
    namespace
    {
        // GfxWindowParms as R_GetWindowSettings fills it: fullscreen at +8, the size at +0x14/+0x18 and +0x1C/+0x20
        constexpr std::uintptr_t WINDOW_FULLSCREEN = 0x8;
        constexpr std::uintptr_t WINDOW_DISPLAY_WIDTH = 0x14, WINDOW_DISPLAY_HEIGHT = 0x18;
        constexpr std::uintptr_t WINDOW_WIDTH = 0x1C, WINDOW_HEIGHT = 0x20;

        std::atomic<std::int32_t> width = 0;
        std::atomic<std::int32_t> height = 0;
        // r_fullscreen before a fullscreen game was windowed for the size (none: left as it was)
        std::optional<std::int32_t> fullscreenBefore;
        std::mutex mutex;

        typedef void(__cdecl * R_GetWindowSettings_t)(std::uint8_t* window);
        R_GetWindowSettings_t R_GetWindowSettings_Trampoline = nullptr;

        void __cdecl R_GetWindowSettings_Hook(std::uint8_t* window)
        {
            R_GetWindowSettings_Trampoline(window);
            const auto w = width.load(), h = height.load();
            if (!window || w <= 0 || h <= 0)
                return;
            LOG_INFO("T6: the renderer starts at {}x{} for the capture (the game's own {}x{})", w, h,
                     *reinterpret_cast<const std::int32_t*>(window + WINDOW_WIDTH),
                     *reinterpret_cast<const std::int32_t*>(window + WINDOW_HEIGHT));
            window[WINDOW_FULLSCREEN] = 0;
            for (const auto at : {WINDOW_WIDTH, WINDOW_DISPLAY_WIDTH})
                *reinterpret_cast<std::int32_t*>(window + at) = w;
            for (const auto at : {WINDOW_HEIGHT, WINDOW_DISPLAY_HEIGHT})
                *reinterpret_cast<std::int32_t*>(window + at) = h;
        }
    }  // namespace

    void Install()
    {
        HookManager::CreateHook(GetGameAddresses().R_GetWindowSettings(),
                                reinterpret_cast<std::uintptr_t>(R_GetWindowSettings_Hook),
                                reinterpret_cast<std::uintptr_t*>(&R_GetWindowSettings_Trampoline));
    }

    bool Set(std::optional<std::pair<std::int32_t, std::int32_t>> size)
    {
        std::lock_guard lock(mutex);
        const auto fullscreen = Functions::FindDvar("r_fullscreen");
        if (size)
        {
            LOG_INFO("T6: rendering at {}x{} for the capture (the renderer restarted)", size->first, size->second);
            width = size->first;
            height = size->second;
            D3D11::SetBufferSizeOverride(size);
            // (fullscreen on a screen that hasn't the size: windowed while it renders at it)
            if (fullscreen && fullscreen->current.integer == 1 && !fullscreenBefore)
            {
                fullscreenBefore = 1;
                Functions::SetDvarNumber("r_fullscreen", 0.0f);
            }
        }
        else
        {
            LOG_INFO("T6: back to the game's own size (the renderer restarted)");
            width = 0;
            height = 0;
            D3D11::SetBufferSizeOverride(std::nullopt);
            if (fullscreenBefore)
            {
                Functions::SetDvarNumber("r_fullscreen", static_cast<float>(*fullscreenBefore));
                fullscreenBefore.reset();
            }
        }
        Functions::Cbuf_AddText("vid_restart");
        return true;
    }
}  // namespace IWXMVM::T6::RenderSize
