#include "StdInclude.hpp"
#include "DemoFile.hpp"

#include "DemoSceneLogic.hpp"
#include "Mod.hpp"
#include "Configuration/PreferencesConfiguration.hpp"
#include "Utilities/PathUtils.hpp"

#include <cctype>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <random>
#include <thread>

namespace IWXMVM::Components::DemoFile
{
    namespace
    {
        // a film's file is read or written by one at a time
        std::mutex fileMutex;

        // the parts left to put in films (the latest asked of each, an empty one to take out), and whether a thread
        // is putting them in
        std::mutex pendingMutex;
        std::condition_variable idle;
        std::map<std::filesystem::path, DemoSceneLogic::Parts> pending;
        bool putting = false;

        std::vector<std::uint8_t> ReadBytes(const std::filesystem::path& path)
        {
            std::ifstream in(path, std::ios::binary);
            return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        }

        bool WriteBytes(const std::filesystem::path& path, std::span<const std::uint8_t> bytes)
        {
            std::ofstream out(path, std::ios::binary);
            out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            return static_cast<bool>(out);
        }

        std::string_view Describe(std::string_view name)
        {
            if (name == DemoSceneLogic::SCENE)
                return "actors";
            if (name == DemoSceneLogic::KEYFRAMES)
                return "keys (its camera path among them)";
            return name;
        }

        void PutParts(const std::filesystem::path& film, const DemoSceneLogic::Parts& asked)
        {
            std::lock_guard lock(fileMutex);
            const auto bytes = ReadBytes(film);
            if (bytes.empty())
                return;
            const auto had = DemoSceneLogic::ReadParts(bytes);
            auto parts = had;
            for (const auto& [name, json] : asked)
            {
                if (!json.empty())
                    parts.insert_or_assign(name, json);
                else if (const auto found = parts.find(name); found != parts.end())
                    parts.erase(found);
            }
            if (parts == had)
                return;
            const auto with = DemoSceneLogic::WithParts(bytes, parts);
            if (!with)
            {
                LOG_WARN("{} isn't a demo its actors and keys can go in (or has something else after its summary), so "
                         "it's left as it is",
                         film.filename().string());
                return;
            }

            std::error_code error;
            const auto backups = PathUtils::GetModPath() / "film-backups";
            std::filesystem::create_directories(backups, error);
            if (const auto backup = backups / film.filename(); !std::filesystem::exists(backup, error))
            {
                const auto original = DemoSceneLogic::WithParts(bytes, {});
                if (!original || !WriteBytes(backup, *original))
                {
                    LOG_ERROR("Couldn't keep {} in {}, so its actors and keys aren't put in it",
                              film.filename().string(), backups.string());
                    return;
                }
            }
            // (and what it carried before this, the last time only: the film as it is now)
            if (!had.empty())
            {
                auto previous = backups / film.filename();
                previous += ".previous";
                if (!WriteBytes(previous, bytes))
                    LOG_WARN("Couldn't keep what {} carried before in {}", film.filename().string(), previous.string());
            }
            // (written whole beside the backups first, then put in place of the demo)
            auto writing = backups / film.filename();
            writing += ".writing";
            if (!WriteBytes(writing, *with))
            {
                LOG_ERROR("Couldn't write {}", writing.string());
                std::filesystem::remove(writing, error);
                return;
            }
            std::filesystem::rename(writing, film, error);
            if (error)
            {
                error.clear();
                std::filesystem::copy_file(writing, film, std::filesystem::copy_options::overwrite_existing, error);
                std::error_code ignored;
                std::filesystem::remove(writing, ignored);
            }
            if (error)
            {
                LOG_WARN("Couldn't put its actors and keys in {}: {}", film.filename().string(), error.message());
                return;
            }
            for (const auto& [name, json] : asked)
            {
                const auto before = had.find(name);
                if ((before == had.end() ? std::string() : before->second) == json)
                    continue;
                if (json.empty())
                    LOG_INFO("{} carries no {} now", film.filename().string(), Describe(name));
                else
                    LOG_INFO("{} carries its {} now ({} bytes of them), for anyone with T6Iris who plays it",
                             film.filename().string(), Describe(name), json.size());
            }
        }

        void Put()
        {
            for (;;)
            {
                // (what's asked together, as a demo's actors and keys are as it opens, written at once)
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
                std::map<std::filesystem::path, DemoSceneLogic::Parts> batch;
                {
                    std::lock_guard lock(pendingMutex);
                    if (pending.empty())
                    {
                        putting = false;
                        idle.notify_all();
                        return;
                    }
                    batch.swap(pending);
                }
                for (const auto& [film, parts] : batch)
                {
                    try
                    {
                        PutParts(film, parts);
                    }
                    catch (const std::exception& e)
                    {
                        LOG_ERROR("Couldn't put its actors and keys in {}: {}", film.filename().string(), e.what());
                    }
                }
            }
        }
    }  // namespace

    std::filesystem::path GetFilm()
    {
        const auto& game = Mod::GetGameInterface();
        if (game->GetGame() != Types::Game::T6)
            return {};
        return std::filesystem::path(game->GetDemoInfo().path);
    }

    bool IsKeeping()
    {
        return PreferencesConfiguration::Get().sceneInFilm;
    }

    const std::string& GetSelf()
    {
        static const std::string self = [] {
            const auto path = PathUtils::GetModPath() / "film-id";
            std::string id;
            {
                std::ifstream in(path);
                std::getline(in, id);
            }
            if (id.size() == 16 &&
                std::ranges::all_of(id, [](char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; }))
                return id;
            std::random_device random;
            id = std::format("{:016x}", (static_cast<std::uint64_t>(random()) << 32) ^ random());
            std::error_code error;
            std::filesystem::create_directories(path.parent_path(), error);
            std::ofstream out(path);
            out << id << '\n';
            if (!out)
                LOG_WARN("Couldn't keep this PC's id for what it puts in demos' files in {}", path.string());
            return id;
        }();
        return self;
    }

    std::optional<std::string> Read(const std::filesystem::path& film, std::string_view name)
    {
        if (film.empty())
            return std::nullopt;
        std::lock_guard lock(fileMutex);
        return DemoSceneLogic::ReadPart(ReadBytes(film), name);
    }

    void Write(const std::filesystem::path& film, std::string_view name, std::string json)
    {
        if (film.empty())
            return;
        std::lock_guard lock(pendingMutex);
        pending[film].insert_or_assign(std::string(name), std::move(json));
        if (putting)
            return;
        putting = true;
        std::thread(Put).detach();
    }

    void Finish()
    {
        std::unique_lock lock(pendingMutex);
        if (!idle.wait_for(lock, std::chrono::seconds(5), [] { return !putting; }))
            LOG_WARN("What was being put in a demo's file wasn't written in time");
    }
}  // namespace IWXMVM::Components::DemoFile
