#include "StdInclude.hpp"
#include "IntroLogo.hpp"

#include "Renderer.hpp"
#include "imgui_internal.h"
#include "Configuration/PreferencesConfiguration.hpp"

namespace IWXMVM::UI::IntroLogo
{
    namespace
    {
        // the pack: "T6LG", the frames' count and rate (12 bytes), then for each frame 16 bytes: its PNG's place and
        // size in the pack and where it goes in the 1920 x 1080 picture (x, y, width, height; the PNG may be smaller:
        // a soft frame is kept at half size)
        struct FrameEntry
        {
            std::uint32_t offset, size;
            std::uint16_t x, y, width, height;
        };
        constexpr float PICTURE_WIDTH = 1920.0f, PICTURE_HEIGHT = 1080.0f;
        constexpr std::size_t ENTRY_BYTES = 16;
        constexpr double MAX_STEP = 0.1;  // seconds, the most a frame moves the animation's clock on
        constexpr int SMOOTH_FRAMES_BEFORE_START = 60;  // frames in a row drawn within MAX_STEP of each other
        constexpr double FADE_OUT = 0.35;    // seconds, when it is skipped

        std::vector<std::uint8_t> pack;
        std::uint32_t frameCount = 0, frameRate = 20;

        enum class State
        {
            Waiting,
            Playing,
            Done,
        } state = State::Waiting;
        double clock = 0.0, startedAt = 0.0, skippedAt = -1.0;
        bool tried = false;
        int smoothFrames = 0;

        struct Shown
        {
            std::uint32_t frame = UINT32_MAX;
            ImTextureID texture = nullptr;
        } shown, next;

        void Release(Shown& slot)
        {
            if (slot.texture)
                Renderer::ReleaseTexture(slot.texture);
            slot = {};
        }

