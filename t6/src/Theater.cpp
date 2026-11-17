#include "StdInclude.hpp"
#include "Theater.hpp"

#include "Addresses.hpp"
#include "Events.hpp"
#include "Functions.hpp"
#include "Structures.hpp"
#include "Components/Playback.hpp"
#include "Utilities/Inflate.hpp"

namespace IWXMVM::T6::Theater
{
    namespace
    {
        constexpr std::int32_t DEMO_STATE_PLAYING = 2;
        constexpr std::uintptr_t CG_TIME = 0x58;
        constexpr std::size_t FILM_NAME_SIZE = 256;

        template <typename T>
        T ReadGlobal(std::uintptr_t address)
        {
            return *reinterpret_cast<const volatile T*>(address);
        }

        std::uintptr_t GetCg()
        {
            return ReadGlobal<std::uintptr_t>(GetGameAddresses().cgPointer());
        }

        std::filesystem::path GetFilmFolder()
        {
            char exePath[MAX_PATH]{};
            GetModuleFileNameA(nullptr, exePath, MAX_PATH);
            return std::filesystem::path(exePath).parent_path() / "Plugins" / "OpenNetStorage" / "Cloud" / "FILM_MP";
        }

        // the film's times, read once per file
        std::mutex timesMutex;
        std::filesystem::path timesPath;
        std::optional<FilmTimes> times;

        bool wasPlaying = false;
        // demo_pause as it was last seen, to tell which side changed it
        bool lastGamePause = false;
    }  // namespace

    bool IsFilmPlaying()
    {
        const auto& addresses = GetGameAddresses();
        return ReadGlobal<std::int32_t>(addresses.demoState()) == DEMO_STATE_PLAYING &&
               ReadGlobal<std::uintptr_t>(addresses.theater()) != 0 && GetCg() != 0;
    }

    std::int32_t GetFilmTime()
    {
        if (!IsFilmPlaying())
            return 0;
        return ReadGlobal<std::int32_t>(GetCg() + CG_TIME);
    }

    std::string GetFilmName()
    {
        const auto buffer = reinterpret_cast<const char*>(GetGameAddresses().filmName());
        std::string name(buffer, strnlen(buffer, FILM_NAME_SIZE));
        if (name.size() > 5 && _stricmp(name.c_str() + name.size() - 5, ".demo") == 0)
            name.resize(name.size() - 5);
        return name;
    }

    std::filesystem::path GetFilmPath()
    {
        const auto name = GetFilmName();
        if (name.empty())
            return {};
        auto path = GetFilmFolder() / (name + ".demo");
        std::error_code error;
        return std::filesystem::exists(path, error) ? path : std::filesystem::path{};
    }

    std::optional<FilmTimes> ReadFilmTimes(const std::filesystem::path& path)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file)
            return std::nullopt;
        const std::vector<std::uint8_t> data((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());

        // chunks of u32 compressed size, u32 size, then a bare deflate stream; the last whole one is the metadata
        std::size_t offset = 0;
        std::optional<std::pair<std::size_t, std::uint32_t>> last;
        while (offset + 8 <= data.size())
        {
            std::uint32_t compressed = 0, size = 0;
            std::memcpy(&compressed, data.data() + offset, 4);
            std::memcpy(&size, data.data() + offset + 4, 4);
            if (compressed == 0 || offset + 8 + compressed > data.size())
                break;
            last = {offset + 8, compressed};
            offset += 8 + compressed;
        }
        if (!last)
            return std::nullopt;

        std::uint32_t size = 0;
        std::memcpy(&size, data.data() + last->first - 4, 4);
        const auto metadata = Inflate::Raw(std::span(data.data() + last->first, last->second), size);
        if (!metadata || metadata->size() < 12)
            return std::nullopt;

        std::int32_t start = 0, end = 0;
        std::memcpy(&start, metadata->data() + 4, 4);
        std::memcpy(&end, metadata->data() + 8, 4);
        if (start < 0 || end <= start)
            return std::nullopt;
        return FilmTimes{start, end};
    }

    std::optional<FilmTimes> GetFilmTimes()
    {
        const auto path = GetFilmPath();
        std::lock_guard lock(timesMutex);
        if (path != timesPath)
        {
            timesPath = path;
            times = path.empty() ? std::nullopt : ReadFilmTimes(path);
            if (times)
                LOG_INFO("T6: film {} runs from {} to {} ms", path.filename().string(), times->start, times->end);
            else if (!path.empty())
                LOG_WARN("T6: couldn't read the start and end of {}", path.string());
        }
        return times;
    }

    void OnFrame()
    {
        const bool playing = IsFilmPlaying();
        if (playing != wasPlaying)
        {
            wasPlaying = playing;
            if (playing)
            {
                LOG_INFO("T6: film '{}' started (file: {})", GetFilmName(), GetFilmPath().string());
                // the theater has loaded it by now, so both at once
                Events::Invoke(EventType::PreDemoLoad);
                Events::Invoke(EventType::PostDemoLoad);
                const auto demo_pause = Functions::FindDvar("demo_pause");
                lastGamePause = demo_pause && demo_pause->current.enabled;
                if (Components::Playback::IsPaused() != lastGamePause)
                    Components::Playback::TogglePaused();
            }
            else
            {
                LOG_INFO("T6: film stopped");
            }
        }
        if (!playing)
            return;

        const auto demo_pause = Functions::FindDvar("demo_pause");
        if (!demo_pause || demo_pause->type != Structures::DVAR_TYPE_BOOL)
            return;

        const bool gamePause = demo_pause->current.enabled;
        const bool editorPause = Components::Playback::IsPaused();
        if (gamePause != lastGamePause)
        {
            // the theater changed it (its own pause, or the film's end): the editor follows
            lastGamePause = gamePause;
            if (editorPause != gamePause)
                Components::Playback::TogglePaused();
        }
        else if (editorPause != gamePause)
        {
            // the editor changed it: the theater follows
            demo_pause->current.enabled = editorPause;
            demo_pause->modified = true;
            lastGamePause = editorPause;
        }
    }
}  // namespace IWXMVM::T6::Theater
