#pragma once
#include "StdInclude.hpp"
#include "Utilities/Signatures.hpp"

// Patterns were taken from t6mpv43.exe, the executable the Redacted LAN client runs (PE timestamp 0x536E8FB4, SHA-256
// 770318175f0161aa7a1ff0f9a5530336836a99e72900d7608a63973e56004adf), and checked to match once in its image.
// Function names follow T5's and Quake 3's for the same code.
namespace IWXMVM::T6::Signatures
{
    struct T6Addresses
    {
#define Sig IWXMVM::Signatures::Signature < IWXMVM::Signatures::SignatureImpl
#define Lambda IWXMVM::Signatures::Lambdas

        using GAType = IWXMVM::Signatures::GameAddressType;

        // IN_Frame (0x433CB0): activates the mouse while the window is in front, then IN_MouseMove reads the cursor,
        // hands the movement to the client and puts the cursor back in the middle. The same shape as T5's IN_Frame:
        // a dvar's Dvar_GetBool, then PostMessage(hWnd, WM_LBUTTONDOWN, 1, 0) when it's set.
        Sig("?? ?? ?? ?? ?? 50 E8 ?? ?? ?? ?? 83 C4 04 84 C0 74 16 8B 0D ?? ?? ?? ?? 6A 00 6A 01 68 01 02 00 00 51 FF 15",
            GAType::Code, 0) > IN_Frame;

        // Cbuf_AddText(localClientNum, text) (0x5C6F10): T5's signature matches it byte for byte
        Sig("?? ?? ?? ?? ?? ?? ?? 8B 4C 24 0C 83 C4 04 8B D1 85 C9 74 1F 8A 01 3C 70", GAType::Code, 0) > Cbuf_AddText;
        // Dvar_FindVar (0x8C8950), name in eax: a djb2 hash of the lowercased name (5381, then hash * 33 + c), then
        // Dvar_FindMalleableVar (0x8C88E0) with the hash in esi, as T5 calls it
        Sig("?? ?? ?? ?? ?? FF 75 0A 33 F6 E8 ?? ?? ?? ?? 5F 5E C3 8A 07 BE 05 15 00 00 84 C0", GAType::Code, 0)
            > Dvar_FindVar;
        // the client's keyCatchers (0x11C7844), from Key_AddCatcher (0x4C5D00): keyCatchers |= catcher
        Sig("83 7C 24 04 FF 74 0A 8B 44 24 08 09 05 ?? ?? ?? ?? C3", GAType::Data, 13, Lambda::DereferenceAddress)
            > keyCatchers;

        // The renderer's draw method (gfxDrawMethod 0x3A3EAB0: drawScene, then a byte each for the technique types
        // the scene's surfaces are drawn with, base +4 and emissive +5), where R_Init sets it (0x71270C): 4 and 3,
        // lit and emissive. 32 for both is the game's own wireframe technique.
        Sig("B8 03 00 00 00 A3 ?? ?? ?? ?? 66 C7 05 ?? ?? ?? ?? 04 03 E8 ?? ?? ?? ?? 8B 0D", GAType::Data, 13,
            Lambda::DereferenceAddress)
            > drawMethodTechTypes;

        // R_AddBrushModelToSceneFromAngles(bmodel, origin, angles, entnum, flags) (0x7268A0): an entity that is a
        // piece of the map's own geometry (a door, a sign, a platform: a script_brushmodel) drawn this frame, into
        // the scene's list of them (0x3593090 their count)
        Sig("?? ?? ?? ?? ?? 83 7F 38 00 0F 84 90 00 00 00 56 BE 01 00 00 00 B8 ?? ?? ?? ?? F0 0F C1 30", GAType::Code, 0)
            > R_AddBrushModelToScene;

        // R_AddXModelToScene(model, placement, flags, lightingOrigin, float) (0x722550): a model that is no entity's
        // drawn this frame, as the map's loose things are (its monitors, chairs and signs, 0x4E5AF2), the sky's
        // model (0x72F5B8) and the effects' models (0x80F0FF)
        Sig("?? ?? ?? ?? ?? 53 55 8B 6C 24 14 56 57 50 E8 ?? ?? ?? ?? D8 4D 1C 8B 3D", GAType::Code, 0)
            > R_AddXModelToScene;

        // XModelGetLodForDist(model, dist, otherDist, flag) (0x499760): which of a model's simpler versions is drawn
        // at a distance (each good up to its own, XModelLodInfo's dist at the model's +0x28, 0x1C apart, their count
        // at +0xC4), -1 past the last: not drawn
        Sig("?? ?? ?? ?? ?? ?? 56 8B 74 24 08 0F BF 8E C4 00 00 00 33 C0 85 C9 7E 19 8D 56 28", GAType::Code, 0)
            > XModelGetLodForDist;

