#include "StdInclude.hpp"
#include "Configuration.hpp"

#include <mutex>

#include "Utilities/PathUtils.hpp"
#include "InputConfiguration.hpp"
#include "PreferencesConfiguration.hpp"

namespace IWXMVM
{
    void Configuration::Initialize()
    {
        auto configPath = GetUserConfigPath();
        if (!std::filesystem::exists(configPath.parent_path()))
        {
            std::filesystem::create_directories(configPath.parent_path());
        }

        std::ifstream configFile(configPath);
        if (!configFile.is_open())
        {
            Write();
            configFile.open(configPath);
        }

        try
        {
            nlohmann::json config = nlohmann::json::parse(configFile);
            // (saved before there were versions: 1)
            std::int32_t bindsVersion = 1;
            ReadValueInto(config, NODE_KEYBINDS_VERSION, bindsVersion);
            InputConfiguration::Get().Deserialize(config[NODE_KEYBINDS], bindsVersion);
            PreferencesConfiguration::Get().Deserialize(config[NODE_PREFERENCES]);
        }
        catch (const std::exception& e)
        {
            LOG_ERROR("Failed to parse config file ({})", e.what());
        }

        configFile.close();

        Write();
    }

    void Configuration::Write(bool quiet)
    {
        TryWrite(quiet);
    }

    namespace
    {
        void WriteJson(const std::filesystem::path& path, const nlohmann::json& value)
        {
            const auto text = value.dump(4);
            auto temporary = path;
            temporary += "." + std::to_string(GetCurrentProcessId()) + ".tmp";
            std::ofstream file;
            file.exceptions(std::ios::failbit | std::ios::badbit);
            file.open(temporary);
            try
            {
                file << text;
                file.close();
                std::filesystem::rename(temporary, path);
            }
            catch (...)
            {
                file.exceptions(std::ios::goodbit);
                if (file.is_open())
                    file.close();
                std::error_code ignored;
                std::filesystem::remove(temporary, ignored);
                throw;
            }
        }

        // An exclusive handle to this folder's lock file serializes reads and edits across processes.
        // Windows releases the handle if an editor exits unexpectedly. Leave the marker in place.
        class SavedLayoutsLock
        {
          public:
            explicit SavedLayoutsLock(const std::filesystem::path& folder)
            {
                const auto path = folder / "saved-layouts.lock";
                const auto deadline = GetTickCount64() + 500;
                for (;;)
                {
                    file = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                                       FILE_ATTRIBUTE_NORMAL, nullptr);
                    if (file != INVALID_HANDLE_VALUE)
                        return;
                    const auto error = GetLastError();
                    if (error != ERROR_SHARING_VIOLATION || GetTickCount64() >= deadline)
                        throw std::system_error(static_cast<int>(error), std::system_category(), "Open layout lock");
                    Sleep(10);
                }
            }
            SavedLayoutsLock(const SavedLayoutsLock&) = delete;
            SavedLayoutsLock& operator=(const SavedLayoutsLock&) = delete;
            ~SavedLayoutsLock() { CloseHandle(file); }

          private:
            HANDLE file = INVALID_HANDLE_VALUE;
        };

        UI::SavedLayouts::Collection ReadLayoutFile(const std::filesystem::path& path)
        {
            if (!std::filesystem::exists(path))
                return {};
            std::ifstream file(path);
            const auto document = nlohmann::json::parse(file);
            if (!document.is_object() || document.value("version", 0) != 1 ||
                !document.contains("saved") || !document.at("saved").is_object())
                throw std::runtime_error("Unknown saved layout file format");
            auto layouts = UI::SavedLayouts::Read(document);
            if (layouts.size() != document.at("saved").size())
                throw std::runtime_error("Invalid saved layout data");
            return layouts;
        }
    }  // namespace

    bool Configuration::TryWrite(bool quiet)
    {
        static std::mutex writer;
        const std::lock_guard lock(writer);
        try
        {
            nlohmann::json config;
            InputConfiguration::Get().Serialize(config[NODE_KEYBINDS]);
            config[NODE_KEYBINDS_VERSION] = InputConfiguration::BINDS_VERSION;
            PreferencesConfiguration::Get().Serialize(config[NODE_PREFERENCES]);
            const auto path = GetUserConfigPath();
            WriteJson(path, config);
            if (!quiet)
                LOG_INFO("Wrote config to {}", path.string());
            return true;
        }
        catch (const std::exception& e)
        {
            LOG_ERROR("Could not save config: {}", e.what());
            return false;
        }
    }

    bool Configuration::ReloadSavedLayouts()
    {
        try
        {
            const auto folder = GetUserConfigPath().parent_path();
            const SavedLayoutsLock lock(folder);
            PreferencesConfiguration::Get().savedLayouts = ReadLayoutFile(folder / "saved-layouts.json");
            return true;
        }
        catch (const std::exception& e)
        {
            LOG_ERROR("Could not read saved layouts: {}", e.what());
            return false;
        }
    }

    const char* Configuration::CommitSavedLayouts(const UI::SavedLayouts::Collection& desired)
    {
        try
        {
            const auto folder = GetUserConfigPath().parent_path();
            const SavedLayoutsLock lock(folder);
            const auto path = folder / "saved-layouts.json";
            auto disk = ReadLayoutFile(path);
            auto& cached = PreferencesConfiguration::Get().savedLayouts;
            const auto result = UI::SavedLayouts::Merge(cached, desired, disk);
            if (result != UI::SavedLayouts::MergeResult::Saved)
            {
                cached.swap(disk);
                return result == UI::SavedLayouts::MergeResult::Full
                    ? "The saved layout list is full. Remove a layout and try again."
                    : "Another editor changed this layout. The list was refreshed; review it and retry.";
            }
            WriteJson(path, {{"version", 1}, {"saved", UI::SavedLayouts::Write(disk)}});
            cached.swap(disk);
            return nullptr;
        }
        catch (const std::exception& e)
        {
            LOG_ERROR("Could not save layouts: {}", e.what());
            return "Could not save layouts. See IWXMVM.log and check write access to the iris folder.";
        }
    }

    std::filesystem::path Configuration::GetUserConfigPath()
    {
        return PathUtils::GetModPath() / "config.json";
    }
}  // namespace IWXMVM