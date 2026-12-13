#include "StdInclude.hpp"
#include "ApertureImage.hpp"

namespace IWXMVM::Components::ApertureImage
{
    namespace
    {
        std::mutex mutex;
        Settings current;
        std::string errorPath, errorText;
    }  // namespace

    Settings GetSettings()
    {
        std::lock_guard lock(mutex);
        return current;
    }

    void SetSettings(const Settings& settings)
    {
        std::lock_guard lock(mutex);
        current = settings;
    }

    void SetImageError(const std::string& path, const std::string& error)
    {
        std::lock_guard lock(mutex);
        errorPath = path;
        errorText = error;
    }

    std::string GetImageError(const std::string& path)
    {
        std::lock_guard lock(mutex);
        return path == errorPath ? errorText : std::string();
    }
}  // namespace IWXMVM::Components::ApertureImage
