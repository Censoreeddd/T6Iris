#pragma once
#include "StdInclude.hpp"
#include "Types/Fog.hpp"

// What the Look tab's Fog and Dvars sections set: the game's fog, and any dvar the user adds by name. A value set here is held: put into the dvar each frame, so the game's own script or a film's start
// doesn't take it back, and kept with the list (dvars.json beside the mod's configuration) for the next time.
namespace IWXMVM::Components::DvarControls
{
    // The fog set from the Look tab's Fog section, while it is on: put in place of the film's own each frame
    // (GameInterface::SetFog), and kept with the dvars
    struct FogState
    {
        bool on = false;
        // whether the values are ones set here (kept as the fog is turned off and on again), not yet the first ones
        bool set = false;
        Types::Fog fog;
    };
    const FogState& GetFog();
    void SetFog(const FogState& state);
    // The Look tab's Low Poly section: an old console's look, kept with the dvars and put in place each frame while on
    struct RetroState
    {
        bool on = false;
        bool blockyTextures = true;  // the textures unfiltered, each texel a square
        int textureDetail = 4;       // how many times halved the textures are (0 as they are, to 6)
        // how much sooner the models turn to their simpler ones (1 as they do, to 8): the game draws a model simpler
        // the farther it is, and this many times farther is how far it takes each to be (the game's own to do, where
        // it picks a model's version; r_forceLod does nothing in the game as released)
        float modelSimplicity = 4.0f;
    };
    const RetroState& GetRetro();
    void SetRetro(const RetroState& state);
    // Fogs kept by name, to set again (the Fog section's presets): kept with the dvars. Saving under a name there
    // is replaces that one.
    const std::vector<std::pair<std::string, Types::Fog>>& GetFogPresets();
    void SaveFogPreset(const std::string& name, const Types::Fog& fog);
    void DeleteFogPreset(const std::string& name);