        // theater (see RE-NOTES.md)
        // the demo state (0x30D3404, 2 while a film plays), as demo_forward and demo_back check it
        Sig("83 3D ?? ?? ?? ?? 02 75 ?? 83 3D ?? ?? ?? ?? 04 7C", GAType::Data, 2, Lambda::DereferenceAddress) > demoState;
        // the pointer to the theater's playback structure (0x3183A00), from Demo_Forward (0x675D10)
        Sig("80 3D ?? ?? ?? ?? 00 74 17 80 3D ?? ?? ?? ?? 00 75 0E A1 ?? ?? ?? ?? 80 B8", GAType::Data, 19,
            Lambda::DereferenceAddress) > theater;
        // the pointer to cg (0x11C7D74), whose time (+0x58) is the film's
        Sig("23 05 ?? ?? ?? ?? F3 0F 11 80 F4 2B 00 00 C3", GAType::Data, 2, Lambda::DereferenceAddress) > cgPointer;
        // CG_CalcViewValues(localClientNum) (0x7D7120): builds the view in cg's refdef (see Structures.hpp)
        Sig("?? ?? ?? ?? ?? 08 53 8B 5C 24 10 56 8B 35 ?? ?? ?? ?? 8B 86 8C 80 04 00 F3 0F 11 86 00 D9 04 00",
            GAType::Code, 0) > CG_CalcViewValues;
        // the theater's camera (0x6DB530, localClientNum): run by the frame (0x418540) right after
        // CG_CalcViewValues, it writes the refdef's origin and axis and the view angles again when the theater's
        // camera isn't first person
        Sig("?? ?? ?? ?? ?? ?? 81 EC 98 00 00 00 56 8B 35 ?? ?? ?? ?? 83 BE 28 99 06 00 00 57 75 0D", GAType::Code, 0)
            > CG_TheaterCamera;
        // the theater's free camera's view (0x430BC0, localClientNum): the frame (0x51DCD0) runs it after the theater's
        // camera when the camera is free (demoisanyfreemovecamera), and it writes the refdef's origin and axis again
        Sig("?? ?? ?? ?? ?? ?? ?? E8 ?? ?? ?? ?? 84 C0 75 19 E8 ?? ?? ?? ?? 84 C0 75 10 A1 ?? ?? ?? ?? 0F 57 C0 F3 0F 11 80 "
            "84 BC 0E 00",
            GAType::Code, 0) > CG_TheaterFreeCamera;
        // another view the frame runs after the theater's camera (0x6D8EF0, localClientNum), when cg + 0x6496C has bit
        // 1; it writes the refdef's origin and axis too
        Sig("?? ?? ?? ?? ?? 5C 24 20 56 8B 35 ?? ?? ?? ?? F6 86 6C 49 06 00 04 57 74", GAType::Code, 0) > CG_OtherView;
        // the pointer to the client game's cg (0x113F18C), the one with the refdef, read at the start of
        // CG_CalcViewValues. Not the structure at 0x11C7D74 (cgPointer), which has the film's time.
        Sig("?? ?? ?? ?? ?? 08 53 8B 5C 24 10 56 8B 35 ?? ?? ?? ?? 8B 86 8C 80 04 00 F3 0F 11 86 00 D9 04 00",
            GAType::Data, 14, Lambda::DereferenceAddress) > cgViewPointer;
        // the theater's Demo_SetCameraMode(localClientNum, mode) (0x405DE0): what the theater's change-camera key
        // (0x48E770) calls with the next mode. Sets the mode at theater + 0xD4C00 (Structures.hpp) and, going into or
        // out of the free camera, starts or ends it (from the third person it starts where that view was)
        Sig("?? ?? ?? ?? ?? 53 55 8B 6C 24 0C 33 DB 3B 2D ?? ?? ?? ?? 56 8B 74 24 14 0F 9D C3 57 8B B8 00 4C 0D 00",
            GAType::Code, 0) > Demo_SetCameraMode;
        // bone camera (see RE-NOTES.md)
        // Com_GetClientDObj(handle, localClientNum) (0x4DA190): an entity's model and skeleton, null when it has none
        Sig("?? ?? ?? ?? ?? 44 24 04 69 C9 01 07 00 00 03 C1 0F B7 04 45 ?? ?? ?? ?? 66 85 C0 74", GAType::Code, 0)
            > Com_GetClientDObj;
        // CG_DObjGetWorldTagMatrix(pose, obj, tagName, axis[3][3], origin[3]) (0x4FC740): a bone's place in the world,
        // 0 when the model hasn't it; T5's signature without its first bytes. Its twin at 0x4A1210 gives the origin only.
        Sig("?? ?? ?? ?? ?? 24 20 56 57 8B 7C 24 24 6A FF 8D 44 24 0F 50 51 57 C6 44 24 1B FE E8", GAType::Code, 0)
            > CG_DObjGetWorldTagMatrix;
        // CG_DObjGetWorldBoneMatrix(pose, obj, boneIndex, axis[3][3], origin[3]) (0x5E8AC0): a bone's place in the world
        // by its index in the DObj (CG_DObjCalcBone, 0x607820, then the DObj's matrices, 0x6E6450), 1 when it has one.
        // CG_DObjGetWorldTagMatrix is DObjGetBoneIndex with any model (-1) and then this.
        Sig("?? ?? ?? ?? ?? EC 08 56 8B 74 24 18 57 8B 7C 24 18 56 57 50 E8 ?? ?? ?? ?? 57 E8 ?? ?? ?? ?? 83 C4 10 85 C0 74 "
            "07 C1 E6 05",
            GAType::Code, 0)
            > CG_DObjGetWorldBoneMatrix;
        // CG_SpawnTracer(localClientNum, start[3], end[3], cent, weapon, 0) (0x47E800): a bullet's tracer flying from
        // start to end, the weapon's tracer (its TracerDef, else the default one, cg's at 0x113F1AC); cent the
        // shooter (its eType and team pick a friend's or an enemy's tracer, its number whether it's the local player)
        Sig("?? ?? ?? ?? ?? 24 24 F3 0F 10 18 F3 0F 10 60 04 F3 0F 10 68 08 8B 44 24 28 F3 0F 10 00 F3 0F 10 48 04 F3 0F "
            "10 50 08 F3 0F 5C C3 F3 0F 11 5C 24 04 F3 0F 5C CC F3 0F 11 64 24 08 0F 28 D9 F3 0F 59 D9 0F 28 E0 F3 0F 59 "
            "E0 F3 0F 58 DC F3 0F 5C D5 0F 28 E2 F3 0F 59 E2 F3 0F 58 DC F3 0F 51 E3 55 8B 2D",
            GAType::Code, 0)
            > CG_SpawnTracer;
        // The game's laser beam for this frame (0x69F9D0, cdecl): (viewOrigin[3]*, begin x y z, end x y z, 1.0f,
        // alpha, radius): a beam of cg's gfx_laser material from begin to end (FX_Beam_Add, 0x40C650), as wide as the
        // radius at its start and wider with the distance from the view at its end; the game calls it with cg's view
        // origin (cg + 0x4D8C4), 1.0f, 1.0f and 1.4f (0x5ADEAA)
        Sig("?? ?? ?? ?? ?? 10 44 24 64 F3 0F 10 0D ?? ?? ?? ?? F3 0F 11 44 24 10 F3 0F 10 44 24 68", GAType::Code, 0)
            > CG_DrawLaser;
        // FX_Beam_Add(beam) (0x40C650): a beam for this frame, 0x50 bytes copied to the frame's (at most 0x60): a
        // word 2 at +0, begin +4, end +0x10, their colours +0x1C and +0x20 (blue, green, red, alpha), the radius at
        // the start +0x30, the material +0x34, 1 at +0x38 and the radius at the end +0x3C, as CG_DrawLaser fills it
        Sig("?? ?? ?? ?? ?? E8 ?? ?? ?? ?? A1 ?? ?? ?? ?? 83 C4 04 83 F8 60 75 10 83 C4 50", GAType::Code, 0) > FX_Beam_Add;
        // UI_SetVisibilityBit(localClientNum, bit, on) (0x46F940): a bit of the mask (0x29862A8) the game ors into
        // the HUD's visibility bits each frame (0x5DE4A0: the match's flags, the client's, then this mask), which its
        // Lua HUD is drawn by. The bits by name are the script's (0x8544A0): 12 ammocounterhide, 13 hud_hardcore.
        Sig("?? ?? ?? ?? ?? F9 40 77 3B 56 8B 74 24 08 B8 01 00 00 00 33 D2 E8 ?? ?? ?? ?? 83 7C 24 10 00", GAType::Code, 0)
            > UI_SetVisibilityBit;
        // CG_SetNextSnap(localClientNum, snapshot) (0x706500): the snapshot the game goes on to next, its entities'
        // states (the count at +0x2A18, the states from +0x2A24, 0xF8 bytes each) copied into the entities; null as
        // a film starts. A player's weapon and camo are its state's (the weapon at +0xE4 and the one it has out at
        // +0x60; the render options at +0x8C, the camo their low 7 bits), so what a player holds is changed here.
        Sig("?? ?? ?? ?? ?? ?? 53 55 56 57 68 80 00 00 00 8D 44 24 38 6A 00 50 C6 44 24 30 00 C6 44 24 3B 00",
            GAType::Code, 0) > CG_SetNextSnap;
        // the weapons by their number (0x324CD88: 256 WeaponVariantDef pointers), as BG_GetWeaponVariantDef
        // (0x5C35B0) reads them: a Weapon's low 8 bits; its next three sixes are attachments, each the place of
        // the attachment in the variant's list
        Sig("8B 44 24 04 25 FF 00 00 00 8B 04 85 ?? ?? ?? ?? C3", GAType::Data, 12, Lambda::DereferenceAddress)
            > bgWeaponVariantDefs;
        // the camo numbers (0x1151150: the game's camo object, which its camo table is read into at the start: 128
        // entries of 8 bytes by a camo's number, each a set's place in a weapon's WeaponCamo plus one (-1 for none) and,
        // as a byte at +4, whether the set is one of materials: what the client's camo drawing (0x437760) reads), from
        // the call that hands the object on to it (0x44A630, which calls 0x481090 with it)
        Sig("8B 44 24 1C 8B 4C 24 18 8B 54 24 14 50 8B 44 24 14 51 8B 4C 24 14 52 8B 54 24 14 50 8B 44 24 14 51 52 50 "
            "B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? C3",
            GAType::Data, 36, Lambda::DereferenceAddress)
            > camoNumbers;
        // the dvars' hash table (0x2A1EC48): 1,024 chains by a dvar's hash, each linked by its hashNext, as
        // Dvar_FindMalleableVar (0x8C88E0) walks them
        Sig("8B CE 81 E1 FF 03 00 00 8B 04 8D ?? ?? ?? ?? 85 C0 74", GAType::Data, 11, Lambda::DereferenceAddress)
            > dvarHashTable;
        // The map drawn (rgp's world, [0x35AE280]), from where the renderer works out each frame's fog (0x7274D0):
        // the map's own fog at +0xC0 (GfxWorldFog, 16 floats: the base distance, half distance, base height, half
        // height, the fog sun's pitch, yaw, inner and outer angle, the colour and opacity, the sun's colour and
        // opacity) and its fog volumes' (the count at +0x134, the array at +0x138, 0x64 each, the fog at +0x24),
        // one of which the frame's fog is blended towards. (r_fogTweak and its dvars, of the same names, are
        // registered and read by no code of this build; the scripts' setVolFog fills a bank this replaces.)
        Sig("8B 3D ?? ?? ?? ?? 8D 8E C0 6D 01 00 89 4C 24 20", GAType::Data, 2, Lambda::DereferenceAddress) > rgpWorld;
        // CG_UpdateVisibilityBits(localClientNum) (0x5DE4A0): the HUD's visibility bits made anew each frame, from
        // the match's flags (cg + 0x68958, shifted up 4: the script's by name, 8 enable_popups), the client's and
        // the mask above; then the Lua HUD is told what changed, so what should be hidden is taken out before it runs
        Sig("?? ?? ?? ?? ?? 8B 74 24 1C 8B 04 F5 ?? ?? ?? ?? 8B 0C F5 ?? ?? ?? ?? 33 DB BA 0A 00 00 00", GAType::Code, 0)
            > CG_UpdateVisibilityBits;
        // R_GetWindowSettings(wndParms) (0x736BB0): the size the renderer starts at, as it starts (and vid_restart):
        // fullscreen (a byte at +8) by r_fullscreen 1, the desktop's with 2, r_customMode's windowed if it has one,
        // else r_mode's; the size at +0x1C/+0x20, copied to +0x14/+0x18
        Sig("?? ?? ?? ?? ?? ?? 53 8B 5C 24 0C 56 57 50 E8 ?? ?? ?? ?? 83 C4 04 83 F8 01 0F 94 C1 88 4B 08", GAType::Code,
            0)
            > R_GetWindowSettings;
        // the main thread's "the renderer's size changed" (0x35AE8C5, which the resolution apply 0x736ED0 sets as r_mode
        // or r_fullscreen change): at its next screen update (0x486E40) it has the render thread resize the swap chain's
        // buffers to R_GetWindowSettings' size (0x737230, by the byte after it, 0x35AE8C6), waits for it, and gives the
        // game the new size; the window stays as it is (DXGI scales the buffers into it)
        Sig("66 C7 05 ?? ?? ?? ?? 00 01 8B FF 6A 01 E8", GAType::Data, 3, Lambda::DereferenceAddress) > rendererResized;
        // the renderer's vidConfig (0x35A9320, as R_StoreWindowSettings 0x7351E0 fills it from the window's size: the
        // window's aspect ratio at +0x28, only ever 4:3, 16:10 or 16:9, nearest the size's, and the scene's pixels' at
        // +0x2C) and the client's copy of it (0x11D073C, copied after a resize at 0x486EC4)
        Sig("8B 48 14 89 0D ?? ?? ?? ?? 8B 50 18 89 15", GAType::Data, 5, Lambda::DereferenceAddress) > rendererVidConfig;
        Sig("B9 10 00 00 00 BE ?? ?? ?? ?? BF ?? ?? ?? ?? F3 A5", GAType::Data, 11, Lambda::DereferenceAddress)
            > clientVidConfig;
        // what the render thread's resize (0x737230) calls once the buffers are resized (0x74AA60), before it says it's
        // done (the client copies the vidConfig then)
        Sig("?? ?? ?? ?? ?? ?? 8B 15 ?? ?? ?? ?? A1 ?? ?? ?? ?? 89 0D ?? ?? ?? ?? 8B 0D ?? ?? ?? ?? 89 15", GAType::Code, 0)
            > R_AfterResize;
        // the two loops (0x813541, after its push ebp) of the client's freeing of an entity's node (0x813510: esi the
        // local client's 0x26630 bytes at [0x21B29E8], edi the node, its two lists' first elements at +0x34 and +0x38),
        // which put the node's elements back on their pools' free lists (+0x26610: elements at +0x6000, the next's
        // offset at +0x14; +0x26614: at +0xC000, the next at +0x40) until the next is 0xFFFF. A pool run dry takes its
        // oldest node (0x813610), which can be the one being filled, and leaves a list that comes back on itself: the
        // loop never ended (films of busy matches froze as they loaded). Back at +0x60 (0x8135A0)
        Sig("?? ?? ?? ?? ?? 24 00 00 00 00 8D 9B 00 00 00 00 8B AE 10 66 02 00 8D 84 0E 00 60 00 00 8B 48 14 89 28",
            GAType::Code, 0)
            > freeNodeLists;
        // CG_SetupWeaponConfigString (0x5CFE00): the client's weapons, defaultweapon_mp and then BG_LoadWeaponTable
        // ("_mp", 0x51EB90: the item table's rows in order, each row's weapon by its name, column 4, 0x4524A0, with its
        // variants), checked against the film's (or server's) weapon config strings (0x92A + 0..255, "index name
        // variants", through CG_GetConfigString, 0x454410): "Weapon index mismatch for '%s'" (Com_Error) where an
        // index isn't the client's
        Sig("?? ?? ?? ?? ?? ?? ?? ?? E8 ?? ?? ?? ?? 83 C4 04 E8 ?? ?? ?? ?? 84 C0 0F 85 ?? ?? ?? ?? 6A 00 68",
            GAType::Code, 0)
            > CG_SetupWeaponConfigString;
        Sig("05 2A 09 00 00 50 ?? ?? ?? ?? ?? 83 C4 04 89 44 24 10", GAType::Code, 6, Lambda::FollowCall)
            > CG_GetConfigString;
        Sig("55 ?? ?? ?? ?? ?? 8B F8 83 C4 04 80 3F 00 0F 84", GAType::Code, 1, Lambda::FollowCall)
            > ItemTableWeaponName;
        // DObjGetBoneIndex(obj, tagName, &index, modelIndex) (0x46B2E0): a bone's index in the DObj, by its script
        // string, in that model of the DObj or the first that has it (modelIndex -1); index in is a guess (0xFE none),
        // 0xFF out when there's none
        Sig("?? ?? ?? ?? ?? 0F B6 00 3D FF 00 00 00 75 04 33 C0 59 C3 8B 4C 24 08 53 0F B6 59 09 56 57 8B 79 78 0F B6 49 "
            "0A",
            GAType::Code, 0)
            > DObjGetBoneIndex;
        // SL_FindString(text) (0x6B8EB0): a script string's number, 0 when there's none (it makes none)
        Sig("?? ?? ?? ?? ?? C2 56 8D 70 01 8D 9B 00 00 00 00 8A 08 40 84 C9 75 F9 2B C6 40 50 52 E8", GAType::Code, 0)
            > SL_FindString;
        // SL_GetString(text) (0x40B250): a script string's number, made if there's none (for user 1, through
        // SL_GetStringOfSize, 0x627FE0)
        Sig("?? ?? ?? ?? ?? C2 56 8D 70 01 8D 9B 00 00 00 00 8A 08 40 84 C9 75 F9 2B C6 6A 06 40 50 6A 01 52 E8",
            GAType::Code, 0)
            > SL_GetString;
        // SL_ConvertToString(number) (0x422D10): a script string's text, 0 for 0 (the strings 24 bytes apart from the
        // pointer at 0x2C22AA4, each one's text 4 bytes in)
        Sig("?? ?? ?? ?? ?? C0 74 0E 8B 0D ?? ?? ?? ?? 8D 04 40 8D 44 C1 04 C3 33 C0 C3", GAType::Code, 0)
            > SL_ConvertToString;
        // the name a player has in the snapshot (0x5B0F50; localClientNum, clientNum, out, size, bool withClan): looks
        // the client up in the snapshot's client states (0x120 bytes each) and copies its name; 0 if it isn't there.
        // LUI's GetFullPlayerName calls it. Its twin 0x451130 differs after the loop.
        Sig("?? ?? ?? ?? ?? 4C 24 04 C6 00 00 33 C0 3B 0D ?? ?? ?? ?? 0F 9D C0 48 23 05 ?? ?? ?? ?? 83 78 50 00 75 03 33 C0 "
            "C3 8B 88 7C 2A 00 00 53 55 56 33 F6 57 89 4C 24 14 85 C9 7E 2F 8B 78 1C 8B 58 18 8B 88 8C 2A 00 00 8B 6C 24 "
            "18 8D 9B 00 00 00 00 8B C1 99 F7 FF 8D 04 D2 C1 E0 05 03 C3 39 28 74 0F 46 41 3B 74 24 14 7C E7 5F 5E 5D 33 "
            "C0 5B C3 0F B6 4C 24 24",
            GAType::Code, 0) > CG_GetPlayerName;
        // the pointers to each local client's cg_entities (0x1140878), set where the array is allocated (0x46B630,
        // "cg_entitiesArray", 0x188000 bytes: 1,792 of 0x380)
        Sig("68 00 80 18 00 53 E8 ?? ?? ?? ?? 89 04 BD ?? ?? ?? ?? 33 C0 89 06", GAType::Data, 14,
            Lambda::DereferenceAddress)
            > cgEntities;
        // the backend's frame data (0x341D404, backEndData: the frame being drawn and shown; the frontend's is the
        // pointer before it, 0x341D400, swapped at 0x7108E0 between two of 0x48BF00 bytes from 0x3A8E800). Its views at
        // +0x474210 (GfxViewInfo, 0xC50 bytes each, its GfxViewParms first: R_SetupViewParms, 0x730C30), their count at
        // +0x474208
        Sig("A1 ?? ?? ?? ?? 81 40 18 00 04 00 00 F3 0F 10 44 24 2C 8B 44 24 28", GAType::Data, 1,
            Lambda::DereferenceAddress)
            > backEndData;
        // which of the two the frontend fills (0x3A8E790, smpFrame, toggled at 0x7108E0: the backend draws the other),
        // the two's views (0x341D440, 0x3140 bytes, four GfxViewInfo, each buffer's), and the two buffers (0x3A8E800)
        Sig("49 83 E1 01 40 25 01 00 00 80 89 0D ?? ?? ?? ?? 79", GAType::Data, 12, Lambda::DereferenceAddress) > smpFrame;
        Sig("69 C0 40 31 00 00 05 ?? ?? ?? ?? 89", GAType::Data, 7, Lambda::DereferenceAddress) > frameViewInfos;
        Sig("69 C0 00 BF 48 00 05 ?? ?? ?? ?? A3", GAType::Data, 7, Lambda::DereferenceAddress) > frameDatas;
        // CG_LocationalTrace(results, start, end, entity to skip, contents mask, 0, 0) (0x50B870): the client's trace,
        // as the client script's bullettrace (0x7CAF70) calls it; the results' fraction at +0x10
        Sig("?? ?? ?? ?? ?? 74 24 40 57 56 8D 4C 24 0C E8 ?? ?? ?? ?? 8B 44 24 4C", GAType::Code, 0) > CG_LocationalTrace;
        // The game's own sun flare (r_sunflare_*, r_sunglare_* and r_sunblind_*, drawn for each view at 0x771000 and
        // 0x771150): how much of it shows is the view's sun visibility. Each view has 0x20 bytes at 0x43A6638 (its
        // number * 0x20 on): the flare's own fade at +0, the visibility it eases towards at +0x14, the dot of the sun's
        // direction (rgp's world + 0x298, on at +0x244) and the view's forward at +0x18, the sun's point-visibility entry
        // (a short) at +0x1C. 0x771400 makes it each frame from that entry (0x3A25D70, 0x2C bytes each: the place at +4,
        // the size at +0x10, the visibility at +0x14, the frame's two occlusion queries at +0x24): 0x752F00 draws a quad of
        // the sky's depth at the place between a query's begin and end, and the samples that passed make the visibility
        // two frames later. The copy is fld [entry + 0x14], fstp [view + 0x14] (0x77146B), where the editor scales it by
        // how much of the sun is in the open (Camera.cpp's sun gate). The pattern is the instructions round it, its
        // address the fld's displacement (0x3A25D84, the first entry's visibility)
        Sig("C6 41 03 01 0F B7 4E 1C 6B C9 2C 83 3D ?? ?? ?? ?? 00 D9 81 ?? ?? ?? ?? 8B 0D ?? ?? ?? ?? D9 5E 14",
            GAType::Data, 20)
            > sunVisibilityRead;
        // The flare itself is drawn at the end of the function that eases it towards the visibility (0x771000: the
        // view's entry in edx, the milliseconds since the last frame in esi, the colour in eax's vec3): its size from
        // the sun's min and max, its alpha (the eased visibility * the flare's max alpha * how near the view is to the
        // sun's direction * the view's factor), both put on the stack for the call to 0x770F00 (the alpha at +4 as it
        // goes in, the size at +8; the quad's colour is edi's times the alpha). The pattern is the multiplication, the
        // two stores and the call, its address the call's displacement: where the editor has the alpha scaled
        Sig("F3 0F 59 42 04 F3 0F 11 54 24 04 F3 0F 11 04 24 E8 ?? ?? ?? ?? 83 C4 08 5F C3", GAType::Data, 17)
            > sunFlareDraw;
        // The same visibility for the effects' flares, which the game doesn't copy but asks for by the entry's number
        // (0x7532B0, the only one who does so is 0x810BC7, the draw of an effect's flare: it sets the entry's place
        // from the flare's, asks for how much of it is in view and eases the flare's own brightness towards that over
        // the effect's fade times). The map's sun flare is drawn by the world's sun, above, only where the world has
        // one on (+0x244): where it hasn't, it can be an effect's, and this is where it's hidden. The function is
        // movzx eax, word [esp + 4]; imul eax, eax, 0x2C; fld dword [eax + 0x3A25D84]; ret, and the pattern all of it,
        // its address the fld's displacement
        Sig("0F B7 44 24 04 6B C0 2C D9 80 ?? ?? ?? ?? C3", GAType::Data, 10) > pointVisibilityRead;
        // Where that draw (0x810AF0) reads the effects' step, the milliseconds of the frame, to ease the flare's own
        // brightness towards the visibility: mov ecx, [ebx + 0x2C8] (0x810B7C, between the movzx of the entry's number and
        // the movss of the brightness). With the game's time stopped, as the editor's Freeze time does, the step is 0,
        // the flare's easing (by the effect's fade times) can't move and it stays as bright as it was when the time
        // stopped, whatever the game's own check says (0 behind a wall). The pattern is the three instructions, the
        // address the mov's displacement (0x2C8, the system's step)
        Sig("0F B7 B7 F4 00 00 00 8B 8B ?? ?? ?? ?? F3 0F 10 8F D8 00 00 00", GAType::Data, 9) > flareElapsedRead;
        // The light's exposure (Exposure.cpp). Each frame 0x729AA0 sets the view's lighting (the pointer at the view
        // info's +0x77C): its exposure value (EV, +0xDF0) from the map's exposure volumes (eased from the last frame's,
        // 0x729960), or from r_exposureValue while r_exposureTweak is on (the dvar is set to the EV while it isn't),
        // and from it the scale the light is shown at, 2 ^ -(EV + 2) (+0xDF4). 0x72C590 puts that scale in the
        // shaders' frame constants (+0x7B0, and 1 / scale beside it); the lightmaps, the sun and the sky are lit by it
        // before the picture's grade, so a stop more or less of it is a stop more or less light in the world, not a
        // grade on the picture. The pattern is the EV's load, the add of 2 (addss xmm1, [0xD30A50]), the pow's
        // arguments and call, and the store of the scale; its address that addss's displacement (the address of the
        // 2), the instruction itself the 8 bytes that end after it (the editor's function is called there, which
        // takes its stops off the EV, stores that in the lighting and does the add)
        Sig("F3 0F 10 8B F0 0D 00 00 F3 0F 58 0D ?? ?? ?? ?? F2 0F 10 05 ?? ?? ?? ?? 0F 5A C9 E8 ?? ?? ?? ?? F3 0F 10 0D "
            "?? ?? ?? ?? F2 0F 5A C0 F3 0F 5E C8 F3 0F 11 8B F4 0D 00 00",
            GAType::Data, 12)
            > exposureAdd;
        // actors' animations (Props.cpp): XAnimCreateAnims(debugName, size, 0, Alloc) (0x5CDFE0) and XAnimBlend(anims,
        // index, name, firstChild, numChildren, flags) (0x64F3C0), named by the strings they keep; XAnimCreateTree(anims,
        // Alloc) (0x5F3530) as the client script's useanimtree (0x7C5890) calls it, and XAnimFreeTree(tree, Free(pointer,
        // size)) (0x45B670); XAnimSetCompleteGoalWeight and XAnimSetGoalWeight(obj, index, weight, blendTime, rate,
        // notifyName, notifyType, restart, -1) (0x5B8C00, 0x5ABDB0) as its setanim calls them (0x7C5D30), and
        // XAnimSetTime(tree, index, time from 0 to 1, -1) (0x6D0C90) as its setanimtime does (0x7C70A0)
        Sig("?? ?? ?? ?? ?? 55 56 57 8B 7C 24 18 8D 44 9B 05 C1 E7 04", GAType::Code, 0) > XAnimCreateAnims;
        Sig("?? ?? ?? ?? ?? 8B 54 24 14 53 8B 5C 24 0C 55 8B 6C 24 0C", GAType::Code, 0) > XAnimBlend;
        Sig("68 ?? ?? ?? ?? 53 ?? ?? ?? ?? ?? 50 57 89 86 EC 02 00 00 E8", GAType::Code, 6, Lambda::FollowCall)
            > XAnimCreateTree;
        Sig("?? ?? ?? ?? ?? 0F B7 46 04 66 85 C0 74 0A 50 56 E8 ?? ?? ?? ?? 83 C4 08 8B 44 24 0C", GAType::Code, 0)
            > XAnimFreeTree;
        Sig("8B 4C 24 20 51 83 EC 0C F3 0F 11 4C 24 08 F3 0F 10 4C 24 38 F3 0F ?? ?? ?? ?? ?? ?? ?? ?? 24 52 50 ?? ?? ?? "
            "?? ?? EB 4B",
            GAType::Code, 33, Lambda::FollowCall) > XAnimSetCompleteGoalWeight;
        Sig("8B 4C 24 20 51 83 EC 0C F3 0F 11 4C 24 08 F3 0F 10 4C 24 38 F3 0F ?? ?? ?? ?? ?? ?? ?? ?? 24 52 50 ?? ?? ?? "
            "?? ?? 83 C4 24",
            GAType::Code, 33, Lambda::FollowCall) > XAnimSetGoalWeight;
        // the XAnimSetGoalWeight above clears its siblings (0x8DE070: each of the same "separate" group, 0x40, given
        // goal weight 0), as the script's setanimknob; this one (0x535690), the script's setanim, only sets the goal
        // weight of a node the tree already has (and does nothing to one it hasn't)
        Sig("?? ?? ?? ?? ?? ?? ?? ?? F3 0F 10 4C 24 0C 0F 2F C1 0F 57 C0 76 09 0F 28 C8 F3 0F 11 4C 24 0C 53 8B 5C 24 28 55",
            GAType::Code, 0)
            > XAnimSetGoalWeightOnly;
        Sig("F3 0F 10 44 24 0C 6A FF 51 ?? ?? ?? ?? 24 57 56 ?? ?? ?? ?? ?? 83 C4 10", GAType::Code, 16,
            Lambda::FollowCall) > XAnimSetTime;
        // the trees' XAnimInfo nodes (0x2B6EE40, 0x40 bytes each: next sibling +0xA, first child +0xC, entry +0x10, a
        // leaf's bones' map +0x12 (0 for a blend node)), as GetAnimInfo (0x486CB0) indexes them; a tree's root node
        // at +4
        Sig("8B 44 24 04 C1 E0 06 05 ?? ?? ?? ?? C3", GAType::Data, 8, Lambda::DereferenceAddress) > xanimInfos;
        // XAnimGetRelDelta(anims, index, rotation[2], translation[3], startTime, endTime) (0x5081D0): how an animation
        // moves the root between two times, as the script's getmovedelta (0x851060) calls it
        Sig("6A 00 E8 ?? ?? ?? ?? 83 C4 08 50 ?? ?? ?? ?? ?? 8D 54 24 28", GAType::Code, 11, Lambda::FollowCall)
            > XAnimGetRelDelta;
        // props (Props.cpp)
        // Com_ClientDObjCreate(models, numModels, tree, handle, localClientNum) (0x565FF0): a DObj of the models on
        // a client handle (one of 0x701 a local client has, 0x262D1C0), through DObjCreate (0x8DB490, 160 bones at
        // most)
        Sig("?? ?? ?? ?? ?? ?? 53 8B 5C 24 18 55 56 57 C6 44 24 10 00", GAType::Code, 0) > Com_ClientDObjCreate;
        // Com_SafeClientDObjFree(handle, localClientNum) (0x5D26B0): frees that DObj, under the DObjs' lock (0x16)
        Sig("?? ?? ?? ?? ?? C0 01 07 00 00 56 8B 74 24 08 6A 16", GAType::Code, 0) > Com_SafeClientDObjFree;
        // R_AddDObjToScene(obj, pose, entnum, renderFlags, lightingOrigin, float*, float*, -1, -1, 0, 0.0f, scale, 0)
        // (0x7269C0): a DObj drawn this frame, once an entity number (0x35A9114 the scene's index of each)
        Sig("?? ?? ?? ?? ?? ?? 83 EC 08 53 8B 5C 24 18 ?? ?? ?? ?? 00 66 39 04 59", GAType::Code, 0)
            > R_AddDObjToScene;
        // the assets' hash table (0x131D740, 0x9600 chains) and their entries (0x14342E0, 16 bytes each), as a zone's
        // assets are freed (0x7FE4D0)
        Sig("BD ?? ?? ?? ?? 83 C4 04 C7 86 ?? ?? ?? ?? FF FF FF FF", GAType::Data, 1, Lambda::DereferenceAddress)
            > db_hashTable;
        Sig("C1 E6 04 81 C6 ?? ?? ?? ?? 0F B6 4E 08 3B 4C 24 1C", GAType::Data, 5, Lambda::DereferenceAddress)
            > g_assetEntryPool;
        // DB_LoadXAssets(zoneInfo {name, allocFlags, freeFlags}[], count, sync, 0) (0x4174B0): the actors' packs load
        // with it as the loadzone command does (0x7FDEC0, 0x621B00), but not synced (the command waits for the zone
        // with the renderer handed to a loading screen, and the game hung there in a film); the zones loaded, as it
        // looks through them: their count (0x13DE624) and the flags of the first (0x170830C, 0x48 bytes each, the
        // zone's name 64 bytes after its flags)
        Sig("?? ?? ?? ?? ?? ?? 80 3D ?? ?? ?? ?? 00 0F 85 87 00 00 00 C6 05", GAType::Code, 0) > DB_LoadXAssets;
        Sig("8B 3D ?? ?? ?? ?? 4F 8B 03 89 44 24 20 0F 88", GAType::Data, 2, Lambda::DereferenceAddress) > g_zoneCount;
        // DB_QueueZones(zoneInfo[], count) (0x7FDDD0): what DB_LoadXAssets hands the zones it loads to, copied for the
        // database thread; the film's map comes through it even when another plugin (Redacted's ZonePlugin) calls
        // DB_LoadXAssets past a hook at its start
        Sig("?? ?? ?? ?? ?? ?? 40 53 55 8B 6C 24 10 75 0F 68", GAType::Code, 0) > DB_QueueZones;
        // A weapon's camo as the client draws a player's (0x481090, through 0x437760): for this frame, an image of the
        // models of a mask (bits of a DObj's models) replaced by another, R_AddImageOverride(mask, from, to, &slot)
        // (0x726660), and a constant of their materials set, R_AddConstOverride(mask, code, x, y, z, w, &slot)
        // (0x726830; 0xB5 the camo pattern's offset and scale); the slot, -1 to start a list, goes to
        // R_AddDObjToScene as its ninth argument
        Sig("?? ?? ?? ?? ?? 4C 24 0C 8B 54 24 08 50 8B 44 24 08 51 52 6A 00 50 E8 ?? ?? ?? ?? 83 C4 14 C3 CC 56 57 8B 7C 24 10",
            GAType::Code, 0)
            > R_AddImageOverride;
        Sig("?? ?? ?? ?? ?? 0F 10 44 24 18 8B 4C 24 08 8B 54 24 04 50 83 EC 10", GAType::Code, 0) > R_AddConstOverride;
        // A camo that is materials of its own (gold, diamond, Day of the Dead: WeaponCamo's camoMaterials), as the
        // client puts it on a player's gun (0x437760): a material of the models of a mask drawn as another,
        // R_AddMaterialOverride(mask, from, to, &slot) (0x726680); a constant of that material set,
        // R_AddMaterialConstOverride(mask, material, code, x, y, z, w, &slot) (0x726750; 0xB9 the camo's own); and
        // an image of that material replaced by another, the function R_AddImageOverride hands on to with no
        // material (0x726590: mask, material, from, to, &slot)
        Sig("?? ?? ?? ?? ?? 10 85 FF 74 42 8B 74 24 14 85 F6 74 3A 3B FE 74 36 A1", GAType::Code, 0)
            > R_AddMaterialOverride;
        Sig("?? ?? ?? ?? ?? 05 84 79 46 00 B9 01 00 00 00 F0 0F C1 08 0F B7 C1 BA 00 04 00 00 66 3B C2 72 19 A1",
            GAType::Code, 0)
            > R_AddMaterialConstOverride;
        // actors' events: FX_PlayOrientedEffect(localClientNum, def, startTime, origin, axis[3][3], 1.0f, 0)
        // (0x67F2D0) as the client script's playfx plays one (0x6C0FB0), with cg's time (*0x113F18C, +0x4808C);
        // CG_PlaySoundAlias(localClientNum, entnum, origin, 0, 0, volume, aliasHash) (0x58E920) as its playsound
        // does (0x7BEDB0), the alias's name hashed by SND_HashName (0x58A9D0)
        Sig("?? ?? ?? ?? ?? 0F 10 44 24 18 56 57 50 51 8B 4C 24 24 F3 0F 11 04 24", GAType::Code, 0)
            > FX_PlayOrientedEffect;
        // the scene's effects that loop, kept till their bar ends: FX_SpawnEffect(system, def, msecBegin, origin,
        // axis, 0x7FF, 0x1FF, 0xFF, 0, 0x3FF, offset, 0, 0, -1, scale, 0) (0x5C1C70) as FX_PlayOrientedEffect calls it
        // before letting its reference go; FX_KillEffect(localClientNum, handle, immediately) (0x5FBD70), the effects
        // system (*0x21B29E4) +0x2D4 its being up
        Sig("68 FF 03 00 00 6A 00 68 FF 00 00 00 68 FF 01 00 00 68 FF 07 00 00 51 8B 4C 24 40 52 50 51 57 ?? ?? ?? ?? ?? 8B F0",
            GAType::Code, 31, Lambda::FollowCall)
            > FX_SpawnEffect;
        Sig("?? ?? ?? ?? ?? 80 B8 D4 02 00 00 00 56 8B F0 74 21 8B 4C 24 0C 51 50 E8", GAType::Code, 0) > FX_KillEffect;
        // FX_GetBoneOrientation(localClientNum, dobjHandle, boneIndex, orientation, 0) (0x5C7480): where the bone an
        // effect is bolted to is, each frame (FX_UpdateEffectBolt, 0x819970); false, and the effect is stopped and
        // left where it was, unless the entity of the handle is valid (cg_entities +0x378 & 2, 0x819820)
        Sig("?? ?? ?? ?? ?? 57 8B 7C 24 0C 57 8B C3 E8 ?? ?? ?? ?? 83 C4 04 84 C0 75 03 5F 5B C3 55 8B 6C 24 18 85 ED 78",
            GAType::Code, 0)
            > FX_GetBoneOrientation;
        Sig("8B 44 24 1C 6A FF 8B 3D ?? ?? ?? ?? 6A 00 6A 00 68", GAType::Data, 8,
            Lambda::DereferenceAddress)
            > fx_system;
        // the script strings' text: a string's at the buffer (this pointer, 0x2C22AA4) + 24 * its number + 4, its length's
        // low byte at + 3 (SL_FindStringOfSize, 0x4C2626)
        Sig("8B 7D 04 8B 0D ?? ?? ?? ?? 0F B6 D3 8D 04 7F", GAType::Data, 5, Lambda::DereferenceAddress) > scrStrings;
        Sig("A1 ?? ?? ?? ?? 8B 98 8C 80 04 00 6A 01 6A 01 E8", GAType::Data, 1, Lambda::DereferenceAddress) > cgArray;
        Sig("8D 4C 24 28 23 C1 50 68 FE 03 00 00 56 ?? ?? ?? ?? ?? 50", GAType::Code, 13, Lambda::FollowCall)
            > CG_PlaySoundAlias;
        Sig("?? ?? ?? ?? ?? 85 ED 74 51 80 7D 00 00 74 4B 8B C5 8D 50 01", GAType::Code, 0) > SND_HashName;
        Sig("8D 2C FF 8D 2C ED ?? ?? ?? ?? 8D 64 24", GAType::Data, 6, Lambda::DereferenceAddress) > g_zoneFlags;
        // R_AddOmniLightToScene(origin, radius, r, g, b, intensity) (0x726F00): what the effects add their lights with
        Sig("?? ?? ?? ?? ?? F8 83 EC 0C 80 3D ?? ?? ?? ?? 00 56 0F 84 ?? ?? ?? ?? 83 3D ?? ?? ?? ?? 00 0F 84 ?? ?? ?? ?? "
            "0F 57 C9 F3 0F 10 45 0C 0F 2F C8",
            GAType::Code, 0) > R_AddOmniLightToScene;
        // R_AddSpotLightToScene(origin, axis[3][3], radius, innerFraction, startRadius, endRadius, r, g, b, intensity,
        // def) (0x727110): a cone from origin along axis[0], half angle atan((end - start) / radius), its inner part
        // innerFraction of that; def null takes the default light def
        Sig("?? ?? ?? ?? ?? F8 83 EC 28 80 3D ?? ?? ?? ?? 00 56 8B 75 0C F3 0F 10 06 F3 0F 11 44 24 20", GAType::Code, 0)
            > R_AddSpotLightToScene;
        // the scene's lights, what the two above add to: how many there are (0x3553BFC, up to 32) and the first of them
        // (0x3553AA0, 0x160 bytes each, the first added is number 1), both from where R_AddSpotLightToScene takes its
        // place. A light starts with its type (2 a spot) and a 1 if it may take a shadow map (see Lights.cpp)
        Sig("B9 ?? ?? ?? ?? BF 01 00 00 00 F0 0F C1 39 47 69 FF 60 01 00 00 F3 0F 10 45 1C F3 0F 5C 45 18", GAType::Data, 1,
            Lambda::DereferenceAddress)
            > sceneLightCount;
        Sig("81 C7 ?? ?? ?? ?? C7 47 38 01 00 00 00 F3 0F 5E C1 E8", GAType::Data, 2, Lambda::DereferenceAddress)
            > sceneLights;
        // the loaded film's name (0x30D3380, 256 characters), which demo_play compares its argument with
        Sig("68 ?? ?? ?? ?? 85 C0 75 24 68 ?? ?? ?? ?? 8D 44 24 34 68 00 01 00 00", GAType::Data, 1,
            Lambda::DereferenceAddress) > filmName;
        // the film's bytes in memory (0x3205678, then its size and the read position): what the theater plays from,
        // filled by the lobby's download (downloaddemofile, 0x66DA80), set up by 0x6A45B0(size) with VirtualAlloc
        Sig("56 E8 ?? ?? ?? ?? 56 6A 00 50 A3 ?? ?? ?? ?? E8 ?? ?? ?? ?? 83 C4 10 89 35 ?? ?? ?? ?? C7 05 ?? ?? ?? ?? "
            "00 00 00 00 5E C3",
            GAType::Data, 11, Lambda::DereferenceAddress) > filmBuffer;
        // xpartygo's handler (0x5CD780): starts the party's match (0x66AEE0, which loads the party's map). The lobby
        // the Demo tab opens has it sent by its start timer once it has party_minplayers (see Theater.cpp)
        Sig("?? ?? ?? ?? ?? 84 C0 74 12 68 ?? ?? ?? ?? E8 ?? ?? ?? ?? 83 C4 04 83 F8 01 75 0F 6A 00 68 ?? ?? ?? ?? "
            "E8 ?? ?? ?? ?? 83 C4 08 C3",
            GAType::Code, 0) > xpartyGo;
        // the party's auto start (0x7F8EE0, the session in eax): counts a lobby with party_minplayers down to its
        // match (see Theater.cpp)
        Sig("?? ?? ?? ?? ?? F0 E8 ?? ?? ?? ?? 56 8B E8 E8 ?? ?? ?? ?? 56 8B F8 E8 ?? ?? ?? ?? 83 C4 08 3B F8 8B C6 0F 95 "
            "C3 E8",
            GAType::Code, 0) > partyAutoStart;
        // the game's last-chance exception filter (0x68B930, set with SetUnhandledExceptionFilter at 0x5F335F): the
        // exception's ReportFault, then Com_Error(0, "Unhandled exception caught\n") (0x58FC30), which with a film
        // playing ends the film and then waits for good on an event its teardown never sets (see Theater.cpp)
        Sig("?? ?? ?? ?? ?? 00 50 E8 ?? ?? ?? ?? 68 ?? ?? ?? ?? 6A 00 E8 ?? ?? ?? ?? 83 C4 08 B8 01 00 00 00 C3",
            GAType::Code, 0) > unhandledFilter;
        // the session's modes (0x2562AC4; the LUI's SessionModeSet* set its bits, 2 the online game), read by the
        // test of bit 2 at 0x510930
        Sig("A0 ?? ?? ?? ?? C0 E8 02 24 01 C3", GAType::Data, 1, Lambda::DereferenceAddress) > sessionModes;
        // the frame's colour grade set up (0x72B7B0(frame, refdef, ...)): from the vc_ dvars with r_filmUseTweaks,
        // else copied from refdef + 0x90 (Filmtweaks.cpp)
        Sig("?? ?? ?? ?? ?? 53 8B 5C 24 10 55 56 8B 74 24 10 8B AE 7C 07 00 00 57 50 E8", GAType::Code, 0) > setupFilm;
        // the render targets' images (0x3A24A88, 0x50 bytes each, in the order of the names at 0x1064270: the sun's
        // and spot shadow maps, then $floatz, the scene's linear depth). An image's shader resource view is at +0 (the
        // render target's made by 0x75CF80: CreateShaderResourceView into the image), its name at +0x48.
        Sig("8D 34 80 8B 04 85 ?? ?? ?? ?? 0F B7 CA 0F B7 53 16 89 4C 24 44 66 8B CD 66 D3 EA C1 E6 04 81 C6",
            GAType::Data, 32, Lambda::DereferenceAddress) > renderTargetImages;
        // xpartyplaydemo's handler (0x92AF00): with the session mode theater (Com_SessionMode_IsMode(5), 0x6F7570, a
        // test of the mask at 0x2560890) or the party session (0x12A7000) running, sets up the session's players for
        // the film (0x675E90) and sends demo_play <ui_demoname>. Its code holds both addresses (Theater.cpp)
        Sig("?? ?? ?? ?? ?? ?? ?? 83 C4 04 84 C0 75 12 68 ?? ?? ?? ?? E8 ?? ?? ?? ?? 83 C4 04 83 F8 01 75 0F 6A 00 68 "
            "?? ?? ?? ?? E8 ?? ?? ?? ?? 83 C4 08 C3 6A 05",
            GAType::Code, 0) > xpartyPlayDemo;

#undef Sig
#undef Lambda
    };
}  // namespace IWXMVM::T6::Signatures
