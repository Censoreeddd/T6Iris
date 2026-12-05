#pragma once

#include <cstdint>
#include <filesystem>
#include <limits>
#include <string>
#include <system_error>

namespace IWXMVM::Components
{
    // One directory per image-sequence take, shared by all its numbered passes.
    // Claim it with create_directory itself, so simultaneous recorders cannot share it.
    inline std::filesystem::path PrepareCaptureOutputDirectory(const std::filesystem::path& root,
                                                               bool imageSequence, std::error_code& error)
    {
        std::filesystem::create_directories(root, error);
        if (error)
            return {};
        if (!imageSequence)
            return root;

        for (std::uint64_t number = 1; number < std::numeric_limits<std::uint64_t>::max(); ++number)
        {
            const auto take = root / ("Take " + std::to_string(number));
            if (std::filesystem::create_directory(take, error))
                return take;
            // An existing directory gives false with no error; a file occupying the name gives file_exists.
            if (error && error != std::errc::file_exists)
                return {};
        }

        error = std::make_error_code(std::errc::no_space_on_device);
        return {};
    }
}
