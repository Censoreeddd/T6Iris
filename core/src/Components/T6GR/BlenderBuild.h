#pragma once

#include "Utilities/PathUtils.hpp"
#include <algorithm>
#include <cctype>
#include <fstream>
#include <nlohmann/json.hpp>
#include <optional>
#include <utility>

namespace IWXMVM::Components
{
    struct BlenderBuildSettings
    {
        std::filesystem::path blender;
        bool octane = false;
        bool requested = false;
        bool loaded = false;
        std::filesystem::path statusFile;

        static std::filesystem::path GameDirectory()
        {
            return PathUtils::GetCurrentGameDirectory();
        }

        static std::filesystem::path Script()
        {
            return GameDirectory() / L"Plugins/T6iris/t6gr/build_scene.py";
        }

        static std::filesystem::path RunnerScript()
        {
            return GameDirectory() / L"Plugins/T6iris/t6gr/build_take.ps1";
        }

        static std::filesystem::path AssetExporter()
        {
            return GameDirectory() / L"Plugins/T6iris/t6gr/oat/Unlinker.exe";
        }

        static std::filesystem::path Preferences()
        {
            return PathUtils::GetModPath() / L"t6gr-blender.json";
        }

        static std::string Lower(std::string value)
        {
            std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) {
                return static_cast<char>(std::tolower(c));
            });
            return value;
        }

        static std::optional<std::pair<std::filesystem::path, std::string>> ResolveMapZone(std::string_view mapId)
        {
            if (mapId.empty() || mapId.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") !=
                                     std::string_view::npos)
                return std::nullopt;

            const auto zoneFolder = GameDirectory() / L"zone/all";
            const auto wanted = Lower(std::string(mapId));
            std::optional<std::pair<std::filesystem::path, std::string>> best;
            std::size_t bestLength = 0;
            std::error_code error;
            for (std::filesystem::directory_iterator it(zoneFolder, error), end; !error && it != end; it.increment(error))
            {
                const auto& entry = *it;
                if (!entry.is_regular_file(error) || Lower(PathUtils::ToUtf8(entry.path().extension())) != ".ff")
                    continue;
                const auto size = entry.file_size(error);
                if (error || size < 1024)
                {
                    error.clear();
                    continue;
                }
                const auto stem = PathUtils::ToUtf8(entry.path().stem());
                const auto folded = Lower(stem);
                if (folded.size() > bestLength && wanted.find(folded) != std::string::npos)
                {
                    best = std::pair{entry.path(), stem};
                    bestLength = folded.size();
                }
            }
            if (best)
                return best;

            const auto exact = zoneFolder / PathUtils::FromUtf8(std::string(mapId) + ".ff");
            if (std::filesystem::is_regular_file(exact, error))
                return std::pair{exact, std::string(mapId)};
            return std::nullopt;
        }

        void Load()
        {
            if (std::exchange(loaded, true))
                return;
            std::ifstream input(Preferences());
            if (!input)
                return;
            try
            {
                const auto data = nlohmann::json::parse(input);
                blender = PathUtils::FromUtf8(data.value("blender", std::string{}));
                octane = data.value("octane", false);
            }
            catch (const std::exception& error)
            {
                LOG_WARN("Could not read the T6GR Blender setup: {}", error.what());
            }
        }

        void Save() const
        {
            const auto path = Preferences();
            auto temporary = path;
            temporary += L".partial";
            std::ofstream output(temporary);
            output << nlohmann::json{{"blender", PathUtils::ToUtf8(blender)}, {"octane", octane}}.dump(2);
            output.close();
            if (!output || !MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING))
                LOG_WARN("Could not save the T6GR Blender setup.");
        }

        bool Ready(std::string_view mapId = {}) const
        {
            std::error_code error;
            return std::filesystem::is_regular_file(blender, error) && ResolveMapZone(mapId).has_value() &&
                   std::filesystem::is_regular_file(Script(), error) &&
                   std::filesystem::is_regular_file(RunnerScript(), error) &&
                   std::filesystem::is_regular_file(AssetExporter(), error);
        }

        void Launch(const std::filesystem::path& take, std::string_view fallbackMapId = {})
        {
            const auto script = Script();
            std::ifstream mapFile(take.parent_path() / "map-id.txt");
            std::string mapId;
            std::getline(mapFile, mapId);
            if (mapId.empty())
                mapId.assign(fallbackMapId);
            const auto mapZone = ResolveMapZone(mapId);
            if (!mapZone)
                throw std::runtime_error("Could not match the active map to a BO2 zone under zone\\all.");
            if (!std::filesystem::is_regular_file(blender))
                throw std::runtime_error("Choose the Blender executable in Blender setup.");
            if (!std::filesystem::is_regular_file(script) || !std::filesystem::is_regular_file(RunnerScript()) ||
                !std::filesystem::is_regular_file(AssetExporter()))
                throw std::runtime_error("The T6GR Blender build scripts are missing from the Iris installation.");
            if (!std::filesystem::is_regular_file(take))
                throw std::runtime_error("The selected T6GR recording does not exist.");

            const auto quote = [](const std::filesystem::path& path) {
                return L"\"" + std::filesystem::absolute(path).lexically_normal().wstring() + L"\"";
            };
            const auto gameRoot = GameDirectory();
            const auto runner = RunnerScript();
            const auto zoneName = PathUtils::FromUtf8(mapZone->second).wstring();
            wchar_t systemFolder[MAX_PATH]{};
            const auto systemLength = GetSystemDirectoryW(systemFolder, MAX_PATH);
            if (!systemLength || systemLength >= MAX_PATH)
                throw std::runtime_error("Could not locate Windows PowerShell.");
            const auto executable = std::filesystem::path(systemFolder) / L"WindowsPowerShell/v1.0/powershell.exe";
            auto command = quote(executable) + L" -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -File " +
                           quote(runner) + L" -Take " + quote(take) + L" -GameRoot " + quote(gameRoot) +
                           L" -MapZone \"" + zoneName + L"\" -MapAsset \"" + zoneName + L"\" -Blender " +
                           quote(blender) + L" -BuildScene " + quote(script) +
                           (octane ? L" -Renderer OCTANE" : L" -Renderer CYCLES");

            statusFile = take.parent_path() / "blender-build.txt";
            {
                std::ofstream status(statusFile);
                if (!(status << "Preparing the BO2 map and Blender scene...\n"))
                    throw std::runtime_error("Could not write the Blender build status.");
            }

            STARTUPINFOW startup{};
            startup.cb = sizeof(startup);
            PROCESS_INFORMATION process{};
            std::wstring mutableCommand = command;
            if (!CreateProcessW(executable.c_str(), mutableCommand.data(), nullptr, nullptr, FALSE,
                                CREATE_NO_WINDOW, nullptr, gameRoot.c_str(), &startup, &process))
            {
                const auto error = GetLastError();
                std::ofstream(statusFile) << "Could not start the T6GR map build (Windows error " << error << ").\n";
                throw std::runtime_error("Could not start the T6GR map build.");
            }
            CloseHandle(process.hThread);
            CloseHandle(process.hProcess);
        }
    };
}
