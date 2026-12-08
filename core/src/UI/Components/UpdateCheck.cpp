#include "StdInclude.hpp"
#include "UpdateCheck.hpp"

#include <mutex>
#include <thread>
#include <shellapi.h>
#include <winhttp.h>

#include "Mod.hpp"
#include "Version.hpp"
#include "Components/UpdateCheckLogic.hpp"
#include "Configuration/Configuration.hpp"
#include "Configuration/PreferencesConfiguration.hpp"
#include "UI/Toasts.hpp"
#include "UI/Components/IntroLogo.hpp"

#pragma comment(lib, "winhttp.lib")

namespace IWXMVM::UI::UpdateCheck
{
    namespace
    {
        namespace Logic = Components::UpdateCheckLogic;

        constexpr const char* PROMPT_POPUP = "Check for updates?##updateCheck";
        constexpr const char* FOUND_POPUP = "Update available##updateCheck";
        // it asks once the game has drawn this many frames in a row, each within MAX_STEP seconds of the one before,
        // after the logo: not while it still loads
        constexpr int SMOOTH_FRAMES_BEFORE_ASKING = 90;
        constexpr float MAX_STEP = 0.1f;
        // the most of GitHub's answer that is read (a release's is some tens of kilobytes)
        constexpr std::size_t MAX_ANSWER_BYTES = 1 << 20;

        // ---- what a look found, written by its thread and read by the frames ----

        enum class Phase
        {
            None,
            Looking,
            Newer,    // a release with a higher version than this one
            Current,  // none
            Failed,
        };

        struct Outcome
        {
            Phase phase = Phase::None;
            Logic::Release release;
            std::string error;
            // the person asked for this look (the prompt's "Check now", or Preferences' button): it says how it
            // ended even when there is nothing new, where one made at a start without asking is quiet
            bool asked = false;
        };

        struct Shared
        {
            std::mutex mutex;
            Outcome outcome;
        };

        // (never destroyed: a look still under way when the game ends mustn't find them gone)
        Shared& GetShared()
        {
            static auto* shared = new Shared();
            return *shared;
        }

        // ---- the request ----

        struct Reply
        {
            int status = 0;
            std::string body;
            std::string error;  // set when no answer came
        };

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

        // (the text is ASCII: a version, a repository's name checked by IsValidRepository, a fixed path)
        std::wstring Widen(std::string_view text)
        {
            return std::wstring(text.begin(), text.end());
        }

        std::string DescribeError(DWORD error)
        {
            switch (error)
            {
                case ERROR_WINHTTP_TIMEOUT:
                    return "it took too long to answer";
                case ERROR_WINHTTP_NAME_NOT_RESOLVED:
                    return "github.com can't be found (is the internet connected?)";
                case ERROR_WINHTTP_CANNOT_CONNECT:
                    return "couldn't connect to github.com";
                case ERROR_WINHTTP_CONNECTION_ERROR:
                    return "the connection broke";
                case ERROR_WINHTTP_SECURE_FAILURE:
                    return "the secure connection to github.com failed";
                default:
                    return std::format("Windows error {}", error);
            }
        }

