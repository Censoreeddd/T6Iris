#include "StdInclude.hpp"
#include "PathUtils.hpp"

#include "Mod.hpp"
#include "Setup/Folders.hpp"

#include <cstring>

namespace IWXMVM::PathUtils
{
    std::string GetCurrentExecutablePath()
    {
        char buffer[MAX_PATH];
        auto result = GetModuleFileName(NULL, buffer, MAX_PATH);
        if (!result)
        {
            LOG_ERROR("GetModuleFileName failed with result {}", result);
        }

        return buffer;
    }

    std::string GetCurrentGameDirectory()
    {
        std::filesystem::path executablePath = GetCurrentExecutablePath();
        return executablePath.parent_path().string();
    }

    std::filesystem::path GetModPath()
    {
        static const auto folder = [] {
            const auto user = Mod::GetGameInterface()->GetUserDirectory();
            const auto local = std::filesystem::path(getenv("LOCALAPPDATA"));
            // the paths in its files under either old folder move with them
            const std::vector<Setup::FolderRename> renames = {
                {user / Setup::OLD_MOD_FOLDER, user / Setup::MOD_FOLDER},
                {local / Setup::OLD_LAUNCHER_FOLDER, local / Setup::LAUNCHER_FOLDER}};
            const auto move = Setup::MoveFolder(renames[0], renames);
            if (move.moved)
                LOG_INFO("Moved the mod's folder from {} to {} ({} files with paths in it rewritten)",
                         renames[0].from.string(), move.folder.string(), move.rewritten.size());
            if (!move.problem.empty())
                LOG_WARN("The mod's folder: {}", move.problem);
            LOG_INFO("The mod's folder is {}", move.folder.string());
            return move.folder;
        }();
        return folder;
    }

