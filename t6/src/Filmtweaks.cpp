#include "StdInclude.hpp"
#include "Filmtweaks.hpp"

#include "Addresses.hpp"
#include "Utilities/HookManager.hpp"

namespace IWXMVM::T6::Filmtweaks
{
    namespace
    {
        // refdef + 0x90: the grade, as the frame has it at +0x24 (0x72B7B0's rep movsd of 0x44 dwords)
        constexpr std::uintptr_t REFDEF_FILM = 0x90;
        constexpr std::uintptr_t FILM_ENABLE = 0x00;
        constexpr std::uintptr_t FILM_VECTORS = 0x04;
        enum Vector : std::size_t
        {
            RANGE_START = 0,
            RANGE_END = 1,
            SHADOWS = 2,     // three rows: red, green, blue
            MIDTONES = 5,
            HIGHLIGHTS = 8,
            FINAL_GAIN = 11,
            FINAL_SATURATION = 12,
            FINAL_BLEND = 13,
            VECTOR_COUNT = 14,
        };

        std::mutex mutex;
        Types::Filmtweaks settings{};
        bool loggedMap = false;

        glm::vec4* Vectors(std::uint8_t* film)
        {
            return reinterpret_cast<glm::vec4*>(film + FILM_VECTORS);
        }

        // the editor's matrix for a range: desaturated towards the luma, contrast about the middle grey, brightness
        // added, tinted by row, inverted last
        std::array<glm::vec4, 3> EditorMatrix(const Types::Filmtweaks& f, glm::vec3 tint)
        {
            constexpr glm::vec3 luma(0.299f, 0.587f, 0.114f);
            std::array<glm::vec4, 3> rows{};
            for (int row = 0; row < 3; ++row)
            {
                glm::vec3 weights = luma * f.desaturation;
                weights[row] += 1.0f - f.desaturation;
                weights *= f.contrast;
                float offset = 0.5f * (1.0f - f.contrast) + f.brightness;
                weights *= tint[row];
                offset *= tint[row];
                if (f.invert)
                {
                    weights = -weights;
                    offset = 1.0f - offset;
                }
                rows[row] = glm::vec4(weights, offset);
            }
            return rows;
        }

        // ours after the map's: out = T(M(c)), both rows of (weights, offset)
        void Compose(glm::vec4* mapRows, const std::array<glm::vec4, 3>& editor)
        {
            std::array<glm::vec4, 3> result{};
            for (int j = 0; j < 3; ++j)
            {
                glm::vec4 row(0.0f, 0.0f, 0.0f, editor[j].w);
                for (int i = 0; i < 3; ++i)
                    row += editor[j][i] * mapRows[i];
                // (the map's offset goes through the editor's weights too, the editor's offset added once)
                result[j] = row;
            }
            for (int j = 0; j < 3; ++j)
                mapRows[j] = result[j];
        }

        void Apply(std::uint8_t* film)
        {
            Types::Filmtweaks f;
            {
                std::lock_guard lock(mutex);
                f = settings;
            }
            if (!f.enabled)
                return;

            auto vectors = Vectors(film);
            const bool mapGrades = film[FILM_ENABLE] != 0;
            if (!loggedMap)
            {
                loggedMap = true;
                std::string values;
                for (std::size_t i = 0; i < VECTOR_COUNT; ++i)
                    values += std::format(" ({:.2f} {:.2f} {:.2f} {:.2f})", vectors[i].x, vectors[i].y, vectors[i].z,
                                          vectors[i].w);
                LOG_DEBUG("T6: the map's grade: enable {}, {}", film[FILM_ENABLE], values);
            }
            // a map without its own grade: the game's neutral one (the vc_ dvars' defaults) to start from
            if (!mapGrades)
            {
                vectors[RANGE_START] = glm::vec4(0.0f, 0.5f, 0.0f, 0.75f);
                vectors[RANGE_END] = glm::vec4(0.5f, 1.0f, 0.25f, 1.0f);
                for (const auto range : {SHADOWS, MIDTONES, HIGHLIGHTS})
                    for (int row = 0; row < 3; ++row)
                    {
                        glm::vec4 identity(0.0f);
                        identity[row] = 1.0f;
                        vectors[range + row] = identity;
                    }
                vectors[FINAL_GAIN] = glm::vec4(1.0f);
                vectors[FINAL_SATURATION] = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
                vectors[FINAL_BLEND] = glm::vec4(0.0f);
                film[FILM_ENABLE] = 1;
            }
            Compose(&vectors[SHADOWS], EditorMatrix(f, f.tintDark));
            Compose(&vectors[MIDTONES], EditorMatrix(f, (f.tintDark + f.tintLight) * 0.5f));
            Compose(&vectors[HIGHLIGHTS], EditorMatrix(f, f.tintLight));
        }

        typedef void(__cdecl* SetupFilm_t)(void* frame, std::uint8_t* refdef, void* other);
        SetupFilm_t SetupFilm_Trampoline = nullptr;
        // the grade copied (0x44 dwords): changed for the call, put back after it, so it's never changed twice
        constexpr std::size_t FILM_SIZE = 0x44 * 4;
        void __cdecl SetupFilm_Hook(void* frame, std::uint8_t* refdef, void* other)
        {
            if (!refdef)
            {
                SetupFilm_Trampoline(frame, refdef, other);
                return;
            }
            std::array<std::uint8_t, FILM_SIZE> original;
            std::memcpy(original.data(), refdef + REFDEF_FILM, FILM_SIZE);
            Apply(refdef + REFDEF_FILM);
            SetupFilm_Trampoline(frame, refdef, other);
            std::memcpy(refdef + REFDEF_FILM, original.data(), FILM_SIZE);
        }
    }  // namespace

    void Install()
    {
        HookManager::CreateHook(GetGameAddresses().setupFilm(), reinterpret_cast<std::uintptr_t>(SetupFilm_Hook),
                                reinterpret_cast<std::uintptr_t*>(&SetupFilm_Trampoline));
    }

    void Set(const Types::Filmtweaks& filmtweaks)
    {
        std::lock_guard lock(mutex);
        if (filmtweaks.enabled && !settings.enabled)
            loggedMap = false;
        settings = filmtweaks;
    }
}  // namespace IWXMVM::T6::Filmtweaks
