#include "StdInclude.hpp"
#include "AddonsMenu.hpp"

#include <commdlg.h>
#include <shellapi.h>

#include "IconsFontAwesome6.h"
#include "UI/Theme.hpp"
#include "UI/Toasts.hpp"
#include "UI/UIManager.hpp"
#include "UI/ImGuiEx/ImGuiExtensions.hpp"
#include "UI/ImGuiEx/KeyframeableControls.hpp"
#include "Utilities/PathUtils.hpp"

namespace IWXMVM::UI
{
    namespace
    {
        constexpr const char* QUESTION_POPUP = "Addon##addonQuestion";
        constexpr const char* REMOVE_POPUP = "Remove addon##addonRemove";

        // the popups' text wraps this far across (in the font's size, so the interface's scale carries over)
        float WrapWidth()
        {
            return ImGui::GetFontSize() * 26.0f;
        }

        void MutedText(const char* text)
        {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextWrapped("%s", text);
            ImGui::PopStyleColor();
        }

        // A button on the line of the one before when there is room for it, else on the next
        bool FlowButton(const char* label, bool first)
        {
            const auto& style = ImGui::GetStyle();
            const auto width = ImGui::CalcTextSize(label, nullptr, true).x + style.FramePadding.x * 2.0f;
            if (!first && ImGui::GetContentRegionAvail().x >= width + style.ItemSpacing.x)
                ImGui::SameLine();
            return ImGui::Button(label);
        }

        std::string Amount(std::uint64_t done, std::uint64_t total)
        {
            return std::format("{} of {}", Addons::Logic::FormatBytes(done), Addons::Logic::FormatBytes(total));
        }
    }  // namespace

    void AddonsMenu::Initialize()
    {
        Addons::Manager::Get().Initialize();
    }

    void AddonsMenu::Release()
    {
    }

    void AddonsMenu::OpenFolder()
    {
        const auto folder = Addons::Manager::Get().Folder();
        if (folder.empty())
            return;
        std::error_code error;
        std::filesystem::create_directories(folder, error);
        const auto result =
            reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
        if (result <= 32)
            Toasts::Show("Couldn't open the addons folder");
    }

    void AddonsMenu::ChooseFile()
    {
        try
        {
            const auto file = PathUtils::OpenFileDialogWide(false, OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY,
                                                            L"Addon package (*.zip)\0*.zip\0All files (*.*)\0*.*\0", L"zip");
            if (file)
                Addons::Manager::Get().InstallFromFile(*file);
        }
        catch (const std::exception& e)
        {
            Toasts::Show(std::format("The file dialog failed: {}", e.what()));
        }
    }

