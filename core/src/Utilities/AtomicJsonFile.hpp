#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <nlohmann/json.hpp>

namespace IWXMVM::AtomicJsonFile
{
    template <class Produce>
    void WriteStream(const std::filesystem::path& path, Produce produce)
    {
        // Reserve private staging space on the destination volume, including when two editors export together.
        std::filesystem::path staging;
        for (std::uint32_t index = 0; ; ++index)
        {
            staging = path.parent_path() / (".iris-json-write-" + std::to_string(index));
            std::error_code ec;
            if (std::filesystem::create_directory(staging, ec))
                break;
            if (ec && ec != std::errc::file_exists)
                throw std::filesystem::filesystem_error("Cannot prepare JSON export", staging, ec);
            if (index == std::numeric_limits<std::uint32_t>::max())
                throw std::runtime_error("Cannot reserve temporary space for the export.");
        }

        const auto temporary = staging / "data";
        std::error_code cleanup;
        try
        {
            std::ofstream stream;
            stream.exceptions(std::ios::badbit | std::ios::failbit);
            stream.open(temporary, std::ios::binary);
            produce(stream);
            stream.close();
            std::filesystem::rename(temporary, path);
        }
        catch (...)
        {
            std::filesystem::remove(temporary, cleanup);
            std::filesystem::remove(staging, cleanup);
            throw;
        }
        std::filesystem::remove(staging, cleanup);
    }
    inline void Write(const std::filesystem::path& path, const nlohmann::json& document)
    {
        WriteStream(path, [&](std::ostream& out) { out << document.dump(2) << '\n'; });
    }
}