    // The dvars a movie's config most often sets, shown in the Dvars section without being added, each with the
    // value such a config gives it (ApplyBasic holds them all at those). The renderer's own settings such a config
    // has too (antialiasing, texture filtering, the SSAO method) are left out: the game takes those only as it
    // starts, and one it can't start with (16 antialiasing samples) stops it starting at all. Left out too: the
    // dvars the editor sets itself (the Lens tab's depth of field, the sun, the 2D elements, the camera's near
    // clip, the speed): a second control for one would fight the first. A dvar the game doesn't have, or that it
    // takes only as it starts, is not shown (GetDvarInfo has none for it).
    struct BasicDvar
    {
        std::string_view name;
        std::string_view value;  // empty for one such a config leaves alone (the sky's, the ambient light's: to taste)
    };
    inline constexpr std::array<BasicDvar, 74> BASIC{{
        {"cg_chatHeight", "0"},
        {"cg_drawCrosshair", "0"},
        {"cg_useColorControl", ""},
        {"cg_colorHue", ""},
        {"cg_colorSaturation", ""},
        {"cg_colorScale", ""},
        {"cg_colorTemp", ""},
        {"cg_drawGun", "1"},
        {"cg_fov", "80"},
        {"cg_fov_default", "80"},
        {"cg_fovscale", "1.125"},
        {"cg_gun_x", "0"},
        {"cg_gun_y", "0"},
        {"cg_gun_z", "0"},
        {"cg_overheadIconSize", "0"},
        {"cg_overheadNamesSize", "0"},
        {"cg_overheadRankSize", "0"},
        {"cg_centertime", "0"},
        {"con_gameMsgWindow0LineCount", "4"},
        {"con_gameMsgWindow0MsgTime", "5"},
        {"g_TeamColor_Axis", "0.65 0.57 0.41 1"},
        {"g_TeamColor_Allies", "0.52 0.28 0.28 1"},
        {"phys_gravity", "-800"},
        {"phys_gravity_dir", ""},
        {"ragdoll_enable", "1"},
        {"ragdoll_max_life", ""},
        {"r_skytransition", "0"},
        {"r_skyColorTemp", ""},
        {"r_sky_intensity_factor0", ""},
        {"r_sky_intensity_factor1", ""},
        {"r_lightTweakAmbient", ""},
        {"r_lightTweakAmbientColor", ""},
        {"r_lightTweakSunDiffuseColor", ""},
        {"r_exposureTweak", ""},
        {"r_exposureValue", ""},
        {"r_dofHDR", "2"},
        {"r_dof_viewModelEnd", ""},
        {"r_heroLightScale", "1 1 1"},
        {"r_modellimit", "1024"},
        {"r_dobjLimit", "512"},
        {"r_skipPvs", "0"},
        {"r_clearColor", "0 0 0 0"},
        {"r_clearColor2", "0 0 0 0"},
        {"r_bloomTweaks", "0"},
        {"r_bloomHiQuality", "1"},
        {"r_zfar", ""},
        {"r_ssaoScale", ""},
        {"r_ssaoRadius", ""},
        {"r_ssaoBias", ""},
        {"r_ssaoIntensity", ""},
        {"r_autoLodScale", "0"},
        {"r_lodBiasRigid", "-1000"},
        {"r_lodBiasSkinned", "-1000"},
        {"r_lodScaleRigid", "1"},
        {"r_lodScaleSkinned", "1"},
        {"waypointIconWidth", "0"},
        {"waypointIconHeight", "0"},
        {"waypointOffscreenPointerHeight", "0"},
        {"waypointOffscreenPointerWidth", "0"},
        {"hud_health_pulserate_critical", "0"},
        {"hud_health_pulserate_injured", "0"},
        {"hud_health_startpulse_critical", "0"},
        {"hud_health_startpulse_injured", "0"},
        {"hud_healthOverlay_phaseEnd_pulseDuration", "0"},
        {"hud_healthOverlay_phaseEnd_toAlpha", "0"},
        {"hud_healthOverlay_phaseOne_pulseDuration", "0"},
        {"hud_healthOverlay_phaseOne_toAlphaAdd", "0"},
        {"hud_healthOverlay_phaseThree_pulseDuration", "0"},
        {"hud_healthOverlay_phaseThree_toAlphaMultiplier", "0"},
        {"hud_healthOverlay_phaseTwo_pulseDuration", "0"},
        {"hud_healthOverlay_phaseTwo_toAlphaMultiplier", "0"},
        {"hud_healthOverlay_pulseStart", "0"},
        {"hud_healthOverlay_regenPauseTime", "0"},
        {"bg_weaponBobMax", "4"},
    }};
    // A .cfg's dvars written straight into the game (each line's name and value, with or without set, seta...):
    // the console refuses the ones the game protects (most of the renderer's: the sky's, the ambient light's),
    // so a .cfg run through it alone left those as they were. How many were set. Not held: a .cfg is run once.
    std::size_t ApplyConfig(std::string_view text);
    // every basic dvar the game has, held at its value above; how many were
    std::size_t ApplyBasic();
    // every basic dvar let go: back to the game's own
    void ReleaseBasic();

    void Initialize();

    // The renderer's start-up settings an earlier build held (antialiasing, SSAO, texture filtering), found in the
    // saved list as it was read and taken out of it: the game puts those back to its own as it starts, this once
    const std::vector<std::string>& GetDroppedStartupDvars();

    // the dvars added by name, in the order they were
    const std::vector<std::string>& GetAdded();
    // adds one (a name, or a name and its value as the console takes them: cg_fov 90); false (with why) for a
    // name the game doesn't have or a dvar that has no control
    bool Add(std::string name, std::string& why);
    void Remove(std::string_view name);

    // the value held for a dvar, if one is
    std::optional<std::array<float, 4>> GetHeld(std::string_view name);
    // holds a value: set now and each frame from now on
    void Hold(std::string_view name, const std::array<float, 4>& value);
    // lets go of a dvar: its value back to the game's own
    void Release(std::string_view name);
}  // namespace IWXMVM::Components::DvarControls
