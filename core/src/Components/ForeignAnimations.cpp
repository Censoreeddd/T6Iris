#include "StdInclude.hpp"
#include "ForeignAnimations.hpp"

#include <cstring>

#include "Mod.hpp"
#include "Resources.hpp"
#include "Utilities/PathUtils.hpp"

#include <mutex>
#include <thread>

namespace IWXMVM::Components::ForeignAnimations
{
    namespace
    {
        constexpr const char* TOOL = "iwxanimpack.exe";

        struct State
        {
            bool building = false;
            std::string progress;
            std::string result;
            bool failed = false;
        };
        std::mutex mutex;
        std::array<State, GAMES.size()> states;  // under mutex

        State& Of(Game game)
        {
            return states[static_cast<std::size_t>(game)];
        }

        std::filesystem::path GameFolder()
        {
            return std::filesystem::path(PathUtils::GetCurrentGameDirectory());
        }

        // The tool, a file of the release beside the plugin (Plugins\T6iris\tools, or the iris folder's tools): the
        // plugin doesn't carry it inside itself or write it out, as a program that drops an executable and runs it
        // is what security software looks for; none where it isn't
        std::filesystem::path FindTool()
        {
            const std::array places = {GameFolder() / "Plugins" / "T6iris" / "tools" / TOOL,
                                       PathUtils::GetModPath() / "tools" / TOOL};
            std::error_code error;
            for (const auto& place : places)
            {
                if (std::filesystem::is_regular_file(place, error))
                    return place;
            }
            return {};
        }

        // the campaign's zones of a zones' folder, common.ff first: not multiplayer's maps, the menus', the code's or
        // the localized ones, which have no people's animations of their own
        std::vector<std::filesystem::path> CampaignZones(const std::filesystem::path& zones)
        {
            std::vector<std::filesystem::path> found;
            std::error_code error;
            for (const auto& entry : std::filesystem::directory_iterator(zones, error))
            {
                if (!entry.is_regular_file(error) || entry.path().extension() != ".ff")
                    continue;
                auto name = entry.path().stem().string();
                std::ranges::transform(name, name.begin(), [](unsigned char c) { return std::tolower(c); });
                if (name.starts_with("mp_") || name.starts_with("localized_") || name.starts_with("ui") ||
                    name.starts_with("code_") || name.starts_with("patch") || name.starts_with("dlc") ||
                    name.ends_with("_load") || name.ends_with("_mp"))
                    continue;
                found.push_back(entry.path());
            }
            std::ranges::sort(found);
            const auto common = std::ranges::find_if(found, [](const auto& path) { return path.stem() == "common"; });
            if (common != found.end())
                std::rotate(found.begin(), common, common + 1);
            return found;
        }

        // Whether a zones' folder is the game's, by its common.ff: the games' zones start "IWff", then (after four
        // more characters) their version, 5 in Call of Duty 4, 276 or 277 in Modern Warfare 2 and 1 in Modern Warfare 3.
        // Another game's (2019's Modern Warfare has a common.ff too) isn't read at all
        bool IsGamesZones(Game game, const std::filesystem::path& zones)
        {
            std::ifstream file(zones / "common.ff", std::ios::binary);
            std::array<char, 12> header{};
            if (!file.read(header.data(), header.size()) || std::string_view(header.data(), 4) != "IWff")
                return false;
            std::uint32_t version = 0;
            std::memcpy(&version, header.data() + 8, 4);
            switch (game)
            {
                case Game::CoD4:
                    return version == 5;
                case Game::MW2:
                    return version == 276 || version == 277;
                case Game::MW3:
                    return version == 1;
            }
            return false;
        }

        std::wstring Quoted(const std::filesystem::path& path)
        {
            return L"\"" + path.wstring() + L"\"";
        }

        void SetProgress(Game game, std::string progress)
        {
            std::lock_guard lock(mutex);
            Of(game).progress = std::move(progress);
        }

        void Finish(Game game, std::string result, bool failed)
        {
            if (failed)
                LOG_WARN("{}'s animations: {}", GetName(game), result);
            else
                LOG_INFO("{}'s animations: {}", GetName(game), result);
            std::lock_guard lock(mutex);
            auto& state = Of(game);
            state.building = false;
            state.progress.clear();
            state.result = std::move(result);
            state.failed = failed;
        }

