#pragma once
#include "StdInclude.hpp"
#include <cstddef>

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
        // (10 int64); three floats of a colour in linear light, as the renderer takes it: r_lightTweakSunColor is one,
        // registered at 0x5C5050 as type 11
        DVAR_TYPE_LINEAR_COLOR_RGB = 11,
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

    // The view CG_CalcViewValues builds (0x7D7120), in cg ([0x113F18C]) at 0x4D8A0. Like T5's refdef_t up to the
    // fov: here it's at 0x20 (cg_fov, 65, seen in the game) and the origin follows it at 0x24. CG_CalcViewValues
    // writes the origin at 0x24-0x2C, the view angles to cg+0x648F0 and the axis from them (AnglesToAxis, 0x571A10).
    // tan(fov/2) for x and y were 0.8494 and 0.4778 on a 16:9 screen (cg_fov 65, which BO2 widens to ~80.7 degrees).
    struct refdef_t
    {
        std::int32_t x;              // 0x00
        std::int32_t y;              // 0x04
        std::int32_t width;          // 0x08
        std::int32_t height;         // 0x0C
        float tanHalfFovX;           // 0x10
        float tanHalfFovY;           // 0x14
        std::uint8_t _unk18[8];      // 0x18
        float fov;                   // 0x20
        float vieworg[3];            // 0x24
        std::uint8_t _unk30[4];      // 0x30
        float viewaxis[3][3];        // 0x34
    };
    static_assert(offsetof(refdef_t, tanHalfFovX) == 0x10);
    static_assert(offsetof(refdef_t, fov) == 0x20);
    static_assert(offsetof(refdef_t, vieworg) == 0x24);
    static_assert(offsetof(refdef_t, viewaxis) == 0x34);

    constexpr std::uintptr_t CG_REFDEF = 0x4D8A0;
    constexpr std::uintptr_t CG_REFDEF_VIEW_ANGLES = 0x648F0;

    // the theater's camera, in its playback structure (the pointer at 0x3183A00): the mode the change-camera key
    // cycles through (first person, third person, free), and the free camera's kind (2 the dolly camera), as the menus'
    // demoisanyfreemovecamera (0x6D7B20) and demoisdollycamera (0x63D6A0) read them
    constexpr std::uintptr_t THEATER_CAMERA_MODE = 0xD4C00;
    constexpr std::uintptr_t THEATER_FREE_CAMERA_KIND = 0xD4C04;
    enum TheaterCameraMode : std::int32_t
    {
        THEATER_CAMERA_FIRST_PERSON = 0,
        THEATER_CAMERA_THIRD_PERSON = 1,
        THEATER_CAMERA_FREE = 2,
    };

    // ---- The client's entities (cg_entities): from Mal's BO2 structures, checked against what T6iris found -------

    using vec3_t = float[3];
    using vec4_t = float[4];

    union Weapon
    {
        struct
        {
            std::uint32_t weaponIdx : 8;
            std::uint32_t attachment1 : 6;
            std::uint32_t attachment2 : 6;
            std::uint32_t attachment3 : 6;
            std::uint32_t padding : 6;
        } parts;
        std::uint32_t weaponData;
    };
    static_assert(sizeof(Weapon) == 4);

    struct trajectory_t
    {
        std::uint8_t trType;
        char pad0[0x3];
        std::int32_t trTime;
        std::int32_t trDuration;
        vec3_t trBase;
        vec3_t trDelta;
    };
    static_assert(sizeof(trajectory_t) == 0x24);

    struct LerpEntityStatePlayer
    {
        float leanf;
        std::int32_t movementDir;
        std::int32_t moveType;
        Weapon primaryWeapon;
        Weapon stowedWeapon;
        Weapon offhandWeapon;
        Weapon meleeWeapon;
        std::uint8_t meleeWeaponCamo;
        std::uint8_t meleeWeaponModel;
        std::uint8_t vehicleType;
        std::uint8_t vehicleAnimBoneIndex;
        std::uint8_t vehicleSeat;
        std::uint8_t stowedWeaponCamo;
        std::uint8_t weaponHeat;
        std::uint8_t proneLegsAngle;
    };
    static_assert(sizeof(LerpEntityStatePlayer) == 0x24);

    struct LerpEntityStatePrimaryLight
    {
        std::uint8_t colorAndExp[4];
        float intensity;
        float radius;
        float cosHalfFovOuter;
        float cosHalfFovInner;
        std::uint32_t mixerIndex;
    };

    union LerpEntityStateTypeUnion
    {
        LerpEntityStatePlayer player;
        LerpEntityStatePrimaryLight primaryLight;
        char pad0[0x24];
    };

    struct LerpEntityState
    {
        std::int32_t eFlags;
        std::int32_t eFlags2;
        trajectory_t pos;
        trajectory_t apos;
        LerpEntityStateTypeUnion u;
        std::uint16_t useCount;
        char pad0[0x2];
        std::uint32_t clientFields;
    };
    static_assert(sizeof(LerpEntityState) == 0x7C);

    struct renderOptions_s
    {
        std::uint32_t options;  // camo 6 bits, lens 4, reticle 6, its colour 3, emblem, tag, player 5, facepaint 6
    };

    struct clientLinkInfo_t
    {
        std::int16_t parentEnt;
        std::uint8_t tagIndex;
        std::uint8_t flags;
    };

    struct entityState_s
    {
        std::int32_t number;
        LerpEntityState lerp;
        std::int32_t time2;
        std::uint32_t loopSoundId;
        std::int32_t solid;
        renderOptions_s renderOptions;
        char un2[16];
        char un3[4];
        std::uint32_t partBits[5];
        clientLinkInfo_t clientLinkInfo;
        std::int32_t clientMask[1];
        std::uint8_t events[4];
        std::uint32_t eventParms[4];
        std::uint32_t eventParm;
        std::int16_t eType;
        std::int16_t groundEntityNum;
        char index[0x2];
        std::int16_t otherEntityNum;
        std::int16_t attackerEntityNum;
        std::int16_t enemyModel;
        Weapon weapon;
        Weapon lastStandPrevWeapon;
        std::uint16_t targetname;
        std::int16_t loopSoundFade;
        std::int16_t eventSequence;
        std::uint8_t surfType;
        std::uint8_t clientNum;
        std::uint8_t iHeadIcon;
        std::uint8_t weaponModel;
        char un1[0x2];
    };
    static_assert(sizeof(entityState_s) == 0xF8);
    static_assert(offsetof(entityState_s, eType) == 0xD8);

    struct GfxSkinCacheEntry
    {
        std::uint32_t frameCount;
        std::int32_t skinnedCachedOffset;
        std::uint16_t numSkinnedVerts;
        std::uint16_t ageCount;
    };

    struct ShaderConstantSet
    {
        vec4_t value[7];
        std::uint8_t constantSource[7];
        std::uint8_t used;
    };
    static_assert(sizeof(ShaderConstantSet) == 0x78);

    // the pose: what the renderer and the skeleton take of an entity (an entity is its own pose, at its start)
    struct cpose_t
    {
        std::uint16_t lightingHandle;
        std::uint8_t eType;
        std::uint8_t eTypeUnion;
        std::uint8_t localClientNum;
        std::uint8_t isRagdoll;
        char pad0[0x2];
        std::int32_t ragdollHandle;
        std::int32_t physObjId;
        std::int32_t physUserBody;
        std::int32_t killcamRagdollHandle;
        std::int32_t physUserBodyProneFeet;
        std::uint8_t destructiblePose;
        char pad1[0x3];
        std::int32_t startBurnTime;
        float wetness;
        std::int32_t cullIn;
        vec3_t origin;
        vec3_t angles;
        vec3_t absmin;
        vec3_t absmax;
        GfxSkinCacheEntry skinCacheEntry;
        char entityTypeData[0x80];  // by its type: a player's, a turret's, a vehicle's, an effect's, an actor's...
        ShaderConstantSet constantSet;
    };
    static_assert(sizeof(cpose_t) == 0x160);
    static_assert(offsetof(cpose_t, origin) == 0x2C);
    static_assert(offsetof(cpose_t, angles) == 0x38);

    struct XAnimTree_s;

    // one of cg_entities ([cgEntities], 1,792 of them: handles 0 to 1791). Mal's has 0x1C bytes more at the end, which
    // the array's 0x188000 bytes leave no room for.
    struct centity_t
    {
        cpose_t pose;
        LerpEntityState prevState;
        entityState_s nextState;
        std::int16_t previousEventSequence;
        char pad0[0x2];
        std::int32_t miscTime;
        std::int32_t lastMuzzleFlash;
        std::int32_t numShotsFiredLast;
        std::uint16_t attachModelNames[2];
        std::uint16_t attachTagNames[2];
        XAnimTree_s* tree;
        char pad1[0x24];
        void* droppedWeaponDobjInfo;
        std::int32_t nextSlideFX;
        std::uint16_t flagIndex;
        std::uint16_t flagState;
        char pad2[0x18];
        vec3_t oldLinkOrigin;
        vec3_t originError;
        vec3_t anglesError;
        char pad3[0x20];
        centity_t* updateDelayedNext;
    };
    static_assert(sizeof(centity_t) == 0x380);
    static_assert(offsetof(centity_t, nextState) == 0x1DC);
    static_assert(offsetof(centity_t, nextState) + offsetof(entityState_s, eType) == 0x2B4);

    constexpr std::int32_t MAX_CLIENT_ENTITIES = 1792;
    // The client's DObjs have one handle more than its entities: 1792 is the first person gun's (the view model),
    // whose pose isn't an entity's but in cg_t. (Black Ops' is 1536, most of Infinity Ward's games' 2048.)
    constexpr std::int32_t VIEWMODEL_DOBJ_HANDLE = MAX_CLIENT_ENTITIES;
    constexpr std::int16_t ET_PLAYER = 1;

    // KEYCATCH_* as T5 has them; console, UI and chat are tested the same way in T6's CL_MouseEvent and key code
    constexpr std::int32_t KEYCATCH_CONSOLE = 0x1;
    constexpr std::int32_t KEYCATCH_UI = 0x10;
    constexpr std::int32_t KEYCATCH_MESSAGE = 0x20;
}  // namespace IWXMVM::T6::Structures