        bool Load()
        {
            HMODULE module = nullptr;
            // (the module this code is in: the plugin, which has the pack, not the game's exe)
            if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                    reinterpret_cast<LPCWSTR>(&Load), &module))
                return false;
            const auto resource = FindResourceW(module, L"T6IRIS_LOGO", reinterpret_cast<LPCWSTR>(RT_RCDATA));
            if (!resource)
                return false;
            const auto loaded = LoadResource(module, resource);
            const auto size = SizeofResource(module, resource);
            if (!loaded || size < 12)
                return false;
            const auto* data = static_cast<const std::uint8_t*>(LockResource(loaded));
            pack.assign(data, data + size);
            if (std::memcmp(pack.data(), "T6LG", 4) != 0)
                return false;
            std::memcpy(&frameCount, pack.data() + 4, 4);
            std::memcpy(&frameRate, pack.data() + 8, 4);
            if (frameCount == 0 || frameRate == 0 || 12 + static_cast<std::size_t>(frameCount) * ENTRY_BYTES > pack.size())
                return false;
            return true;
        }

        FrameEntry Entry(std::uint32_t frame)
        {
            // (read by field, as the packer wrote them)
            FrameEntry entry{};
            const auto* at = pack.data() + 12 + static_cast<std::size_t>(frame) * ENTRY_BYTES;
            std::memcpy(&entry.offset, at, 4);
            std::memcpy(&entry.size, at + 4, 4);
            std::memcpy(&entry.x, at + 8, 2);
            std::memcpy(&entry.y, at + 10, 2);
            std::memcpy(&entry.width, at + 12, 2);
            std::memcpy(&entry.height, at + 14, 2);
            return entry;
        }

        // a frame's picture, made when asked for (an empty frame has none)
        void Make(Shown& slot, std::uint32_t frame)
        {
            if (slot.frame == frame)
                return;
            Release(slot);
            slot.frame = frame;
            const auto entry = Entry(frame);
            if (entry.size == 0 || static_cast<std::size_t>(entry.offset) + entry.size > pack.size())
                return;
            ImVec2 size{};
            try
            {
                slot.texture = Renderer::CreateTextureFromMemory(pack.data() + entry.offset, entry.size, size);
            }
            catch (const std::exception&)
            {
                // (a frame that doesn't load is a gap, and the log says so once)
                static bool told = false;
                if (!std::exchange(told, true))
                    LOG_WARN("The logo animation: frame {} couldn't be loaded", frame);
            }
        }

        bool Skipped()
        {
            const auto& io = ImGui::GetIO();
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right))
                return true;
            for (const auto key : {ImGuiKey_Escape, ImGuiKey_Space, ImGuiKey_Enter, ImGuiKey_F1})
                if (ImGui::IsKeyPressed(key, false))
                    return true;
            return !io.InputQueueCharacters.empty();
        }

        void Finish()
        {
            Release(shown);
            Release(next);
            pack = {};
            state = State::Done;
        }
    }

    bool IsDone()
    {
        return state == State::Done;
    }

    void Draw()
    {
        if (state == State::Done)
            return;
        // (the animation's own clock: a frame the game was slow to draw, while it loads, moves it on by a tenth of a
        // second at most, so no frames are skipped over)
        const auto delta = static_cast<double>(ImGui::GetIO().DeltaTime);
        clock += std::min(delta, MAX_STEP);
        const auto now = clock;
        if (state == State::Waiting)
        {
            if (!tried)
            {
                // (once: its pack is read from the plugin's resources, and kept while it plays)
                tried = true;
                if (!PreferencesConfiguration::Get().showIntroLogo || !Load())
                {
                    state = State::Done;
                    return;
                }
            }
            // it starts once the game draws steadily, which it doesn't while it loads
            smoothFrames = delta < MAX_STEP ? smoothFrames + 1 : 0;
            if (smoothFrames < SMOOTH_FRAMES_BEFORE_START)
                return;
            state = State::Playing;
            startedAt = now;
            LOG_INFO("The logo animation: {} frames at {} fps", frameCount, frameRate);
        }

        const auto elapsed = now - startedAt;
        const auto frame = static_cast<std::uint32_t>(std::max(elapsed, 0.0) * frameRate);
        if (frame >= frameCount)
        {
            Finish();
            return;
        }
        if (skippedAt < 0.0 && elapsed > 0.15 && Skipped())
            skippedAt = now;
        float fade = 1.0f;
        if (skippedAt >= 0.0)
        {
            fade = 1.0f - static_cast<float>((now - skippedAt) / FADE_OUT);
            if (fade <= 0.0f)
            {
                Finish();
                return;
            }
        }

        Make(shown, frame);
        // (the next one ready a frame before it is shown, so the PNG's decoding isn't in the frame that needs it)
        if (frame + 1 < frameCount)
            Make(next, frame + 1);

        auto* draw = ImGui::GetForegroundDrawList(ImGui::GetMainViewport());
        const auto display = ImGui::GetIO().DisplaySize;
        // the picture's whole frame fitted to the window
        const auto scale = std::min(display.x / PICTURE_WIDTH, display.y / PICTURE_HEIGHT);
        const ImVec2 origin((display.x - PICTURE_WIDTH * scale) / 2, (display.y - PICTURE_HEIGHT * scale) / 2);
        // a dim behind it, in and out with the animation: enough to read the lettering over a bright picture
        const float dim = std::min(1.0f, static_cast<float>(elapsed / 0.3)) * fade *
                          (frame + 4 >= frameCount ? static_cast<float>(frameCount - frame) / 4.0f : 1.0f);
        draw->AddRectFilled(ImVec2(0, 0), display, IM_COL32(0, 0, 0, static_cast<int>(150.0f * dim)));
        if (shown.texture)
        {
            const auto entry = Entry(frame);
            const ImVec2 from(origin.x + entry.x * scale, origin.y + entry.y * scale);
            const ImVec2 to(from.x + entry.width * scale, from.y + entry.height * scale);
            draw->AddImage(shown.texture, from, to, ImVec2(0, 0), ImVec2(1, 1),
                           IM_COL32(255, 255, 255, static_cast<int>(255.0f * std::clamp(fade, 0.0f, 1.0f))));
        }
    }
}
