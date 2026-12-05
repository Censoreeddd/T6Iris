#pragma once

#include <cstdint>
#include <format>
#include <string>
#include <string_view>

namespace IWXMVM::Components
{
    // A stable non-cryptographic content identifier across process runs and renamed/moved files.
    class TakeDigest
    {
      public:
        void Append(std::string_view bytes)
        {
            for (unsigned char byte : bytes)
            {
                value ^= byte;
                value *= 1099511628211ull;
            }
        }
        std::string Hex() const { return std::format("{:016x}", value); }

      private:
        std::uint64_t value = 14695981039346656037ull;
    };
}