        void Run(Game game, std::filesystem::path tool, std::filesystem::path zones)
        {
            auto files = CampaignZones(zones);
            if (files.empty())
                return Finish(game, std::format("no zones in {}", zones.string()), true);
            const auto pack = GetPackFile(game);
            auto building = pack;
            building += ".building";
            // (the zones in a list file: a command line of them all can be longer than Windows starts one with)
            auto list = pack;
            list += ".zones.txt";
            std::vector<std::string> crashedZones;
            std::string last;
            DWORD code = 1;
            std::error_code error;
            // The tool runs once; when it crashes on a zone (a zone it can't read: a mod's, a different version's) that
            // zone is left out and it runs again on the rest, so one bad zone doesn't leave the game with none.
            for (int attempt = 0;; ++attempt)
            {
                std::filesystem::remove(building, error);
                {
                    std::ofstream out(list, std::ios::trunc);
                    for (const auto& file : files)
                        out << file.string() << "\n";
                    if (!out)
                        return Finish(game, std::format("couldn't write {}", list.string()), true);
                }
                const std::wstring command = Quoted(tool) + L" " + Quoted(building) + L" " +
                                             std::filesystem::path(GetKey(game)).wstring() + L" \"@" + list.wstring() +
                                             L"\"";
                std::wstring commandLine = command;

                // (what it says read through a pipe: a line a zone, "<file>: <n> animations")
                SECURITY_ATTRIBUTES inherit{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
                HANDLE read = nullptr, write = nullptr;
                if (!CreatePipe(&read, &write, &inherit, 0))
                    return Finish(game, "couldn't start the tool (no pipe)", true);
                SetHandleInformation(read, HANDLE_FLAG_INHERIT, 0);
                STARTUPINFOW startup{};
                startup.cb = sizeof(startup);
                startup.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
                startup.hStdOutput = write;
                startup.hStdError = write;
                startup.wShowWindow = SW_HIDE;
                PROCESS_INFORMATION process{};
                LOG_INFO("{}'s animations: {} zones of {}", GetName(game), files.size(), zones.string());
                const auto started = CreateProcessW(nullptr, commandLine.data(), nullptr, nullptr, TRUE,
                                                    CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS, nullptr, nullptr,
                                                    &startup, &process);
                CloseHandle(write);
                if (!started)
                {
                    const auto failure = GetLastError();
                    CloseHandle(read);
                    std::filesystem::remove(list, error);
                    return Finish(game, std::format("couldn't start {} (error {})", tool.string(), failure), true);
                }
                LOG_INFO("{}'s animations: building {} from {} zones of {}", GetName(game), pack.string(), files.size(),
                         zones.string());
                std::string pending, reading;
                bool crashed = false;
                last.clear();
                std::size_t done = 0;
                std::array<char, 4096> buffer{};
                DWORD got = 0;
                while (ReadFile(read, buffer.data(), static_cast<DWORD>(buffer.size()), &got, nullptr) && got > 0)
                {
                    pending.append(buffer.data(), got);
                    for (auto end = pending.find('\n'); end != std::string::npos; end = pending.find('\n'))
                    {
                        auto line = pending.substr(0, end);
                        pending.erase(0, end + 1);
                        if (!line.empty() && line.back() == '\r')
                            line.pop_back();
                        if (line.ends_with(" animations"))
                        {
                            ++done;
                            const auto next = done < files.size() ? files[done].filename().string() : std::string();
                            SetProgress(game, next.empty() ? std::format("Writing the pack")
                                                           : std::format("Reading {} ({} of {})", next, done + 1,
                                                                         files.size()));
                        }
                        if (line.ends_with(": reading"))
                            reading = line.substr(0, line.size() - std::strlen(": reading"));
                        if (line.find("crashed: exception") != std::string::npos)
                            crashed = true;
                        if (!line.empty())
                        {
                            LOG_DEBUG("{}: {}", TOOL, line);
                            last = line;
                        }
                    }
                }
                CloseHandle(read);
                WaitForSingleObject(process.hProcess, INFINITE);
                code = 1;
                GetExitCodeProcess(process.hProcess, &code);
                CloseHandle(process.hProcess);
                CloseHandle(process.hThread);
                if (code == 0 && std::filesystem::is_regular_file(building, error))
                    break;
                // (a crash while it read a zone: that zone left out, the rest read again)
                const auto crashedAt = std::find_if(files.begin(), files.end(), [&](const auto& file) {
                    return !reading.empty() && file.string() == reading;
                });
                if (!crashed || crashedAt == files.end() || attempt >= 12 || files.size() <= 1)
                    break;
                LOG_WARN("{}'s animations: the tool crashed reading {}: it's left out and the rest are read again",
                         GetName(game), reading);
                crashedZones.push_back(crashedAt->filename().string());
                files.erase(crashedAt);
            }
            std::filesystem::remove(list, error);
            if (code != 0 || !std::filesystem::is_regular_file(building, error))
            {
                std::filesystem::remove(building, error);
                return Finish(game,
                              std::format("no {} campaign animations were found in {}{} (the tool ended with code {:#x})",
                                          GetName(game), zones.string(), last.empty() ? "" : " (" + last + ")",
                                          static_cast<unsigned long>(code)),
                              true);
            }
            std::filesystem::rename(building, pack, error);
            if (error)
            {
                std::filesystem::remove(pack, error);
                error.clear();
                std::filesystem::rename(building, pack, error);
            }
            if (error)
                return Finish(game, std::format("couldn't write {}: {}", pack.string(), error.message()), true);
            // (the tool's last line: "<n> animations written to ...")
            const auto count = last.substr(0, last.find(' '));
            std::string leftOut;
            for (const auto& zone : crashedZones)
                leftOut += (leftOut.empty() ? "" : ", ") + zone;
            Finish(game,
                   std::format("{} animations ready. They're in the animation browser from the next demo you open "
                               "(search {}){}",
                               count, GetKey(game),
                               leftOut.empty() ? std::string()
                                               : std::format(". The tool crashed reading {}, so {} left out",
                                                             leftOut, crashedZones.size() == 1 ? "it was" : "they were")),
                   false);
        }
    }  // namespace