    std::string ToUtf8(const std::filesystem::path& path)
    {
        const auto wide = path.wstring();
        if (wide.empty())
            return {};
        const int size = WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()), nullptr, 0,
                                             nullptr, nullptr);
        if (size <= 0)
            return path.string();
        std::string text(static_cast<std::size_t>(size), '\0');
        WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()), text.data(), size, nullptr,
                            nullptr);
        return text;
    }

    std::filesystem::path FromUtf8(const std::string& text)
    {
        if (text.empty())
            return {};
        // (a path saved before they were UTF-8 is in the system's code page: read it as that)
        for (const UINT codePage : {static_cast<UINT>(CP_UTF8), static_cast<UINT>(CP_ACP)})
        {
            const DWORD flags = codePage == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0;
            const int size = MultiByteToWideChar(codePage, flags, text.c_str(), static_cast<int>(text.size()), nullptr, 0);
            if (size <= 0)
                continue;
            std::wstring wide(static_cast<std::size_t>(size), L'\0');
            MultiByteToWideChar(codePage, flags, text.c_str(), static_cast<int>(text.size()), wide.data(), size);
            return std::filesystem::path(wide);
        }
        return std::filesystem::path(text);
    }

    namespace
    {
        std::wstring ToWide(const char* text)
        {
            if (!text)
                return {};
            const int size = MultiByteToWideChar(CP_ACP, 0, text, -1, nullptr, 0);
            if (size <= 1)
                return {};
            std::wstring wide(static_cast<std::size_t>(size), L'\0');
            MultiByteToWideChar(CP_ACP, 0, text, -1, wide.data(), size);
            wide.resize(static_cast<std::size_t>(size) - 1);
            return wide;
        }
    }  // namespace

    std::optional<std::filesystem::path> OpenFileDialog(bool saveDialog, DWORD flags, const char* filterString,
                                                        const char* extension,
                                                        std::optional<std::filesystem::path> initialDir)
    {
        // (the wide dialog: the narrow one turns a letter outside the system's code page into a '?')
        std::wstring filter;
        if (filterString)
        {
            // (pairs of strings, each ended by a null, the list by a second null)
            for (const char* at = filterString; *at;)
            {
                const auto length = std::strlen(at);
                filter += ToWide(at);
                filter.push_back(L'\0');
                at += length + 1;
            }
            filter.push_back(L'\0');
        }
        const auto defaultExtension = ToWide(extension);
        const auto directory = initialDir.has_value() ? initialDir.value().wstring() : std::wstring();

        std::vector<wchar_t> file(32768, L'\0');

        OPENFILENAMEW ofn = {};
        ofn.lStructSize = sizeof(ofn);
        ofn.lpstrFile = file.data();
        ofn.nMaxFile = static_cast<DWORD>(file.size());
        ofn.lpstrFilter = filter.empty() ? nullptr : filter.c_str();
        ofn.nFilterIndex = 1;
        ofn.Flags = flags;
        ofn.lpstrDefExt = defaultExtension.empty() ? nullptr : defaultExtension.c_str();
        if (!directory.empty())
            ofn.lpstrInitialDir = directory.c_str();

        BOOL result;
        if (saveDialog)
            result = GetSaveFileNameW(&ofn);
        else
            result = GetOpenFileNameW(&ofn);

        if (result == TRUE)
        {
            return std::filesystem::path(std::wstring(file.data()));
        }
        else
        {
            return std::nullopt;
        }
    }

    std::optional<std::filesystem::path> OpenFileDialogWide(bool saveDialog, DWORD flags, const wchar_t* filter,
                                                             const wchar_t* extension,
                                                             std::optional<std::filesystem::path> initialDir)
    {
        std::vector<wchar_t> file(32768);
        OPENFILENAMEW dialog{};
        dialog.lStructSize = sizeof(dialog);
        dialog.hwndOwner = GetActiveWindow();
        dialog.lpstrFilter = filter;
        dialog.nFilterIndex = 1;
        dialog.lpstrDefExt = extension;
        dialog.lpstrFile = file.data();
        dialog.nMaxFile = static_cast<DWORD>(file.size());
        dialog.lpstrInitialDir = initialDir && !initialDir->empty() ? initialDir->c_str() : nullptr;
        dialog.Flags = flags | OFN_NOCHANGEDIR;

        if (saveDialog ? GetSaveFileNameW(&dialog) : GetOpenFileNameW(&dialog))
            return std::filesystem::path(file.data());
        if (const auto error = CommDlgExtendedError())
            throw std::runtime_error(std::format("Windows file dialog failed (code {})", error));
        return std::nullopt;
    }

    // TODO: Unicode directories will break this
    std::optional<std::filesystem::path> OpenFolderBrowseDialog()
    {
        std::optional<std::filesystem::path> result = std::nullopt;

        // Create FileOpenDialog object
        IFileOpenDialog* pFileOpen = nullptr;
        HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_IFileOpenDialog,
                                      reinterpret_cast<void**>(&pFileOpen));

        if (SUCCEEDED(hr))
        {
            // Set options to allow only folder selection
            FILEOPENDIALOGOPTIONS options = {};
            hr = pFileOpen->GetOptions(&options);
            hr = pFileOpen->SetOptions(options | FOS_PICKFOLDERS);

            // Convert path to wchar string
            const std::string charPath = PathUtils::GetCurrentGameDirectory();
            const std::size_t convertedChars = mbstowcs(nullptr, charPath.c_str(), charPath.length());
            wchar_t* wcharPath = new wchar_t[convertedChars + 1];
            mbstowcs(wcharPath, charPath.c_str(), convertedChars + 1);

            // Set an initial folder
            IShellItem* pInitialFolder = nullptr;
            if (wcharPath)
            {
                hr = SHCreateItemFromParsingName(wcharPath, nullptr, IID_PPV_ARGS(&pInitialFolder));
                if (SUCCEEDED(hr))
                {
                    pFileOpen->SetFolder(pInitialFolder);
                    pInitialFolder->Release();
                }
            }
            delete[] wcharPath;

            // Show the dialog
            hr = pFileOpen->Show(NULL);

            // Get the selected folder path
            if (SUCCEEDED(hr))
            {
                IShellItem* pItem = nullptr;
                hr = pFileOpen->GetResult(&pItem);
                if (SUCCEEDED(hr))
                {
                    PWSTR pszFilePath = nullptr;
                    hr = pItem->GetDisplayName(SIGDN_FILESYSPATH, &pszFilePath);

                    if (SUCCEEDED(hr))
                    {
                        result = std::filesystem::path(pszFilePath);
                    }

                    CoTaskMemFree(pszFilePath);
                    pItem->Release();
                }
            }
            pFileOpen->Release();
        }

        return result;
    }
}  // namespace IWXMVM::PathUtils