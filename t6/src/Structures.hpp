#pragma once
#include "StdInclude.hpp"

namespace IWXMVM::T6::Structures
{
    union DvarValue
    {
        bool enabled;
        std::int32_t integer;
        std::uint32_t unsignedInt;
        float value;
        float vector[4];
        const char* string;
        std::uint8_t color[4];
    };
    static_assert(sizeof(DvarValue) == 0x10);

    // T6 numbers them from 1, unlike T5 (bool 0). Seen in t6mpv43.exe: Dvar_RegisterBool passes 1 (in_mouse,
    // cl_ingame), Dvar_RegisterFloat 2 (cg_fov, timescale), the vec3 one 4 (r_lightTweakSunDirection), the int one 6
    // (com_maxfps), the enum one 7 (r_mode). The rest follow that order.
    enum dvarType_t : std::int32_t
    {
        DVAR_TYPE_INVALID = 0,
        DVAR_TYPE_BOOL = 1,
        DVAR_TYPE_FLOAT = 2,
        DVAR_TYPE_FLOAT_2 = 3,
        DVAR_TYPE_FLOAT_3 = 4,
        DVAR_TYPE_FLOAT_4 = 5,
        DVAR_TYPE_INT = 6,
        DVAR_TYPE_ENUM = 7,
        DVAR_TYPE_STRING = 8,
        DVAR_TYPE_COLOR = 9,
    };

    // As T5's up to the values; the hash chain's link moved (Dvar_FindMalleableVar, 0x8C88E0). Dvar_GetBool reads
    // type at 0x10 and the value at 0x18.
    struct dvar_t
    {
        const char* name;          // 0x00
        std::uint8_t _unk04[4];    // 0x04
        std::int32_t hash;         // 0x08
        std::uint32_t flags;       // 0x0C
        std::int32_t type;         // 0x10, dvarType_t
        bool modified;             // 0x14
        std::uint8_t _unk15[3];    // 0x15
        DvarValue current;         // 0x18
        DvarValue latched;         // 0x28
        DvarValue reset;           // 0x38
        std::uint8_t _unk48[0x10]; // 0x48
        dvar_t* hashNext;          // 0x58
    };
    static_assert(offsetof(dvar_t, hash) == 0x08);
    static_assert(offsetof(dvar_t, type) == 0x10);
    static_assert(offsetof(dvar_t, current) == 0x18);
    static_assert(offsetof(dvar_t, hashNext) == 0x58);

    // KEYCATCH_* as T5 has them; console, UI and chat are tested the same way in T6's CL_MouseEvent and key code
    constexpr std::int32_t KEYCATCH_CONSOLE = 0x1;
    constexpr std::int32_t KEYCATCH_UI = 0x10;
    constexpr std::int32_t KEYCATCH_MESSAGE = 0x20;
}  // namespace IWXMVM::T6::Structures
