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
        // the theater's snapshot table (RE-NOTES.md): entries of 0x30 bytes, +0x04 the offset in the .demo file
        constexpr std::uintptr_t SNAPSHOTS = 0x60580;
        constexpr std::uintptr_t SNAPSHOT_SIZE = 0x30;
        constexpr std::uintptr_t SNAPSHOT_FILE_OFFSET = 0x04;
        constexpr std::uintptr_t SNAPSHOT_COUNT = 0x63490;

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

        // the film's file, found once per film (see FindFilmFile)
        std::mutex fileMutex;
        std::filesystem::path filmFile;
        bool filmFileSearched = false;

        // seeking: the latest time asked for, and when one was sent last
        constexpr std::uint64_t SEEK_INTERVAL_MS = 120;
        std::atomic<std::int32_t> pendingSeek = -1;
        std::uint64_t lastSeekSent = 0;
        std::int32_t lastSeekTarget = -1;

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

    namespace
    {
        // the offsets in the .demo file of the chunks the theater's snapshots so far start at (the first is the second
        // chunk's, 8 + the size of the first)
        std::vector<std::uint32_t> GetSnapshotFileOffsets()
        {
            std::vector<std::uint32_t> offsets;
            const auto theater = ReadGlobal<std::uintptr_t>(GetGameAddresses().theater());
            if (!theater)
                return offsets;
            const auto count = ReadGlobal<std::int32_t>(theater + SNAPSHOT_COUNT);
            // the first is there from the start, before the count says so
            for (std::int32_t i = 0; i < std::clamp(count, 1, 64); ++i)
                offsets.push_back(
                    ReadGlobal<std::uint32_t>(theater + SNAPSHOTS + i * SNAPSHOT_SIZE + SNAPSHOT_FILE_OFFSET));
            return offsets;
        }

        // whether a chunk of the file starts at each offset: walking its chunk headers lands on every one of them
        // (checked on the test film: its snapshots' 5224, 13490, 25851, 50847 and 66278 are all chunk starts)
        bool FileHasChunksAt(const std::filesystem::path& path, const std::vector<std::uint32_t>& offsets)
        {
            std::ifstream file(path, std::ios::binary);
            if (!file)
                return false;
            file.seekg(0, std::ios::end);
            const auto size = static_cast<std::uint64_t>(file.tellg());

            std::vector<std::uint32_t> wanted(offsets);
            std::sort(wanted.begin(), wanted.end());
            std::size_t next = 0;
            std::uint64_t offset = 0;
            while (next < wanted.size() && offset + 8 <= size)
            {
                if (offset == wanted[next])
                    ++next;
                else if (offset > wanted[next])
                    return false;

                std::uint32_t header[2]{};
                file.seekg(static_cast<std::streamoff>(offset));
                if (!file.read(reinterpret_cast<char*>(header), sizeof(header)) || header[0] == 0)
                    return false;
                offset += 8 + header[0];
            }
            return next == wanted.size();
        }

        // Redacted doesn't give the theater the file's name (its name buffer holds the film's title, "Film"), so the
        // file is the one in the film folder whose chunks start where the theater's snapshots do. With several that
        // fit, the newest.
        std::filesystem::path FindFilmFile()
        {
            const auto offsets = GetSnapshotFileOffsets();
            if (offsets.empty() || offsets.front() == 0)
                return {};

            std::error_code error;
            std::filesystem::path best;
            std::filesystem::file_time_type bestTime{};
            std::size_t matches = 0;
            for (const auto& entry : std::filesystem::directory_iterator(GetFilmFolder(), error))
            {
                if (!entry.is_regular_file(error) || _stricmp(entry.path().extension().string().c_str(), ".demo") != 0)
                    continue;
                if (!FileHasChunksAt(entry.path(), offsets))
                    continue;
                ++matches;
                const auto time = entry.last_write_time(error);
                if (best.empty() || time > bestTime)
                {
                    best = entry.path();
                    bestTime = time;
                }
            }
            if (matches > 1)
                LOG_WARN("T6: {} films fit the theater's snapshots; taking the newest, {}", matches,
                         best.filename().string());
            return best;
        }
    }  // namespace

    std::string GetFilmTitle()
    {
        const auto buffer = reinterpret_cast<const char*>(GetGameAddresses().filmName());
        std::string name(buffer, strnlen(buffer, FILM_NAME_SIZE));
        if (name.size() > 5 && _stricmp(name.c_str() + name.size() - 5, ".demo") == 0)
            name.resize(name.size() - 5);
        return name;
    }

    std::filesystem::path GetFilmPath()
    {
        if (!IsFilmPlaying())
            return {};
        std::lock_guard lock(fileMutex);
        if (!filmFileSearched)
        {
            filmFileSearched = true;
            filmFile = FindFilmFile();
            if (filmFile.empty())
                LOG_WARN("T6: no film in {} fits the theater's snapshots", GetFilmFolder().string());
            else
                LOG_INFO("T6: the film's file is {}", filmFile.filename().string());
        }
        return filmFile;
    }

    std::string GetFilmName()
    {
        const auto path = GetFilmPath();
        return path.empty() ? GetFilmTitle() : path.stem().string();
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

    void SeekTo(std::int32_t filmTime)
    {
        // 0 means something else to demo_back (the start, as a flag)
        pendingSeek = std::max(filmTime, 1);
    }

    namespace
    {
        void SendPendingSeek()
        {
            const auto target = pendingSeek.load();
            if (target < 0)
                return;
            const auto now = GetTickCount64();
            if (now - lastSeekSent < SEEK_INTERVAL_MS)
                return;
            pendingSeek = -1;
            if (target == lastSeekTarget && now - lastSeekSent < 1000)
                return;

            const auto time = GetFilmTime();
            const char* command = target < time ? "demo_back" : "demo_forward";
            Functions::Cbuf_AddText(std::format("{} {}", command, target));
            lastSeekSent = now;
            lastSeekTarget = target;
        }
    }  // namespace

    void OnFrame()
    {
        const bool playing = IsFilmPlaying();
        if (playing != wasPlaying)
        {
            wasPlaying = playing;
            if (playing)
            {
                {
                    std::lock_guard lock(fileMutex);
                    filmFileSearched = false;
                    filmFile.clear();
                }
                LOG_INFO("T6: film '{}' started (file: {})", GetFilmTitle(), GetFilmPath().string());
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
        {
            pendingSeek = -1;
            return;
        }

        SendPendingSeek();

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
