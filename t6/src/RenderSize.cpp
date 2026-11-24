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
        std::mutex mutex;

        typedef void(__cdecl * R_GetWindowSettings_t)(std::uint8_t* window);
        R_GetWindowSettings_t R_GetWindowSettings_Trampoline = nullptr;

        void __cdecl R_GetWindowSettings_Hook(std::uint8_t* window)
        {
            R_GetWindowSettings_Trampoline(window);
            const auto w = width.load(), h = height.load();
            if (!window || w <= 0 || h <= 0)
                return;
            LOG_DEBUG("T6: the renderer's size {}x{} for the capture (the game's own {}x{})", w, h,
                      *reinterpret_cast<const std::int32_t*>(window + WINDOW_WIDTH),
                      *reinterpret_cast<const std::int32_t*>(window + WINDOW_HEIGHT));
            window[WINDOW_FULLSCREEN] = 0;
            for (const auto at : {WINDOW_WIDTH, WINDOW_DISPLAY_WIDTH})
                *reinterpret_cast<std::int32_t*>(window + at) = w;
            for (const auto at : {WINDOW_HEIGHT, WINDOW_DISPLAY_HEIGHT})
                *reinterpret_cast<std::int32_t*>(window + at) = h;
        }

        // vidConfig's aspect ratios: the window's (the game's own only 4:3, 16:10 or 16:9: a 21:9 size drew stretched)
        // and the scene's pixels'
        constexpr std::uintptr_t VIDCONFIG_ASPECT = 0x28, VIDCONFIG_PIXEL_ASPECT = 0x2C;

        typedef void(__cdecl * R_AfterResize_t)();
        R_AfterResize_t R_AfterResize_Trampoline = nullptr;

        // (the size's own aspect ratio, square pixels, before the client copies the vidConfig: the picture as wide as
        // the size, not stretched)
        void __cdecl R_AfterResize_Hook()
        {
            R_AfterResize_Trampoline();
            const auto w = width.load(), h = height.load();
            if (w <= 0 || h <= 0)
                return;
            const auto aspect = static_cast<float>(w) / static_cast<float>(h);
            for (const auto config : {GetGameAddresses().rendererVidConfig(), GetGameAddresses().clientVidConfig()})
            {
                const auto was = *reinterpret_cast<const float*>(config + VIDCONFIG_ASPECT);
                *reinterpret_cast<float*>(config + VIDCONFIG_ASPECT) = aspect;
                *reinterpret_cast<float*>(config + VIDCONFIG_PIXEL_ASPECT) = 1.0f;
                if (config == GetGameAddresses().rendererVidConfig())
                    LOG_DEBUG("T6: the picture's aspect ratio {:.4f} for {}x{} (the game's own {:.4f})", aspect, w, h,
                              was);
            }
        }
    }  // namespace

    void Install()
    {
        HookManager::CreateHook(GetGameAddresses().R_AfterResize(), reinterpret_cast<std::uintptr_t>(R_AfterResize_Hook),
                                reinterpret_cast<std::uintptr_t*>(&R_AfterResize_Trampoline));
        HookManager::CreateHook(GetGameAddresses().R_GetWindowSettings(),
                                reinterpret_cast<std::uintptr_t>(R_GetWindowSettings_Hook),
                                reinterpret_cast<std::uintptr_t*>(&R_GetWindowSettings_Trampoline));
    }

    bool Set(std::optional<std::pair<std::int32_t, std::int32_t>> size)
    {
        std::lock_guard lock(mutex);
        const auto fullscreen = Functions::FindDvar("r_fullscreen");
        if (size && fullscreen && fullscreen->current.integer == 1)
        {
            LOG_ERROR("T6: can't render at {}x{} in fullscreen: set the game to windowed or borderless "
                      "(r_fullscreen 0 or 2) first",
                      size->first, size->second);
            return false;
        }
        if (size)
            LOG_INFO("T6: rendering at {}x{} for the capture (the renderer's buffers resized)", size->first,
                     size->second);
        else
            LOG_INFO("T6: back to the game's own size (the renderer's buffers resized)");
        width = size ? size->first : 0;
        height = size ? size->second : 0;
        D3D11::SetBufferSizeOverride(size);
        // (the game's own "the size changed": its main thread has the renderer resize at its next screen update)
        *reinterpret_cast<volatile std::uint8_t*>(GetGameAddresses().rendererResized()) = 1;
        return true;
    }
}  // namespace IWXMVM::T6::RenderSize