        // GET https://<host><path> with GitHub's API headers: the answer's status and body, or what went wrong. The
        // certificate is checked as Windows does by default.
        Reply HttpsGet(const wchar_t* host, const std::wstring& path)
        {
            Reply reply;
            const auto fail = [&reply] {
                reply.error = DescribeError(GetLastError());
                return reply;
            };
            // (GitHub asks every request for a User-Agent)
            const auto agent = L"T6Iris/" + Widen(IWXMVM_VERSION) + L" (update check)";
            // (4 is WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, which takes the system's proxy settings: Windows 8.1 and later)
            Handle session(WinHttpOpen(agent.c_str(), 4, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
            if (!session)
                session = Handle(WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                                             WINHTTP_NO_PROXY_BYPASS, 0));
            if (!session)
                return fail();
            // (resolve, connect, send and receive, in milliseconds)
            WinHttpSetTimeouts(session, 5000, 5000, 8000, 10000);
            // TLS 1.2, and 1.3 where Windows has it (older Windows leaves 1.2 off unless asked)
            DWORD protocols = 0x00000800 | 0x00002000;
            if (!WinHttpSetOption(session, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols)))
            {
                protocols = 0x00000800;
                WinHttpSetOption(session, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
            }

            Handle connection(WinHttpConnect(session, host, INTERNET_DEFAULT_HTTPS_PORT, 0));
            if (!connection)
                return fail();
            Handle request(WinHttpOpenRequest(connection, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                              WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
            if (!request)
                return fail();
            static const wchar_t HEADERS[] = L"Accept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2022-11-28";
            if (!WinHttpSendRequest(request, HEADERS, static_cast<DWORD>(-1), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
                !WinHttpReceiveResponse(request, nullptr))
                return fail();

            DWORD status = 0, size = sizeof(status);
            if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                     WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX))
                return fail();
            reply.status = static_cast<int>(status);

            for (;;)
            {
                DWORD available = 0;
                if (!WinHttpQueryDataAvailable(request, &available))
                    return fail();
                if (available == 0)
                    break;
                if (reply.body.size() + available > MAX_ANSWER_BYTES)
                {
                    reply.error = "GitHub's answer was far bigger than a release's";
                    return reply;
                }
                const auto at = reply.body.size();
                reply.body.resize(at + available);
                DWORD read = 0;
                if (!WinHttpReadData(request, reply.body.data() + at, available, &read))
                    return fail();
                reply.body.resize(at + read);
                if (read == 0)
                    break;
            }
            return reply;
        }

        // the look itself, on its own thread: the repository's latest release against the version running
        Outcome Look(const std::string& repository)
        {
            Outcome outcome;
            outcome.phase = Phase::Failed;
            const auto reply = HttpsGet(L"api.github.com", Widen(Logic::LatestReleasePath(repository)));
            if (!reply.error.empty())
                outcome.error = reply.error;
            else if (reply.status == 404)
                outcome.error = "GitHub has no release of the mod to compare with";
            else if (reply.status == 403 || reply.status == 429)
                outcome.error = "GitHub is turning requests away just now (too many from this address): try again later";
            else if (reply.status != 200)
                outcome.error = std::format("GitHub answered {}", reply.status);
            else if (const auto release = Logic::ParseLatestRelease(reply.body))
            {
                const auto running = Logic::ParseVersion(IWXMVM_VERSION);
                if (!running)
                    outcome.error = std::format("this version, {}, can't be read", IWXMVM_VERSION);
                else
                {
                    outcome.release = *release;
                    outcome.phase = Logic::IsNewer(release->version, *running) ? Phase::Newer : Phase::Current;
                }
            }
            else
                outcome.error = "GitHub's answer holds no release with a version";
            return outcome;
        }

        // ---- the frames' side ----

        enum class Asking
        {
            Waiting,  // for the logo to be over and the game to draw steadily
            Open,     // the prompt is up
            Done,
        } asking = Asking::Waiting;
        int smoothFrames = 0;
        bool promptShown = false;
        bool remember = false;
        // what the last look found has been told (a toast, or the popup of a newer release)
        bool announced = true;
        bool openFound = false;
        Logic::Release found;

        const char* Repository()
        {
            const auto& game = Mod::GetGameInterface();
            return game ? ReleaseRepository(game->GetGame()) : nullptr;
        }

        // starts a look on a thread of its own, unless one is under way
        void StartLook(bool asked)
        {
            const char* repository = Repository();
            if (!repository || !Logic::IsValidRepository(repository))
                return;
            auto& shared = GetShared();
            {
                std::lock_guard lock(shared.mutex);
                if (shared.outcome.phase == Phase::Looking)
                    return;
                shared.outcome = {};
                shared.outcome.phase = Phase::Looking;
                shared.outcome.asked = asked;
            }
            announced = false;
            LOG_INFO("The update check: looking at the latest release of {}", repository);
            try
            {
                std::thread([repository = std::string(repository), &shared] {
                    Outcome outcome;
                    try
                    {
                        outcome = Look(repository);
                    }
                    catch (...)
                    {
                        outcome.phase = Phase::Failed;
                        outcome.error = "something unexpected went wrong";
                    }
                    std::lock_guard lock(shared.mutex);
                    outcome.asked = shared.outcome.asked;
                    shared.outcome = std::move(outcome);
                }).detach();
            }
            catch (const std::exception& e)
            {
                std::lock_guard lock(shared.mutex);
                shared.outcome.phase = Phase::Failed;
                shared.outcome.error = std::format("a thread couldn't be started ({})", e.what());
            }
        }

        // what a look that has ended found, said once
        void Announce()
        {
            if (announced)
                return;
            Outcome outcome;
            {
                auto& shared = GetShared();
                std::lock_guard lock(shared.mutex);
                if (shared.outcome.phase == Phase::Looking || shared.outcome.phase == Phase::None)
                    return;
                outcome = shared.outcome;
            }
            announced = true;
            switch (outcome.phase)
            {
                case Phase::Newer:
                    LOG_INFO("The update check: {} ({}) is out, this is {}", outcome.release.tag,
                             outcome.release.name, IWXMVM_VERSION);
                    found = outcome.release;
                    openFound = true;
                    break;
                case Phase::Current:
                    LOG_INFO("The update check: {} is the latest release ({})", IWXMVM_VERSION, outcome.release.tag);
                    if (outcome.asked)
                        Toasts::Show(std::format("{} {} is up to date", ModName(Mod::GetGameInterface()->GetGame()),
                                                 IWXMVM_VERSION));
                    break;
                default:
                    LOG_WARN("The update check: {}", outcome.error);
                    if (outcome.asked)
                        Toasts::Show(std::format("Couldn't check for updates: {}", outcome.error));
                    break;
            }
        }

        void OpenReleasePage()
        {
            const auto url = Logic::ReleasesPage(Repository());
            const auto result = reinterpret_cast<INT_PTR>(
                ShellExecuteW(nullptr, L"open", Widen(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL));
            if (result <= 32)
            {
                LOG_WARN("The update check: the page couldn't be opened ({})", result);
                ImGui::SetClipboardText(url.c_str());
                Toasts::Show("Couldn't open the page: its link is copied");
            }
        }

        // the popups' text wraps this far across (in the font's size, so the interface's scale carries over)
        void PushWrap()
        {
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 26.0f);
        }

        void Answer(bool check)
        {
            if (remember)
            {
                auto& preferences = PreferencesConfiguration::Get();
                preferences.updateCheck =
                    check ? PreferencesConfiguration::UPDATE_CHECK_ALWAYS : PreferencesConfiguration::UPDATE_CHECK_NEVER;
                Configuration::Get().Write(true);
            }
            asking = Asking::Done;
            if (check)
                StartLook(true);
            ImGui::CloseCurrentPopup();
        }

        // whether it is time to ask: the logo is over and the game has drawn steadily for a while
        bool Ready()
        {
            if (!IntroLogo::IsDone())
            {
                smoothFrames = 0;
                return false;
            }
            smoothFrames = ImGui::GetIO().DeltaTime < MAX_STEP ? smoothFrames + 1 : 0;
            return smoothFrames >= SMOOTH_FRAMES_BEFORE_ASKING;
        }

        void DrawPrompt()
        {
            if (asking == Asking::Waiting)
            {
                if (!Ready())
                    return;
                switch (PreferencesConfiguration::Get().updateCheck)
                {
                    case PreferencesConfiguration::UPDATE_CHECK_ALWAYS:
                        asking = Asking::Done;
                        StartLook(false);
                        return;
                    case PreferencesConfiguration::UPDATE_CHECK_NEVER:
                        asking = Asking::Done;
                        return;
                    default:
                        asking = Asking::Open;
                        break;
                }
            }
            if (asking != Asking::Open)
                return;

            if (!ImGui::IsPopupOpen(PROMPT_POPUP))
                ImGui::OpenPopup(PROMPT_POPUP);
            ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
            if (!ImGui::BeginPopupModal(PROMPT_POPUP, nullptr,
                                        ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings))
            {
                // closed some other way than by its buttons (Escape): that is a "Not now"
                if (promptShown)
                    asking = Asking::Done;
                return;
            }
            promptShown = true;

            PushWrap();
            ImGui::TextUnformatted(std::format("{} can look on GitHub for a newer release.", ModName(Mod::GetGameInterface()->GetGame()))
                                       .c_str());
            ImGui::Spacing();
            ImGui::TextUnformatted("That is one request to github.com, made now. Nothing else is sent, nothing is "
                                   "downloaded and nothing is installed: if a newer version is out you are told, with "
                                   "a link to its page.");
            ImGui::PopTextWrapPos();
            ImGui::Spacing();
            ImGui::Checkbox("Remember my answer", &remember);
            ImGui::SetItemTooltip("Check now: it looks at every start without asking. Not now: it never asks again.\n"
                                  "Either can be changed in Preferences, under Check for updates at start");
            ImGui::Spacing();
            // (the two buttons span the text's width)
            const auto& style = ImGui::GetStyle();
            const auto width = (ImGui::GetFontSize() * 26.0f - style.WindowPadding.x - style.ItemSpacing.x) / 2;
            if (ImGui::Button("Check now", ImVec2(width, 0)))
                Answer(true);
            ImGui::SameLine();
            if (ImGui::Button("Not now", ImVec2(width, 0)))
                Answer(false);
            // (Escape is a "Not now" that isn't remembered)
            if (asking == Asking::Open && ImGui::IsKeyPressed(ImGuiKey_Escape, false))
            {
                remember = false;
                Answer(false);
            }
            ImGui::EndPopup();
        }

        void DrawFound()
        {
            if (openFound)
            {
                openFound = false;
                ImGui::OpenPopup(FOUND_POPUP);
            }
            ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
            if (!ImGui::BeginPopupModal(FOUND_POPUP, nullptr,
                                        ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings))
                return;

            PushWrap();
            ImGui::TextUnformatted(std::format("{} {} is out.", ModName(Mod::GetGameInterface()->GetGame()),
                                               Logic::FormatVersion(found.version))
                                       .c_str());
            ImGui::TextDisabled("This is %s.", IWXMVM_VERSION);
            ImGui::Spacing();
            ImGui::TextUnformatted("Its page has what is new and the download. Nothing has been downloaded.");
            ImGui::PopTextWrapPos();
            ImGui::Spacing();
            const auto& style = ImGui::GetStyle();
            const auto third = (ImGui::GetFontSize() * 26.0f - style.WindowPadding.x - style.ItemSpacing.x * 2) / 3;
            if (ImGui::Button("Open the page", ImVec2(third, 0)))
            {
                OpenReleasePage();
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Copy link", ImVec2(third, 0)))
            {
                ImGui::SetClipboardText(Logic::ReleasesPage(Repository()).c_str());
                Toasts::Show("The link is copied");
            }
            ImGui::SameLine();
            if (ImGui::Button("Later", ImVec2(third, 0)))
                ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
    }  // namespace

    void Draw()
    {
        if (!Repository())
            return;
        Announce();
        DrawPrompt();
        DrawFound();
    }

    void CheckNow()
    {
        StartLook(true);
    }

    bool IsLooking()
    {
        auto& shared = GetShared();
        std::lock_guard lock(shared.mutex);
        return shared.outcome.phase == Phase::Looking;
    }

    std::string GetStatus()
    {
        auto& shared = GetShared();
        std::lock_guard lock(shared.mutex);
        const auto& outcome = shared.outcome;
        switch (outcome.phase)
        {
            case Phase::Looking:
                return "Looking on GitHub...";
            case Phase::Newer:
                return std::format("{} is out (this is {})", Logic::FormatVersion(outcome.release.version),
                                   IWXMVM_VERSION);
            case Phase::Current:
                return std::format("Up to date ({})", IWXMVM_VERSION);
            case Phase::Failed:
                return "Couldn't check: " + outcome.error;
            default:
                return {};
        }
    }
}  // namespace IWXMVM::UI::UpdateCheck
