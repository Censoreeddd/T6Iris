#include "StdInclude.hpp"
#include "Addons.hpp"

#include <chrono>
#include <ctime>
#include <fstream>
#include <map>
#include <mutex>
#include <thread>
#include <winhttp.h>

#include "Mod.hpp"
#include "Renderer.hpp"
#include "Version.hpp"
#include "Addons/AddonPackage.hpp"
#include "Utilities/PathUtils.hpp"
#ifdef IRIS_RT
#include "D3D11.hpp"
#endif

#pragma comment(lib, "winhttp.lib")

namespace IWXMVM::Addons
{
    namespace
    {
        using namespace std::chrono_literals;

        constexpr const char* MANIFEST_FILE = "addon.json";
        // the folder a package is unpacked in before it replaces the installed addon
        constexpr const char* STAGING_FOLDER = ".staging";
        // how long the game is given to let go of an addon (its helper program closed) before its files are replaced
        constexpr auto LET_GO_WITHIN = 8s;

        // ---- the addons this build of the plugin has the code for ----

        struct Definition
        {
            std::string id;
            std::string name;
            std::string summary;
            // the number of the way the plugin and the addon's program talk (a package of another one isn't used)
            int protocol = 0;
            // the program the addon runs: it has to be among the package's files
            std::string program;
            // what the addon makes in its folder while it runs: taken away with it
            std::vector<std::string> leaves;
            // Switch it on, with its files in the folder given (any thread; the game takes it up on its next frame), or off.
            void (*apply)(const std::optional<std::filesystem::path>& folder) = nullptr;
            // whether the game has it up (false once switched off and everything of it let go)
            bool (*running)() = nullptr;
            // its panels, in the tab (the render thread, while it is running)
            void (*drawControls)() = nullptr;
            // whether this game and renderer can run it, and if not why
            bool (*usable)(std::string& why) = nullptr;
        };

#ifdef IRIS_RT
        bool RayTracingUsable(std::string& why)
        {
            const auto& game = Mod::GetGameInterface();
            if (!game || game->GetGame() != Types::Game::T6)
            {
                why = "this addon is for Black Ops II";
                return false;
            }
            if (Renderer::GetApi() != Types::GraphicsApi::D3D11)
            {
                why = "it needs the game's Direct3D 11 renderer";
                return false;
            }
            return true;
        }
#endif

        const std::vector<Definition>& Definitions()
        {
            static const std::vector<Definition> definitions = [] {
                std::vector<Definition> list;
#ifdef IRIS_RT
                Definition rt;
                rt.id = "rt";
                rt.name = "Ray Tracing";
                rt.summary = "Path-traced lighting and shadows for the picture, with a denoiser and its own controls for "
                             "lights, LED screens and materials. Its helper program runs on the graphics card and needs "
                             "DirectX Raytracing (a GeForce RTX 20 series or newer, or an equal), and it is heavy on it.";
                // (the protocol is the version of the shared memory the plugin and the helper share: RtShared's)
                rt.protocol = 2;
                rt.program = "rthelper.exe";
                rt.leaves = {"helper.out.txt", "soup-nightclub"};
                rt.apply = [](const std::optional<std::filesystem::path>& folder) { D3D11::SetRayTracingAddon(folder); };
                rt.running = [] { return D3D11::RayTracingAddonActive(); };
                rt.drawControls = [] { D3D11::DrawRayTracingPanels(); };
                rt.usable = RayTracingUsable;
                list.push_back(std::move(rt));
#endif
                return list;
            }();
            return definitions;
        }

        const Definition* FindDefinition(std::string_view id)
        {
            for (const auto& definition : Definitions())
                if (definition.id == id)
                    return &definition;
            return nullptr;
        }

        // ---- the state, written by the jobs' threads and read by the frames ----

        struct Slot
        {
            Status status = Status::NotInstalled;
            Logic::Manifest manifest;  // the installed one (when Installed)
            std::string problem;
        };

        // a package chosen from a file, read and checked, waiting for the person's yes
        struct PendingFile
        {
            std::string id;
            std::shared_ptr<const std::vector<std::uint8_t>> bytes;
            std::string name;
        };

        // a package found in the list, waiting for the person's yes
        struct PendingDownload
        {
            std::string id;
            Logic::CatalogEntry entry;
            std::string url;
        };

        struct Shared
        {
            std::mutex mutex;
            bool initialized = false;
            std::filesystem::path root;          // Plugins\T6iris\addons
            std::filesystem::path settingsPath;  // iris\addons.json
            Logic::Settings settings;
            std::map<std::string, Slot> slots;
            std::vector<Logic::CatalogEntry> catalog;
            std::string catalogUrl;
            Activity activity;
            std::optional<PendingFile> pendingFile;
            std::optional<PendingDownload> pendingDownload;
            std::atomic<bool> cancel{false};
            std::atomic<std::uint64_t> done{0};
            std::atomic<std::uint64_t> total{0};
        };

        // (never destroyed: a job still under way when the game ends mustn't find it gone)
        Shared& GetShared()
        {
            static auto* shared = new Shared();
            return *shared;
        }

        std::string Plugin()
        {
            return IWXMVM_VERSION;
        }

        // ---- files ----