    const char* GetName(Game game)
    {
        switch (game)
        {
            case Game::CoD4:
                return "Call of Duty 4";
            case Game::MW2:
                return "Modern Warfare 2";
            case Game::MW3:
                return "Modern Warfare 3";
        }
        return "";
    }

    const char* GetKey(Game game)
    {
        switch (game)
        {
            case Game::CoD4:
                return "cod4";
            case Game::MW2:
                return "mw2";
            case Game::MW3:
                return "mw3";
        }
        return "";
    }

    const char* GetFullName(Game game)
    {
        switch (game)
        {
            case Game::CoD4:
                return "Call of Duty 4: Modern Warfare (2007)";
            case Game::MW2:
                return "Modern Warfare 2 (2009)";
            case Game::MW3:
                return "Modern Warfare 3 (2011)";
        }
        return "";
    }

    std::filesystem::path GetPackFile(Game game)
    {
        return GameFolder() / std::format("T6iris-{}-animations.bin", GetKey(game));
    }

    Status GetStatus(Game game)
    {
        Status status;
        std::error_code error;
        const auto pack = GetPackFile(game);
        status.built = std::filesystem::is_regular_file(pack, error);
        status.size = status.built ? std::filesystem::file_size(pack, error) : 0;
        std::lock_guard lock(mutex);
        const auto& state = Of(game);
        status.building = state.building;
        status.progress = state.progress;
        status.result = state.result;
        status.failed = state.failed;
        return status;
    }

    bool IsAvailable()
    {
        return Mod::GetGameInterface()->GetGame() == Types::Game::T6;
    }

    std::optional<std::filesystem::path> FindZones(const std::filesystem::path& folder)
    {
        std::error_code error;
        const auto has = [&](const std::filesystem::path& zones) {
            return std::filesystem::is_regular_file(zones / "common.ff", error);
        };
        if (has(folder))
            return folder;
        // (<game>\zone\<language>, or the zone folder itself picked)
        for (const auto& zone : {folder / "zone", folder})
        {
            if (has(zone / "english"))
                return zone / "english";
            for (const auto& entry : std::filesystem::directory_iterator(zone, error))
                if (entry.is_directory(error) && has(entry.path()))
                    return entry.path();
        }
        return std::nullopt;
    }

    void Build(Game game, const std::filesystem::path& folder)
    {
        const auto tool = FindTool();
        const auto zones = FindZones(folder);
        {
            std::lock_guard lock(mutex);
            auto& state = Of(game);
            if (state.building)
                return;
            state.result.clear();
            state.failed = false;
            if (tool.empty() || !zones)
            {
                state.failed = true;
                state.result = tool.empty() ? std::format("{} isn't in Plugins\\T6iris\\tools: copy it there from the release",
                                                          TOOL)
                                            : std::format("{} has no zone folder with a common.ff: pick the folder {} is "
                                                          "installed in",
                                                          folder.string(), GetName(game));
                return;
            }
            if (!IsGamesZones(game, *zones))
            {
                state.failed = true;
                state.result = std::format("{} is another game's folder, not {}'s: pick the folder {} is installed in",
                                           folder.string(), GetName(game), GetFullName(game));
                return;
            }
            state.building = true;
            state.progress = "Reading common.ff";
        }
        std::thread([game, tool, zones = *zones] {
            try
            {
                Run(game, tool, zones);
            }
            catch (const std::exception& e)
            {
                Finish(game, e.what(), true);
            }
        }).detach();
    }

    void Remove(Game game)
    {
        std::error_code error;
        std::filesystem::remove(GetPackFile(game), error);
        std::lock_guard lock(mutex);
        auto& state = Of(game);
        state.failed = static_cast<bool>(error);
        state.result = error ? std::format("couldn't remove it: {}", error.message())
                             : "Removed. Gone from the animation browser from the next demo you open";
    }
}  // namespace IWXMVM::Components::ForeignAnimations