    void AddonsMenu::DrawHeader(const Addons::Activity& activity, bool any)
    {
        auto& manager = Addons::Manager::Get();
        MutedText("Addons are features too big or too particular to ship with T6iris. They are downloaded from the T6iris "
                  "releases on GitHub, only when you click, and do nothing until you turn them on.");
        ImGui::Spacing();

        const bool busy = activity.work != Addons::Work::None || activity.question.has_value();
        ImGui::BeginDisabled(busy);
        if (any)
        {
            if (FlowButton(ICON_FA_ARROWS_ROTATE "  Check for updates", true))
                manager.CheckForUpdates();
            ImGui::SetItemTooltip("Looks at the list of addons on GitHub (one request) and shows which are newer.\n"
                                  "Nothing is downloaded.");
            if (FlowButton(ICON_FA_FILE_ZIPPER "  Install from file...", false))
                ChooseFile();
            ImGui::SetItemTooltip("Installs an addon package (a .zip) you already have, without the internet.\n"
                                  "It is checked the same way a download is.");
            if (FlowButton(ICON_FA_FOLDER_OPEN "  Folder", false))
                OpenFolder();
            ImGui::SetItemTooltip("Opens the folder the addons are installed in");
        }
        ImGui::EndDisabled();

        if (!activity.listed.empty())
            MutedText(activity.listed.c_str());
        if (!activity.message.empty())
        {
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Text, activity.failed ? Theme::Problem() : Theme::Done());
            ImGui::TextWrapped("%s", activity.message.c_str());
            ImGui::PopStyleColor();
            if (ImGui::SmallButton("Dismiss##addonMessage"))
                manager.DismissMessage();
        }
        if (!any)
        {
            ImGui::Spacing();
            MutedText("This version of T6iris has no addons.");
        }
    }

    void AddonsMenu::DrawAddon(const Addons::View& view, const Addons::Activity& activity)
    {
        auto& manager = Addons::Manager::Get();
        const bool busy = activity.work != Addons::Work::None || activity.question.has_value();
        const bool mine = activity.id == view.id;
        if (!ImGuiEx::Keyframeable::PanelSection(std::format("{}  {}", ICON_FA_CUBES, view.name).c_str(), "addon." + view.id))
            return;

        MutedText(view.summary.c_str());
        ImGui::Spacing();

        // what it is now
        switch (view.status)
        {
            case Addons::Status::NotInstalled:
                MutedText("Not installed.");
                break;
            case Addons::Status::Checking:
                MutedText("Checking the installed files...");
                break;
            case Addons::Status::Installed:
                ImGui::PushStyleColor(ImGuiCol_Text, Theme::Done());
                ImGui::TextUnformatted(ICON_FA_CIRCLE_CHECK);
                ImGui::PopStyleColor();
                ImGui::SameLine();
                ImGui::TextWrapped("Installed, version %s", view.version.c_str());
                break;
            case Addons::Status::Damaged:
                ImGui::PushStyleColor(ImGuiCol_Text, Theme::Problem());
                ImGui::TextWrapped(ICON_FA_TRIANGLE_EXCLAMATION "  Damaged: %s.", view.problem.c_str());
                ImGui::PopStyleColor();
                break;
        }
        if (!view.usable)
        {
            ImGui::PushStyleColor(ImGuiCol_Text, Theme::Misfit());
            ImGui::TextWrapped("It can't run here: %s.", view.unusable.c_str());
            ImGui::PopStyleColor();
        }
        ImGui::Spacing();

        ImGui::BeginDisabled(busy);
        bool first = true;
        if (view.status == Addons::Status::Installed)
        {
            bool enabled = view.enabled;
            ImGui::BeginDisabled(!view.usable);
            if (ImGui::Checkbox(std::format("On##addon{}", view.id).c_str(), &enabled))
                manager.SetEnabled(view.id, enabled);
            ImGui::EndDisabled();
            ImGui::SetItemTooltip("Switches the addon on or off. Off, it does nothing and its program isn't running.");
            if (view.usable && view.enabled && !view.running)
            {
                ImGui::SameLine();
                MutedText("starting...");
            }
            else if (!view.enabled && view.running)
            {
                ImGui::SameLine();
                MutedText("turning off...");
            }
            first = false;
            if (view.updateAvailable && view.available)
            {
                const auto label = std::format(ICON_FA_DOWNLOAD "  Update to {} ({})##update{}", view.available->version,
                                               Addons::Logic::FormatBytes(view.available->size), view.id);
                if (FlowButton(label.c_str(), false))
                    manager.Download(view.id);
                ImGui::SetItemTooltip("Looks the update up on GitHub, then asks before it downloads anything");
            }
        }
        else if (view.status != Addons::Status::Checking)
        {
            const auto label = std::format(ICON_FA_DOWNLOAD "  {}##download{}",
                                           view.status == Addons::Status::Damaged ? "Download again" : "Download", view.id);
            if (FlowButton(label.c_str(), true))
                manager.Download(view.id);
            ImGui::SetItemTooltip("Looks the addon up on GitHub, then asks before it downloads anything");
            first = false;
        }
        if (view.status == Addons::Status::Installed || view.status == Addons::Status::Damaged)
        {
            if (FlowButton(std::format(ICON_FA_TRASH "  Remove##remove{}", view.id).c_str(), first))
                removing = view.id;
            ImGui::SetItemTooltip("Deletes the addon's files from the addons folder. It can be downloaded again.");
        }
        ImGui::EndDisabled();

        // what it is doing
        if (mine && activity.work != Addons::Work::None)
        {
            ImGui::Spacing();
            ImGui::TextWrapped("%s", activity.text.c_str());
            if (activity.work == Addons::Work::Downloading)
            {
                const bool known = activity.total > 0;
                const float fraction = known ? static_cast<float>(static_cast<double>(activity.done) / static_cast<double>(activity.total))
                                             : std::fmod(static_cast<float>(ImGui::GetTime()) * 0.6f, 1.0f);
                const auto text = known ? Amount(activity.done, activity.total) : std::string("Downloading...");
                ImGui::ProgressBar(std::clamp(fraction, 0.0f, 1.0f), ImVec2(-1, 0), text.c_str());
                if (ImGui::Button(std::format("Cancel##cancel{}", view.id).c_str()))
                    manager.Cancel();
            }
        }

        // its own controls, while it is on
        if (view.running)
        {
            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();
            manager.DrawControls(view.id);
        }
    }

    void AddonsMenu::DrawQuestion(const Addons::Activity& activity)
    {
        auto& manager = Addons::Manager::Get();
        if (!activity.question)
        {
            questionOpened = false;
            questionSeen = false;
            return;
        }
        const auto& question = *activity.question;
        if (!questionOpened)
        {
            ImGui::OpenPopup(QUESTION_POPUP);
            questionOpened = true;
        }
        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        if (!ImGui::BeginPopupModal(QUESTION_POPUP, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings))
        {
            // closed some other way than by its buttons: that is a no
            if (questionSeen)
            {
                manager.Decline();
                questionOpened = false;
                questionSeen = false;
            }
            return;
        }
        questionSeen = true;
        ImGui::PushTextWrapPos(WrapWidth());
        ImGui::PushFont(UIManager::Get().GetBoldFont());
        ImGui::TextUnformatted(std::format("{} {}", question.update ? "Replace" : question.fromFile ? "Install" : "Download",
                                           question.name)
                                   .c_str());
        ImGui::PopFont();
        ImGui::Spacing();
        ImGui::TextWrapped("Version %s, %s", question.version.c_str(), Addons::Logic::FormatBytes(question.size).c_str());
        ImGui::Spacing();
        ImGui::TextUnformatted(question.fromFile ? "From the file:" : "From:");
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", question.source.c_str());
        ImGui::PopStyleColor();
        ImGui::Spacing();
        ImGui::TextUnformatted("It holds a program that runs on your computer when you turn the addon on. T6iris checks "
                               "that every file in it is the one its list describes (SHA-256)"
                               "; it can't tell who made it. Install only what you trust.");
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        const auto& style = ImGui::GetStyle();
        const auto width = (WrapWidth() - style.WindowPadding.x - style.ItemSpacing.x) / 2;
        if (ImGui::Button(question.fromFile ? "Install" : "Download", ImVec2(width, 0)))
        {
            manager.Confirm();
            questionOpened = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(width, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        {
            manager.Decline();
            questionOpened = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    void AddonsMenu::DrawRemoval()
    {
        auto& manager = Addons::Manager::Get();
        if (removing.empty())
        {
            removalOpened = false;
            removalSeen = false;
            return;
        }
        std::string name = removing;
        for (const auto& view : manager.Views())
            if (view.id == removing)
                name = view.name;
        if (!removalOpened)
        {
            ImGui::OpenPopup(REMOVE_POPUP);
            removalOpened = true;
        }
        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        if (!ImGui::BeginPopupModal(REMOVE_POPUP, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings))
        {
            if (removalSeen)
            {
                removing.clear();
                removalOpened = false;
                removalSeen = false;
            }
            return;
        }
        removalSeen = true;
        ImGui::PushTextWrapPos(WrapWidth());
        ImGui::PushFont(UIManager::Get().GetBoldFont());
        ImGui::TextUnformatted(std::format("Remove {}?", name).c_str());
        ImGui::PopFont();
        ImGui::Spacing();
        ImGui::TextUnformatted("The addon is switched off and its files are deleted from the addons folder. Its settings stay, "
                               "and it can be downloaded again.");
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        const auto& style = ImGui::GetStyle();
        const auto width = (WrapWidth() - style.WindowPadding.x - style.ItemSpacing.x) / 2;
        if (ImGui::Button("Remove", ImVec2(width, 0)))
        {
            manager.Remove(removing);
            removing.clear();
            removalOpened = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(width, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        {
            removing.clear();
            removalOpened = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    void AddonsMenu::Render()
    {
        ImGuiWindowFlags flags = ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoTitleBar;
        // stays behind the tool windows (Preferences, Player Loadouts...) when clicked
        flags |= ImGuiWindowFlags_NoBringToFrontOnFocus;
        if (ImGui::Begin("Addons", NULL, flags))
        {
            auto& manager = Addons::Manager::Get();
            const auto activity = manager.GetActivity();
            const auto views = manager.Views();
            DrawHeader(activity, !views.empty());
            for (const auto& view : views)
                DrawAddon(view, activity);
            DrawQuestion(activity);
            DrawRemoval();
        }
        ImGui::End();
    }
}  // namespace IWXMVM::UI