        std::optional<std::vector<std::uint8_t>> ReadFile(const std::filesystem::path& path, std::uint64_t most)
        {
            std::error_code error;
            const auto size = std::filesystem::file_size(path, error);
            if (error || size > most)
                return std::nullopt;
            std::ifstream in(path, std::ios::binary);
            if (!in)
                return std::nullopt;
            std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
            if (size > 0)
                in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size));
            if (!in && size > 0)
                return std::nullopt;
            return bytes;
        }

        std::optional<std::string> ReadText(const std::filesystem::path& path, std::uint64_t most)
        {
            const auto bytes = ReadFile(path, most);
            if (!bytes)
                return std::nullopt;
            return std::string(bytes->begin(), bytes->end());
        }

        std::optional<std::string> WriteFile(const std::filesystem::path& path, std::span<const std::uint8_t> bytes)
        {
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            if (!out)
                return std::format("{} can't be made", PathUtils::ToUtf8(path.filename()));
            if (!bytes.empty())
                out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            out.flush();
            if (!out)
                return std::format("{} can't be written (is the disk full?)", PathUtils::ToUtf8(path.filename()));
            return std::nullopt;
        }

        // the SHA-256 of a file, read in pieces; none when it can't be read
        std::optional<std::string> HashFile(const std::filesystem::path& path)
        {
            std::ifstream in(path, std::ios::binary);
            if (!in)
                return std::nullopt;
            Logic::Sha256 hash;
            std::vector<std::uint8_t> chunk(256 * 1024);
            while (in)
            {
                in.read(reinterpret_cast<char*>(chunk.data()), static_cast<std::streamsize>(chunk.size()));
                const auto got = static_cast<std::size_t>(in.gcount());
                if (got == 0)
                    break;
                hash.Update(std::span<const std::uint8_t>(chunk.data(), got));
            }
            if (in.bad())
                return std::nullopt;
            const auto sum = hash.Finish();
            return Logic::ToHex(sum);
        }

        // a file is taken away; one the system still holds (the helper program closing, a virus scanner looking) is tried
        // again for a few seconds
        std::optional<std::string> RemoveFile(const std::filesystem::path& path)
        {
            std::error_code error;
            for (int attempt = 0; attempt < 30; ++attempt)
            {
                const bool removed = std::filesystem::remove(path, error);
                if (!error)
                    return std::nullopt;
                (void)removed;
                std::this_thread::sleep_for(100ms);
            }
            return std::format("{} can't be deleted: {}", PathUtils::ToUtf8(path.filename()), error.message());
        }

        std::optional<std::string> RemoveFolder(const std::filesystem::path& path)
        {
            std::error_code error;
            for (int attempt = 0; attempt < 30; ++attempt)
            {
                std::filesystem::remove_all(path, error);
                if (!error)
                    return std::nullopt;
                std::this_thread::sleep_for(100ms);
            }
            return std::format("{} can't be deleted: {}", PathUtils::ToUtf8(path.filename()), error.message());
        }

        std::optional<std::string> MoveFile(const std::filesystem::path& from, const std::filesystem::path& to)
        {
            std::error_code error;
            for (int attempt = 0; attempt < 30; ++attempt)
            {
                std::filesystem::rename(from, to, error);
                if (!error)
                    return std::nullopt;
                std::this_thread::sleep_for(100ms);
            }
            return std::format("{} can't be put in place: {}", PathUtils::ToUtf8(to.filename()), error.message());
        }

        void SaveSettings()
        {
            auto& shared = GetShared();
            std::filesystem::path path;
            std::string text;
            {
                std::lock_guard lock(shared.mutex);
                path = shared.settingsPath;
                text = Logic::SettingsToJson(shared.settings);
            }
            if (path.empty())
                return;
            // (written beside and renamed over, so a game that ends in the middle leaves the old one whole)
            auto temporary = path;
            temporary += ".tmp";
            std::error_code error;
            {
                std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
                out << text;
                out.flush();
                if (!out)
                {
                    LOG_WARN("Addons: {} can't be written", PathUtils::ToUtf8(temporary));
                    return;
                }
            }
            std::filesystem::rename(temporary, path, error);
            if (error)
                LOG_WARN("Addons: {} can't be replaced ({})", PathUtils::ToUtf8(path), error.message());
        }

        // ---- the network ----

        class Handle
        {
           public:
            Handle() = default;
            explicit Handle(HINTERNET handle) : handle(handle)
            {
            }
            Handle(Handle&& other) noexcept : handle(std::exchange(other.handle, nullptr))
            {
            }
            Handle& operator=(Handle&& other) noexcept
            {
                if (this != &other)
                {
                    Close();
                    handle = std::exchange(other.handle, nullptr);
                }
                return *this;
            }
            Handle(const Handle&) = delete;
            Handle& operator=(const Handle&) = delete;
            ~Handle()
            {
                Close();
            }
            explicit operator bool() const
            {
                return handle != nullptr;
            }
            operator HINTERNET() const
            {
                return handle;
            }

           private:
            void Close()
            {
                if (handle)
                    WinHttpCloseHandle(handle);
                handle = nullptr;
            }
            HINTERNET handle = nullptr;
        };

        std::wstring Widen(std::string_view text)
        {
            // (ASCII: an address checked by ParseHttpsUrl)
            return std::wstring(text.begin(), text.end());
        }

        std::string DescribeError(DWORD error, const std::string& host)
        {
            switch (error)
            {
                case ERROR_WINHTTP_TIMEOUT:
                    return "it took too long to answer";
                case ERROR_WINHTTP_NAME_NOT_RESOLVED:
                    return std::format("{} can't be found (is the internet connected?)", host);
                case ERROR_WINHTTP_CANNOT_CONNECT:
                    return std::format("couldn't connect to {}", host);
                case ERROR_WINHTTP_CONNECTION_ERROR:
                    return "the connection broke";
                case ERROR_WINHTTP_SECURE_FAILURE:
                    return std::format("the secure connection to {} failed", host);
                default:
                    return std::format("Windows error {}", error);
            }
        }

        struct Reply
        {
            int status = 0;
            std::vector<std::uint8_t> body;
            std::string error;  // set when no answer came, or it was cut short
        };

        // GET of an https address on an allowed host: the body (at most `most` bytes), following redirects by hand (to allowed
        // hosts only: GitHub sends a release's files on to its own storage). Progress is counted in `done` and `total` when
        // they are given; `cancel` stops it.
        Reply HttpsGet(const std::string& address, std::uint64_t most, std::atomic<std::uint64_t>* done,
                       std::atomic<std::uint64_t>* total, const std::atomic<bool>& cancel)
        {
            Reply reply;
            // (GitHub asks every request for a User-Agent)
            const auto agent = L"T6Iris/" + Widen(IWXMVM_VERSION) + L" (addons)";
            // (4 is WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, which takes the system's proxy settings: Windows 8.1 and later)
            Handle session(WinHttpOpen(agent.c_str(), 4, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
            if (!session)
                session = Handle(WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                                             WINHTTP_NO_PROXY_BYPASS, 0));
            if (!session)
            {
                reply.error = DescribeError(GetLastError(), "github.com");
                return reply;
            }
            // (resolve, connect, send and receive, in milliseconds)
            WinHttpSetTimeouts(session, 10000, 10000, 30000, 30000);
            // TLS 1.2, and 1.3 where Windows has it
            DWORD protocols = 0x00000800 | 0x00002000;
            if (!WinHttpSetOption(session, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols)))
            {
                protocols = 0x00000800;
                WinHttpSetOption(session, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
            }

            std::string current = address;
            for (int hop = 0; hop <= 5; ++hop)
            {
                const auto url = Logic::ParseHttpsUrl(current);
                if (!url || !Logic::IsAllowedHost(url->host))
                {
                    reply.error = "the address it was sent on to isn't one this plugin downloads from";
                    return reply;
                }
                // (what came so far is let go of: a failed download's is of no use)
                const auto fail = [&]() -> Reply {
                    reply.error = DescribeError(GetLastError(), url->host);
                    reply.body = {};
                    return std::move(reply);
                };
                Handle connection(WinHttpConnect(session, Widen(url->host).c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0));
                if (!connection)
                    return fail();
                Handle request(WinHttpOpenRequest(connection, L"GET", Widen(url->path).c_str(), nullptr, WINHTTP_NO_REFERER,
                                                  WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
                if (!request)
                    return fail();
                // (redirects are followed here, one at a time, each host checked)
                DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
                WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy));
                if (!WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
                    !WinHttpReceiveResponse(request, nullptr))
                    return fail();

                DWORD status = 0, size = sizeof(status);
                if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                         WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX))
                    return fail();
                reply.status = static_cast<int>(status);

                if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308)
                {
                    wchar_t location[Logic::MAX_URL_CHARS + 8]{};
                    DWORD length = sizeof(location) - sizeof(wchar_t);
                    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, location, &length,
                                             WINHTTP_NO_HEADER_INDEX))
                    {
                        reply.error = "it was sent on without saying where";
                        return reply;
                    }
                    std::string next;
                    for (const wchar_t* c = location; *c; ++c)
                    {
                        if (*c > 0x7e || *c < 0x21)
                        {
                            next.clear();
                            break;
                        }
                        next += static_cast<char>(*c);
                    }
                    if (next.empty())
                    {
                        reply.error = "it was sent on to an address that can't be used";
                        return reply;
                    }
                    current = next;
                    continue;
                }
                if (status != 200)
                    return reply;

                DWORD length = 0;
                size = sizeof(length);
                if (WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
                                        WINHTTP_HEADER_NAME_BY_INDEX, &length, &size, WINHTTP_NO_HEADER_INDEX))
                {
                    if (length > most)
                    {
                        reply.error = std::format("it is {}, more than was expected ({})", Logic::FormatBytes(length),
                                                  Logic::FormatBytes(most));
                        return reply;
                    }
                    reply.body.reserve(length);
                    if (total)
                        total->store(length);
                }
                for (;;)
                {
                    if (cancel.load())
                    {
                        reply.error = "cancelled";
                        return reply;
                    }
                    DWORD available = 0;
                    if (!WinHttpQueryDataAvailable(request, &available))
                        return fail();
                    if (available == 0)
                        break;
                    if (reply.body.size() + available > most)
                    {
                        reply.error = std::format("it is more than was expected ({})", Logic::FormatBytes(most));
                        return reply;
                    }
                    const auto at = reply.body.size();
                    reply.body.resize(at + available);
                    DWORD read = 0;
                    if (!WinHttpReadData(request, reply.body.data() + at, available, &read))
                        return fail();
                    reply.body.resize(at + read);
                    if (done)
                        done->store(reply.body.size());
                    if (read == 0)
                        break;
                }
                return reply;
            }
            reply.error = "it was sent on too many times";
            return reply;
        }

        // ---- checking what is installed ----

        struct Verdict
        {
            Status status = Status::NotInstalled;
            Logic::Manifest manifest;
            std::string problem;
        };

        std::optional<std::string> CheckFitsDefinition(const Definition& definition, const Logic::Manifest& manifest)
        {
            if (manifest.id != definition.id)
                return std::format("its manifest is for \"{}\"", manifest.id);
            if (const auto reason = Logic::CheckFits(definition.protocol, manifest.protocol, manifest.minPlugin, Plugin()))
                return reason;
            if (std::ranges::none_of(manifest.files, [&](const Logic::PackageFile& file) { return file.name == definition.program; }))
                return std::format("it has no {}", definition.program);
            return std::nullopt;
        }

        // Whether the addon is installed in `folder` and each file in it is what its manifest says: the size, and the
        // SHA-256 (the helper program is run from here, so it is looked at before it is, and not trusted for having been
        // checked once)
        Verdict VerifyInstalled(const Definition& definition, const std::filesystem::path& folder)
        {
            Verdict verdict;
            std::error_code error;
            if (!std::filesystem::exists(folder / MANIFEST_FILE, error))
                return verdict;
            verdict.status = Status::Damaged;
            const auto text = ReadText(folder / MANIFEST_FILE, Logic::MAX_MANIFEST_BYTES);
            if (!text)
            {
                verdict.problem = "its manifest can't be read";
                return verdict;
            }
            auto manifest = Logic::ParseManifest(*text);
            if (!manifest)
            {
                verdict.problem = manifest.error;
                return verdict;
            }
            if (const auto reason = CheckFitsDefinition(definition, *manifest.value))
            {
                verdict.problem = *reason;
                return verdict;
            }
            for (const auto& file : manifest.value->files)
            {
                const auto path = folder / file.name;
                const auto size = std::filesystem::file_size(path, error);
                if (error)
                {
                    verdict.problem = std::format("{} is missing", file.name);
                    return verdict;
                }
                if (size != file.size)
                {
                    verdict.problem = std::format("{} has changed since it was installed", file.name);
                    return verdict;
                }
                const auto sum = HashFile(path);
                if (!sum)
                {
                    verdict.problem = std::format("{} can't be read", file.name);
                    return verdict;
                }
                if (*sum != file.sha256)
                {
                    verdict.problem = std::format("{} has changed since it was installed", file.name);
                    return verdict;
                }
            }
            verdict.status = Status::Installed;
            verdict.manifest = std::move(*manifest.value);
            return verdict;
        }

        // ---- the addon in the game ----

        std::filesystem::path FolderOf(const Definition& definition)
        {
            auto& shared = GetShared();
            std::lock_guard lock(shared.mutex);
            return shared.root / definition.id;
        }

        // switches the addon on or off in the game, as the switch and the files say
        void Apply(const Definition& definition)
        {
            auto& shared = GetShared();
            bool wanted = false;
            {
                std::lock_guard lock(shared.mutex);
                const auto slot = shared.slots.find(definition.id);
                wanted = slot != shared.slots.end() && slot->second.status == Status::Installed &&
                         std::ranges::find(shared.settings.enabled, definition.id) != shared.settings.enabled.end();
            }
            std::string why;
            if (wanted && definition.usable && !definition.usable(why))
                wanted = false;
            if (wanted)
                definition.apply(FolderOf(definition));
            else
                definition.apply(std::nullopt);
        }

        // Switches it off and waits for the game to let go of it (its helper program closed), so its files can be replaced
        bool LetGo(const Definition& definition)
        {
            definition.apply(std::nullopt);
            const auto until = std::chrono::steady_clock::now() + LET_GO_WITHIN;
            while (definition.running() && std::chrono::steady_clock::now() < until)
                std::this_thread::sleep_for(50ms);
            return !definition.running();
        }

        // ---- jobs ----

        void Finish(bool ok, std::string message)
        {
            auto& shared = GetShared();
            std::lock_guard lock(shared.mutex);
            shared.activity.work = Work::None;
            shared.activity.text.clear();
            shared.activity.message = std::move(message);
            shared.activity.failed = !ok;
            shared.activity.done = 0;
            shared.activity.total = 0;
        }

        void SetText(std::string text)
        {
            auto& shared = GetShared();
            std::lock_guard lock(shared.mutex);
            shared.activity.text = std::move(text);
        }

        void SetWork(Work work, std::string text)
        {
            auto& shared = GetShared();
            std::lock_guard lock(shared.mutex);
            shared.activity.work = work;
            shared.activity.text = std::move(text);
        }

        // Starts a job on a thread of its own, unless one is under way (or a question waits for its answer)
        template <class Body>
        bool Start(Work work, const std::string& id, std::string text, Body body)
        {
            auto& shared = GetShared();
            {
                std::lock_guard lock(shared.mutex);
                if (shared.activity.work != Work::None || shared.activity.question)
                    return false;
                shared.activity.work = work;
                shared.activity.id = id;
                shared.activity.text = std::move(text);
                shared.activity.message.clear();
                shared.activity.failed = false;
                shared.activity.done = 0;
                shared.activity.total = 0;
                shared.cancel = false;
                shared.done = 0;
                shared.total = 0;
            }
            std::thread([body = std::move(body)]() mutable {
                try
                {
                    body();
                }
                catch (const std::exception& e)
                {
                    LOG_ERROR("Addons: a job stopped with an error: {}", e.what());
                    Finish(false, std::format("it stopped with an error ({})", e.what()));
                }
                catch (...)
                {
                    LOG_ERROR("Addons: a job stopped with an error");
                    Finish(false, "it stopped with an error");
                }
            }).detach();
            return true;
        }

        std::string Repository()
        {
            auto& shared = GetShared();
            {
                std::lock_guard lock(shared.mutex);
                if (!shared.settings.repository.empty())
                    return shared.settings.repository;
            }
            const auto& game = Mod::GetGameInterface();
            const char* repository = game ? ReleaseRepository(game->GetGame()) : nullptr;
            return repository && Components::UpdateCheckLogic::IsValidRepository(repository) ? repository : "";
        }

        std::string Clock()
        {
            const auto now = std::time(nullptr);
            std::tm local{};
            localtime_s(&local, &now);
            char text[16]{};
            std::strftime(text, sizeof(text), "%H:%M", &local);
            return text;
        }

        // Looks at the list of addons on GitHub and keeps what it has; the reason when it can't
        std::optional<std::string> FetchCatalog()
        {
            auto& shared = GetShared();
            const auto repository = Repository();
            if (repository.empty())
                return "this game's mod has no repository to look in";
            const auto url = Logic::CatalogUrl(repository);
            const auto reply = HttpsGet(url, Logic::MAX_CATALOG_BYTES, nullptr, nullptr, shared.cancel);
            if (!reply.error.empty())
                return reply.error;
            if (reply.status == 404)
                return std::format("there is no list of addons on GitHub yet ({} has no release called \"addons\")", repository);
            if (reply.status != 200)
                return std::format("GitHub answered {}", reply.status);
            auto parsed = Logic::ParseCatalog(std::string_view(reinterpret_cast<const char*>(reply.body.data()), reply.body.size()));
            if (!parsed)
                return parsed.error;
            std::lock_guard lock(shared.mutex);
            shared.catalog = std::move(*parsed.value);
            shared.catalogUrl = url;
            shared.activity.listed = std::format("Looked at {} on GitHub at {}: {} {} listed.", repository, Clock(),
                                                 shared.catalog.size(), shared.catalog.size() == 1 ? "addon" : "addons");
            return std::nullopt;
        }

        // the newest entry of the list for the addon that this plugin can use, or why none can be
        struct Found
        {
            std::optional<Logic::CatalogEntry> entry;
            std::string why;
        };

        Found FindInCatalog(const Definition& definition, const std::vector<Logic::CatalogEntry>& catalog)
        {
            Found found;
            std::string reason;
            for (const auto& entry : catalog)
            {
                if (entry.id != definition.id)
                    continue;
                if (const auto wrong = Logic::CheckFits(definition.protocol, entry.protocol, entry.minPlugin, Plugin()))
                {
                    reason = *wrong;
                    continue;
                }
                if (!found.entry || Logic::IsNewerThan(entry.version, found.entry->version))
                    found.entry = entry;
            }
            if (!found.entry)
                found.why = reason.empty() ? std::format("the list has no {} addon", definition.name)
                                           : std::format("the {} addon in the list can't be used: {}", definition.name, reason);
            return found;
        }

        // removes an addon's files: those its manifest lists (or the program, if it can't be read), its manifest, and what
        // it made while it ran; then its folder if nothing else is in it
        std::optional<std::string> RemoveInstalled(const Definition& definition, const std::filesystem::path& folder)
        {
            std::error_code error;
            if (!std::filesystem::exists(folder, error))
                return std::nullopt;
            std::vector<std::string> names = {definition.program};
            if (const auto text = ReadText(folder / MANIFEST_FILE, Logic::MAX_MANIFEST_BYTES))
                if (const auto manifest = Logic::ParseManifest(*text))
                    for (const auto& file : manifest.value->files)
                        names.push_back(file.name);
            for (const auto& name : names)
                if (Logic::IsPackageFileName(name))
                    if (const auto why = RemoveFile(folder / name))
                        return why;
            for (const auto& leave : definition.leaves)
            {
                std::error_code exists;
                if (std::filesystem::is_directory(folder / leave, exists))
                {
                    if (const auto why = RemoveFolder(folder / leave))
                        return why;
                }
                else if (const auto why = RemoveFile(folder / leave))
                    return why;
            }
            // (the manifest last: while it is there the addon is known to be installed, if only damaged)
            if (const auto why = RemoveFile(folder / MANIFEST_FILE))
                return why;
            std::filesystem::remove(folder, error);  // (only if it is empty)
            return std::nullopt;
        }

        // Puts a package in place as the addon: unpacks it beside (nothing is used unless every file is what its list
        // says), switches the addon off, takes the old files away, moves the new ones in, and checks them where they are.
        std::optional<std::string> InstallPackage(const Definition& definition, std::span<const std::uint8_t> zip)
        {
            auto& shared = GetShared();
            auto opened = Package::Open(zip);
            if (!opened)
                return std::format("the package can't be used: {}", opened.error);
            auto& package = **opened.value;
            if (const auto reason = CheckFitsDefinition(definition, package.GetManifest()))
                return std::format("the package can't be used: {}", *reason);

            std::filesystem::path root;
            {
                std::lock_guard lock(shared.mutex);
                root = shared.root;
            }
            const auto staging = root / STAGING_FOLDER / definition.id;
            const auto folder = root / definition.id;
            SetText("Unpacking and checking the files...");
            if (const auto why = RemoveFolder(staging))
                return why;
            std::error_code error;
            std::filesystem::create_directories(staging, error);
            if (error)
                return std::format("a folder to unpack in can't be made ({})", error.message());

            const auto cleanUp = [&] { RemoveFolder(staging); };
            // each file is unpacked, checked (its size and SHA-256) and written, one at a time
            if (const auto why = package.Extract([&](const Logic::PackageFile& file, std::span<const std::uint8_t> data) {
                    return WriteFile(staging / file.name, data);
                }))
            {
                cleanUp();
                return why;
            }
            const auto& manifestText = package.GetManifestText();
            if (const auto why = WriteFile(staging / MANIFEST_FILE,
                                           std::span(reinterpret_cast<const std::uint8_t*>(manifestText.data()), manifestText.size())))
            {
                cleanUp();
                return why;
            }

            SetText("Switching it off, to replace its files...");
            if (!LetGo(definition))
            {
                cleanUp();
                Apply(definition);
                return "the game hasn't let go of the addon (its program is still running). Turn it off, wait a moment, and "
                       "try again";
            }
            SetText("Putting the files in place...");
            // (from here the old files go: if the new ones can't be put in place, what is there is looked at again)
            const auto replace = [&]() -> std::optional<std::string> {
                if (const auto why = RemoveInstalled(definition, folder))
                    return why;
                std::error_code made;
                std::filesystem::create_directories(folder, made);
                if (made)
                    return std::format("the addon's folder can't be made ({})", made.message());
                for (const auto& file : package.GetManifest().files)
                    if (const auto why = MoveFile(staging / file.name, folder / file.name))
                        return why;
                // (the manifest last: it is what says the addon is there)
                return MoveFile(staging / MANIFEST_FILE, folder / MANIFEST_FILE);
            };
            if (const auto why = replace())
            {
                cleanUp();
                const auto verdict = VerifyInstalled(definition, folder);
                {
                    std::lock_guard lock(shared.mutex);
                    auto& slot = shared.slots[definition.id];
                    slot.status = verdict.status;
                    slot.manifest = verdict.manifest;
                    slot.problem = verdict.problem;
                }
                Apply(definition);
                return std::format("{} (the addon's files are as they were left: try again)", *why);
            }
            cleanUp();
            std::filesystem::remove(root / STAGING_FOLDER, error);

            SetText("Checking the installed files...");
            auto verdict = VerifyInstalled(definition, folder);
            {
                std::lock_guard lock(shared.mutex);
                auto& slot = shared.slots[definition.id];
                slot.status = verdict.status;
                slot.manifest = verdict.manifest;
                slot.problem = verdict.problem;
                // (installing it is asking for it: it is on from here, until it is turned off)
                if (verdict.status == Status::Installed &&
                    std::ranges::find(shared.settings.enabled, definition.id) == shared.settings.enabled.end())
                    shared.settings.enabled.push_back(definition.id);
            }
            if (verdict.status != Status::Installed)
                return std::format("what was put in place doesn't check out: {}", verdict.problem);
            SaveSettings();
            Apply(definition);
            LOG_INFO("Addons: {} {} installed", definition.name, package.GetManifest().version);
            return std::nullopt;
        }

        // the start: what is installed is looked at, and what was on is switched on
        void ScanInstalled()
        {
            auto& shared = GetShared();
            std::filesystem::path root;
            {
                std::lock_guard lock(shared.mutex);
                root = shared.root;
            }
            // (what an install that was cut short left)
            RemoveFolder(root / STAGING_FOLDER);
            for (const auto& definition : Definitions())
            {
                auto verdict = VerifyInstalled(definition, root / definition.id);
                {
                    std::lock_guard lock(shared.mutex);
                    auto& slot = shared.slots[definition.id];
                    slot.status = verdict.status;
                    slot.manifest = std::move(verdict.manifest);
                    slot.problem = verdict.problem;
                }
                if (verdict.status == Status::Damaged)
                    LOG_WARN("Addons: {} is damaged: {}", definition.name, verdict.problem);
                else if (verdict.status == Status::Installed)
                    LOG_INFO("Addons: {} is installed", definition.name);
                Apply(definition);
            }
            Finish(true, "");
        }

        void BeginDownload(const PendingDownload& pending)
        {
            const auto* definition = FindDefinition(pending.id);
            if (!definition)
            {
                Finish(false, "this plugin has no such addon");
                return;
            }
            auto& shared = GetShared();
            SetText(std::format("Downloading {}...", definition->name));
            const auto reply = HttpsGet(pending.url, pending.entry.size, &shared.done, &shared.total, shared.cancel);
            if (!reply.error.empty())
            {
                Finish(false, reply.error == "cancelled" ? "Download cancelled." : std::format("The download failed: {}", reply.error));
                return;
            }
            if (reply.status != 200)
            {
                const auto url = Logic::ParseHttpsUrl(pending.url);
                Finish(false, std::format("The download failed: {} answered {}", url ? url->host : "the server", reply.status));
                return;
            }
            // what came is what the list described: its size and its SHA-256
            if (reply.body.size() != pending.entry.size || Logic::Sha256Hex(reply.body) != pending.entry.sha256)
            {
                LOG_WARN("Addons: the download of {} isn't the file the list describes ({} bytes, expected {})", definition->name,
                         reply.body.size(), pending.entry.size);
                Finish(false, "The download isn't the file the list of addons describes (its size or its SHA-256 differs), so "
                              "it wasn't used.");
                return;
            }
            SetWork(Work::Installing, "Installing...");
            if (const auto why = InstallPackage(*definition, reply.body))
            {
                LOG_WARN("Addons: {} wasn't installed: {}", definition->name, *why);
                Finish(false, std::format("{} wasn't installed: {}.", definition->name, *why));
                return;
            }
            Finish(true, std::format("{} {} is installed and on.", definition->name, pending.entry.version));
        }

        void BeginInstallFromFile(const PendingFile& pending)
        {
            const auto* definition = FindDefinition(pending.id);
            if (!definition || !pending.bytes)
            {
                Finish(false, "this plugin has no such addon");
                return;
            }
            SetWork(Work::Installing, "Installing...");
            if (const auto why = InstallPackage(*definition, *pending.bytes))
            {
                LOG_WARN("Addons: {} wasn't installed from {}: {}", definition->name, pending.name, *why);
                Finish(false, std::format("{} wasn't installed: {}.", definition->name, *why));
                return;
            }
            Finish(true, std::format("{} is installed and on.", definition->name));
        }
    }  // namespace

    // ---- Manager ----

    Manager& Manager::Get()
    {
        static Manager manager;
        return manager;
    }

    std::filesystem::path Manager::Folder() const
    {
        auto& shared = GetShared();
        std::lock_guard lock(shared.mutex);
        return shared.root;
    }

    std::string Manager::Repository()
    {
        return Addons::Repository();
    }

    void Manager::Initialize()
    {
        auto& shared = GetShared();
        {
            std::lock_guard lock(shared.mutex);
            if (shared.initialized)
                return;
            shared.initialized = true;
        }
        const auto root = std::filesystem::path(PathUtils::GetCurrentGameDirectory()) / "Plugins" / "T6iris" / "addons";
        const auto settingsPath = PathUtils::GetModPath() / "addons.json";
        Logic::Settings settings;
        if (const auto text = ReadText(settingsPath, 64 * 1024))
            settings = Logic::ParseSettings(*text);
        {
            std::lock_guard lock(shared.mutex);
            shared.root = root;
            shared.settingsPath = settingsPath;
            shared.settings = std::move(settings);
            for (const auto& definition : Definitions())
                shared.slots[definition.id].status = Status::Checking;
        }
        if (Definitions().empty())
            return;
        Start(Work::Checking, "", "Checking the installed addons...", [] { ScanInstalled(); });
    }

    std::vector<View> Manager::Views()
    {
        auto& shared = GetShared();
        std::vector<View> views;
        {
            std::lock_guard lock(shared.mutex);
            for (const auto& definition : Definitions())
            {
                View view;
                view.id = definition.id;
                view.name = definition.name;
                view.summary = definition.summary;
                if (const auto slot = shared.slots.find(definition.id); slot != shared.slots.end())
                {
                    view.status = slot->second.status;
                    view.problem = slot->second.problem;
                    if (slot->second.status == Status::Installed)
                        view.version = slot->second.manifest.version;
                }
                view.enabled = std::ranges::find(shared.settings.enabled, definition.id) != shared.settings.enabled.end();
                const auto found = FindInCatalog(definition, shared.catalog);
                view.available = found.entry;
                view.updateAvailable = found.entry && view.status == Status::Installed &&
                                       Logic::IsNewerThan(found.entry->version, view.version);
                views.push_back(std::move(view));
            }
        }
        // (these two ask the game, so they are asked outside the lock)
        for (std::size_t i = 0; i < views.size(); ++i)
        {
            const auto& definition = Definitions()[i];
            views[i].running = definition.running && definition.running();
            std::string why;
            views[i].usable = !definition.usable || definition.usable(why);
            views[i].unusable = why;
        }
        return views;
    }

    Activity Manager::GetActivity()
    {
        auto& shared = GetShared();
        std::lock_guard lock(shared.mutex);
        auto activity = shared.activity;
        activity.done = shared.done.load();
        activity.total = shared.total.load();
        return activity;
    }

    void Manager::CheckForUpdates()
    {
        Start(Work::Listing, "", "Looking at the list of addons on GitHub...", [] {
            if (const auto why = FetchCatalog())
            {
                LOG_WARN("Addons: the list of addons: {}", *why);
                Finish(false, std::format("Couldn't look at the list of addons: {}.", *why));
                return;
            }
            Finish(true, "");
        });
    }

    void Manager::Download(const std::string& id)
    {
        const auto* definition = FindDefinition(id);
        if (!definition)
            return;
        Start(Work::Listing, id, std::format("Looking for {} on GitHub...", definition->name), [definition] {
            auto& shared = GetShared();
            if (const auto why = FetchCatalog())
            {
                LOG_WARN("Addons: the list of addons: {}", *why);
                Finish(false, std::format("Couldn't look at the list of addons: {}.", *why));
                return;
            }
            Found found;
            std::string catalogUrl;
            {
                std::lock_guard lock(shared.mutex);
                found = FindInCatalog(*definition, shared.catalog);
                catalogUrl = shared.catalogUrl;
            }
            if (!found.entry)
            {
                Finish(false, std::format("{}.", found.why));
                return;
            }
            const auto url = Logic::ResolvePackageUrl(catalogUrl, found.entry->url);
            if (!url)
            {
                Finish(false, "The list's address for the package isn't one this plugin downloads from (it has to be on "
                              "github.com).");
                return;
            }
            Question question;
            question.id = definition->id;
            question.name = definition->name;
            question.version = found.entry->version;
            question.source = *url;
            question.size = found.entry->size;
            {
                std::lock_guard lock(shared.mutex);
                const auto slot = shared.slots.find(definition->id);
                question.update = slot != shared.slots.end() && slot->second.status != Status::NotInstalled;
                shared.pendingDownload = PendingDownload{definition->id, *found.entry, *url};
                shared.activity.work = Work::None;
                shared.activity.text.clear();
                shared.activity.question = question;
            }
        });
    }

    void Manager::InstallFromFile(const std::filesystem::path& zip)
    {
        const auto name = PathUtils::ToUtf8(zip.filename());
        Start(Work::Installing, "", std::format("Reading {}...", name), [zip, name] {
            auto& shared = GetShared();
            auto bytes = ReadFile(zip, Logic::MAX_PACKAGE_BYTES);
            if (!bytes)
            {
                Finish(false, std::format("{} can't be read, or is more than a package may be ({}).", name,
                                          Logic::FormatBytes(Logic::MAX_PACKAGE_BYTES)));
                return;
            }
            auto opened = Package::Open(*bytes);
            if (!opened)
            {
                Finish(false, std::format("{} isn't an addon package: {}.", name, opened.error));
                return;
            }
            const auto& manifest = (*opened.value)->GetManifest();
            const auto* definition = FindDefinition(manifest.id);
            if (!definition)
            {
                Finish(false, std::format("{} is the \"{}\" addon, which this version of T6iris doesn't have the code for.", name,
                                          manifest.id));
                return;
            }
            if (const auto reason = CheckFitsDefinition(*definition, manifest))
            {
                Finish(false, std::format("{} can't be used: {}.", name, *reason));
                return;
            }
            Question question;
            question.id = definition->id;
            question.name = definition->name;
            question.version = manifest.version;
            question.source = name;
            question.size = bytes->size();
            question.fromFile = true;
            {
                std::lock_guard lock(shared.mutex);
                const auto slot = shared.slots.find(definition->id);
                question.update = slot != shared.slots.end() && slot->second.status != Status::NotInstalled;
                shared.pendingFile = PendingFile{definition->id, std::make_shared<const std::vector<std::uint8_t>>(std::move(*bytes)), name};
                shared.activity.work = Work::None;
                shared.activity.text.clear();
                shared.activity.question = question;
            }
        });
    }

    void Manager::Confirm()
    {
        auto& shared = GetShared();
        std::optional<PendingDownload> download;
        std::optional<PendingFile> file;
        {
            std::lock_guard lock(shared.mutex);
            if (!shared.activity.question)
                return;
            download = std::move(shared.pendingDownload);
            file = std::move(shared.pendingFile);
            shared.pendingDownload.reset();
            shared.pendingFile.reset();
            shared.activity.question.reset();
        }
        if (download)
            Start(Work::Downloading, download->id, "Downloading...", [download = std::move(*download)] { BeginDownload(download); });
        else if (file)
            Start(Work::Installing, file->id, "Installing...", [file = std::move(*file)] { BeginInstallFromFile(file); });
    }

    void Manager::Decline()
    {
        auto& shared = GetShared();
        std::lock_guard lock(shared.mutex);
        shared.activity.question.reset();
        shared.pendingDownload.reset();
        shared.pendingFile.reset();
    }

    void Manager::Cancel()
    {
        GetShared().cancel = true;
    }

    void Manager::SetEnabled(const std::string& id, bool enabled)
    {
        const auto* definition = FindDefinition(id);
        if (!definition)
            return;
        auto& shared = GetShared();
        {
            std::lock_guard lock(shared.mutex);
            if (shared.activity.work != Work::None)
                return;
            auto& list = shared.settings.enabled;
            const auto at = std::ranges::find(list, id);
            if (enabled && at == list.end())
                list.push_back(id);
            else if (!enabled && at != list.end())
                list.erase(at);
        }
        SaveSettings();
        Apply(*definition);
    }

    void Manager::Remove(const std::string& id)
    {
        const auto* definition = FindDefinition(id);
        if (!definition)
            return;
        Start(Work::Removing, id, std::format("Removing {}...", definition->name), [definition] {
            auto& shared = GetShared();
            if (!LetGo(*definition))
            {
                Finish(false, "The game hasn't let go of the addon (its program is still running). Turn it off, wait a moment, "
                              "and try again.");
                return;
            }
            const auto folder = FolderOf(*definition);
            if (const auto why = RemoveInstalled(*definition, folder))
            {
                LOG_WARN("Addons: {} wasn't removed: {}", definition->name, *why);
                Finish(false, std::format("{} wasn't removed: {}. If its program is still running, end it in the Task Manager.",
                                          definition->name, *why));
                return;
            }
            {
                std::lock_guard lock(shared.mutex);
                shared.slots[definition->id] = Slot{};
                std::erase(shared.settings.enabled, definition->id);
            }
            SaveSettings();
            std::error_code error;
            const bool left = std::filesystem::exists(folder, error);
            LOG_INFO("Addons: {} removed", definition->name);
            Finish(true, left ? std::format("{} is removed. Its folder still has other files in it, which were left alone.", definition->name)
                              : std::format("{} is removed.", definition->name));
        });
    }

    void Manager::DismissMessage()
    {
        auto& shared = GetShared();
        std::lock_guard lock(shared.mutex);
        shared.activity.message.clear();
        shared.activity.failed = false;
    }

    void Manager::DrawControls(const std::string& id)
    {
        const auto* definition = FindDefinition(id);
        if (definition && definition->drawControls && definition->running && definition->running())
            definition->drawControls();
    }
}  // namespace IWXMVM::Addons
