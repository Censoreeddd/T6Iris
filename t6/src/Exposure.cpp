#include "StdInclude.hpp"
#include "Exposure.hpp"

#include "Addresses.hpp"
#include "CodeStub.hpp"

namespace IWXMVM::T6::Exposure
{
    namespace
    {
        using CodeStub::Stub;
        using CodeStub::WriteGameCode;

        // the lighting's exposure value, as 0x729AA0 keeps it (the view's lighting is at the view info's +0x77C)
        constexpr std::uint32_t LIGHTING_EXPOSURE = 0xDF0;

        // read by the function the game calls: the stops, the exposure value as the game made it, how often it ran
        volatile float stopsNow = 0.0f;
        volatile float gameExposure = 0.0f;
        volatile std::uint32_t runs = 0;
        bool installed = false;

        std::uint64_t saidAt = 0;
        float saidStops = 0.0f;
    }  // namespace

    void Install()
    {
        if (installed)
            return;
        // (the address of the addss's displacement; the instruction is the 8 bytes that end after it)
        const std::uintptr_t field = GetGameAddresses().exposureAdd();
        const std::uintptr_t site = field - 4;
        const auto* code = reinterpret_cast<const std::uint8_t*>(site);
        // addss xmm1, dword ptr [the constant 2]: F3 0F 58 0D, then its address
        if (IsBadReadPtr(code, 8) || code[0] != 0xF3 || code[1] != 0x0F || code[2] != 0x58 || code[3] != 0x0D)
        {
            LOG_WARN("T6: Global Lighting isn't offered: the code at {:#x} isn't the game's exposure as it was found",
                     site);
            return;
        }
        const std::uint32_t two = *reinterpret_cast<const std::uint32_t*>(field);

        // what the game's addss becomes a call to; xmm1 has the exposure value, ebx the lighting
        Stub stub(128);
        stub.Byte(0x9C);                                            // pushfd
        stub.Byte(0xFF).Byte(0x05).At(&runs);                       // inc dword ptr [runs]
        stub.Byte(0x9D);                                            // popfd
        stub.Byte(0xF3).Byte(0x0F).Byte(0x11).Byte(0x0D).At(&gameExposure);  // movss [gameExposure], xmm1
        stub.Byte(0xF3).Byte(0x0F).Byte(0x5C).Byte(0x0D).At(&stopsNow);      // subss xmm1, [stopsNow]
        // movss dword ptr [ebx + the lighting's exposure value], xmm1
        stub.Byte(0xF3).Byte(0x0F).Byte(0x11).Byte(0x8B).Word(LIGHTING_EXPOSURE);
        stub.Byte(0xF3).Byte(0x0F).Byte(0x58).Byte(0x0D).Word(two);          // addss xmm1, [the constant 2]
        stub.Byte(0xC3);                                                      // ret
        if (!stub.Ok())
        {
            LOG_WARN("T6: Global Lighting isn't offered: no memory for the function that does it");
            return;
        }
        stub.Finish();

        // the game's addss (8 bytes) becomes a call to it and three nops
        const auto relative = static_cast<std::uint32_t>(stub.Address() - (site + 5));
        const std::uint8_t patch[8] = {0xE8,
                                       static_cast<std::uint8_t>(relative),
                                       static_cast<std::uint8_t>(relative >> 8),
                                       static_cast<std::uint8_t>(relative >> 16),
                                       static_cast<std::uint8_t>(relative >> 24),
                                       0x90,
                                       0x90,
                                       0x90};
        if (!WriteGameCode(site, patch, sizeof(patch)))
        {
            LOG_WARN("T6: Global Lighting isn't offered: the code at {:#x} can't be written", site);
            return;
        }
        installed = true;
        LOG_DEBUG("T6: Global Lighting moves the game's exposure value where it makes the light's scale ({:#x})", site);
    }

    bool IsInstalled()
    {
        return installed;
    }

    void Set(float stops)
    {
        stops = std::isfinite(stops) ? std::clamp(stops, -MAX_STOPS, MAX_STOPS) : 0.0f;
        stopsNow = stops;
        if (!installed || std::abs(stops - saidStops) < 0.001f)
            return;
        // (said as it changes, at most once a second: a drag changes it each frame)
        const auto now = GetTickCount64();
        if (now - saidAt < 1000)
            return;
        saidAt = now;
        saidStops = stops;
        LOG_DEBUG("T6: Global Lighting {:+.2f} stops (the game's exposure value was {:.2f} when it last set the "
                  "lighting, {} times so far)",
                  stops, static_cast<float>(gameExposure), static_cast<std::uint32_t>(runs));
    }

    float Get()
    {
        return stopsNow;
    }
}  // namespace IWXMVM::T6::Exposure
