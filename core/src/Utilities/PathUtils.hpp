#pragma once

namespace IWXMVM::PathUtils
{
    std::string GetCurrentExecutablePath();
    std::string GetCurrentGameDirectory();
    // The mod's folder in the game's user folder: iris, moved there from IWXMVM (its name before Iris Studio) the
    // first time it is asked for; IWXMVM while that folder can't be moved (Setup/Folders.hpp)
    std::filesystem::path GetModPath();
    // A path as the UTF-8 text kept in the settings and project files (a letter outside the system's code page
    // survives it), and back: text that isn't UTF-8 (a path saved before this) is read in the system's code page
    std::string ToUtf8(const std::filesystem::path& path);
    std::filesystem::path FromUtf8(const std::string& text);
    std::optional<std::filesystem::path> OpenFileDialog(bool saveDialog, DWORD flags, const char* filterString,
                                                        const char* extension, 
                                                        std::optional<std::filesystem::path> initialDir = std::nullopt);
    // Native Unicode paths. Cancellation returns an empty optional, a dialog failure throws.
    std::optional<std::filesystem::path> OpenFileDialogWide(bool saveDialog, DWORD flags, const wchar_t* filter,
                                                            const wchar_t* extension,
                                                            std::optional<std::filesystem::path> initialDir = std::nullopt);
    std::optional<std::filesystem::path> OpenFolderBrowseDialog();
}  // namespace IWXMVM::PathUtils