#include "StdInclude.hpp"
#include "TheaterProbe.hpp"

#include "Functions.hpp"

namespace IWXMVM::T6::TheaterProbe
{
    namespace
    {
        constexpr std::uint32_t T6MPV43_TIMESTAMP = 0x536E3FB4;

        constexpr std::uintptr_t DEMO_STATE = 0x30D3404;   // 2 while a film plays (every theater command checks it)
        constexpr std::uintptr_t DEMO_STATE_PREV = 0x30D3400;
        constexpr std::uintptr_t THEATER = 0x3183A00;      // pointer to the playback structure
        constexpr std::uintptr_t THEATER_FLAG = 0x3183A04; // byte
        constexpr std::uintptr_t CG_COUNT = 0x11C7D6C;
        constexpr std::uintptr_t CG_ARRAY = 0x11C7D74;     // the seek code takes cg from here

        constexpr std::uintptr_t KEYFRAMES = 0x60580;      // 0x30 bytes each
        constexpr std::uintptr_t KEYFRAME_SIZE = 0x30;

        bool IsKnownBuild()
        {
            static const bool known = [] {
                const auto base = reinterpret_cast<const std::uint8_t*>(GetModuleHandleA(nullptr));
                const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
                const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
                return nt->FileHeader.TimeDateStamp == T6MPV43_TIMESTAMP;
            }();
            return known;
        }

        // a 32-bit value at an address that may not be readable
        bool Read(std::uintptr_t address, std::uint32_t& value)
        {
            if (address < 0x10000)
                return false;
#if defined(_MSC_VER)
            __try
            {
                value = *reinterpret_cast<const volatile std::uint32_t*>(address);
                return true;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return false;
            }
#else
            value = *reinterpret_cast<const volatile std::uint32_t*>(address);
            return true;
#endif
        }

        std::string Field(const char* name, std::uintptr_t address)
        {
            std::uint32_t value = 0;
            if (!Read(address, value))
                return std::format("{}=?", name);
            return std::format("{}={}", name, static_cast<std::int32_t>(value));
        }

        std::uint32_t lastState = 0xFFFFFFFF;
        std::uint64_t lastLog = 0;
    }  // namespace

    void OnFrame()
    {
        if (!IsKnownBuild())
            return;

        std::uint32_t state = 0;
        if (!Read(DEMO_STATE, state))
            return;

        const auto now = GetTickCount64();
        const bool changed = state != lastState;
        if (!changed && (state != 2 || now - lastLog < 1000))
            return;
        lastState = state;
        lastLog = now;

        std::uint32_t theater = 0, cg = 0, flag = 0;
        Read(THEATER, theater);
        Read(CG_ARRAY, cg);
        Read(THEATER_FLAG, flag);

        std::string line = std::format("T6 probe: demoState={}{} {} theater={:#x} flag={} {}", state,
                                       changed ? " (changed)" : "", Field("prev", DEMO_STATE_PREV), theater,
                                       flag & 0xFF, Field("cgCount", CG_COUNT));
        if (theater)
        {
            line += " | " + Field("t+63490", theater + 0x63490) + " " + Field("t+634a0", theater + 0x634A0) + " " +
                    Field("t+6057c", theater + 0x6057C) + " " + Field("t+101710", theater + 0x101710) + " " +
                    Field("t+00", theater + 0x0) + " " + Field("t+04", theater + 0x4);

            std::uint32_t count = 0;
            Read(theater + 0x63490, count);
            for (std::uint32_t i : {0u, 1u, 2u, count > 0 && count < 4096 ? count - 1 : 0u, count < 4096 ? count : 0u})
            {
                const auto entry = theater + KEYFRAMES + i * KEYFRAME_SIZE;
                line += std::format(" | kf[{}]:", i);
                for (std::uintptr_t offset = 0; offset < 0x18; offset += 4)
                    line += " " + Field(std::format("+{:x}", offset).c_str(), entry + offset);
            }
        }
        if (cg)
        {
            line += " | cg:";
            for (std::uintptr_t offset : {0x0u, 0x4u, 0x8u, 0x48u, 0x4Cu, 0x50u, 0x54u, 0x58u, 0x5Cu, 0x60u, 0x64u})
                line += " " + Field(std::format("+{:x}", offset).c_str(), cg + offset);
        }

        const auto demo_pause = Functions::FindDvar("demo_pause");
        const auto timescale = Functions::FindDvar("timescale");
        line += std::format(" | demo_pause={} timescale={}", demo_pause ? demo_pause->current.enabled : false,
                            timescale ? timescale->current.value : -1.0f);

        LOG_INFO("{}", line);
    }
}  // namespace IWXMVM::T6::TheaterProbe
