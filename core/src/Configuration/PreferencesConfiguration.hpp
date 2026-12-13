#pragma once
#include "Configuration.hpp"
#include "Types/Keyframe.hpp"
#include "UI/Motions.hpp"
#include "UI/SavedLayouts.hpp"
#include "UI/Styles.hpp"
#include "UI/StylesJson.hpp"

#include <map>

namespace IWXMVM
{
    class PreferencesConfiguration
    {
       public:
        static PreferencesConfiguration& Get()
        {
            static PreferencesConfiguration instance;
            return instance;
        }

        PreferencesConfiguration(PreferencesConfiguration const&) = delete;
        void operator=(PreferencesConfiguration const&) = delete;

        void Deserialize(const nlohmann::json& j);
        void Serialize(nlohmann::json& j) const;


        bool showKeybindHints = true;

        // the editor's look (UI::Styles): "classic" is the editor as it has been, which the colors, shape and glass
        // below are for; or one of the built-in looks (studio, cockpit, motion, glass), which have their own of those
        std::string uiStyle = "classic";
        // how the editor moves (UI::Motions): "auto" goes with the look, or one of the styles of animation by its id
        // (off, quick, smooth, springy, liquid, pulse)
        std::string uiMotion = "auto";
        // the colors the user changed in each built-in look, by its id (a look not in here has its own colors)
        UI::Styles::Tints uiTints;
        // what the built-in looks add over the view (Classic has none): the strip of tool buttons down its left
        // edge in place of the gizmo's row, the chips at its top right, and the scene list, a card of
        // the scene's actors beside the strip (opened from its list button, the View menu or here)
        bool uiToolStrip = true;
        bool uiReadouts = true;
        bool uiSceneList = false;

        // the editor's palette (UI::Palettes), as the launcher keeps it too; "custom" the user's own, of these (0xRRGGBB)
        // (a first start's: the T6Iris look, black glass with white text)
        std::string palette = "custom";
        std::uint32_t customBackground = 0x000000;
        std::uint32_t customText = 0xFFFFFF;
        std::uint32_t customAccent = 0x000000;
        // the timeline's playhead in a colour of its own (0xRRGGBB), not the palette's accent, to stand out
        bool playheadOwnColor = true;
        std::uint32_t playheadColor = 0xFF3B30;
        // the editor's shape: corners' rounding (0 square to 1 round), spacing (0 compact, 1 as it was, 2 roomy), and
        // frames' borders
        float uiRounding = 1.0f;
        int uiSpacing = 2;
        bool uiBorders = true;
        // glass: the editor's panels see-through and frosted over a wallpaper (an image file's path; empty for a soft
        // backdrop of the palette's own)
        bool uiGlass = true;
        std::string uiWallpaper;
        // the glass's liquid gradient (without a wallpaper): its glow's colour and the deep colour it glows in, which
        // the editor's own colours come from too (0xRRGGBB)
        std::uint32_t uiGlassColor = 0x000000;
        std::uint32_t uiGlassBase = 0x000000;
        // the editor's font: "" Alte Haas Grotesk (its own), a Windows font's name (UI::Fonts), or a .ttf / .otf file's path
        std::string uiFont;

        // the game mod the Demo tab last switched to (its name, empty for none), which
        // the launcher starts the game with next; none until a switch
        std::optional<std::string> gameMod;

        // the UI's size: 1 sizes the font from the window's width, as it always was (see UI::LayoutMath)
        float uiScale = 1.0f;
        // what the layout's splitters were set to, in ems (see UI::LayoutMath)
        float layoutPanel = 26.0f;
        float layoutTimeline = 14.0f;
        float layoutTimelineWithGraph = 25.0f;
        // Shared with other Iris sessions through saved-layouts.json, separately from ordinary config writes.
        UI::SavedLayouts::Collection savedLayouts;
        // what the view shows besides the game (View menu)
        bool showCampath = true;     // the campath's nodes and line, in the free and orbit cameras
        bool showActorRings = true;  // the rings under actors, on the Actors tab
        bool showActorPaths = true;  // the paths of the actors that aren't selected, faint, on the Actors tab
        bool showSafeFrames = false;
        // the lines the mod draws over the view (View menu): how wide on the screen, how strong (0 to 1)
        float viewLineWidth = 2.0f;
        float viewLineStrength = 1.0f;
        // the gizmos, paths and rings drawn smoother and clearer (Graphics/OverlayStyle.hpp), or as they were
        bool viewRefined = true;
        // the ImGui demo and the debug panel in the Help menu
        bool developerTools = false;
        // each demo's scene and keys kept inside its file too, for anyone with the mod who plays it (see DemoFile)
        bool sceneInFilm = true;
        // the mod's blurs and lens effects drawn after ReShade's effects, not before them
        bool effectsAfterReShade = false;
        // Black Ops 2 with anti-aliasing on: ReShade can't read the game's depth buffer (multisampled), so its effects
        // are given the depth with its samples resolved to one, the lens blur's, as their DEPTH texture
        bool reshadeAntiAliasedDepth = true;
        // Black Ops 2: the game's own sun flare, glare and blinding fade out where the sun is behind something (a wall,
        // a prop, the map): its own check of that didn't hide them in the editor's cameras
        bool hideGameSunFlare = true;
        // a campath loaded from a file starts at the camera (its first node where the camera is, facing the way it
        // does), so the same movement goes wherever you've flown to; off, it comes in where it was saved
        bool campathLoadsAtCamera = true;
        // the logo animation played once as the game starts
        bool showIntroLogo = true;
        // the update check (see UI::UpdateCheck): nothing is sent before it is allowed. At a start of the game it
        // asks, looks without asking, or does neither
        static constexpr int UPDATE_CHECK_ASK = 0, UPDATE_CHECK_ALWAYS = 1, UPDATE_CHECK_NEVER = 2;
        int updateCheck = UPDATE_CHECK_ASK;
        // models drawn at their best detail while a film plays, however far they are
        bool bestModelDetail = true;
        // Black Ops 2: the multiplayer game's other factions' characters (68 models) joining the Actors tab's list, built
        // from T6iris-mp-characters.bin (in Plugins\T6iris\packs) a few seconds into a film
        bool extraCharacters = true;
        // Black Ops 2: the campaign's named people (Woods, Hudson, Menendez, Harper, Salazar...: 26 models) joining the
        // Actors tab's list under their missions, built from T6iris-campaign-models.bin (in Plugins\T6iris\packs) a little
        // after the multiplayer ones
        bool campaignCharacters = true;
        // Black Ops 2: the zombies maps' zombies (50 models) joining the Actors tab's list under "Zombies", built from
        // T6iris-zombie-models.bin (in Plugins\T6iris\packs) a little after the campaign's
        bool zombieCharacters = true;
        // Black Ops 2: the campaign's civilians (141 people of Panama, Nicaragua, Pakistan, Karma and Monsoon: villagers,
        // coke workers, club guests, hotel and club staff, scientists, Red Cross staff) joining the Actors tab's list under
        // "Civilians", built from T6iris-civilian-models.bin and T6iris-civilian-models-2.bin (in Plugins\T6iris\packs) a
        // little after the zombies'
        bool civilianCharacters = true;
        // Black Ops 2: the actors' faces move with the face animations the game has (pf_*), as its players' faces do
        // (the Actors tab's Face: Auto and the Face row); off, they stay still but for the eyes turning and the lids blinking
        bool movingFaces = true;
        // how near the camera something can be before it's cut away, in the game's units (the game's own: 4)
        float nearClip = 1.0f;
        // a guide for framing drawn over the view (only the editor shows it): 0 none, 1 the rule of thirds, 2 the
        // golden ratio's lines, 3 the golden (Fibonacci) spiral, 4 the diagonals; the spiral turned (bit 0 mirrored
        // left to right, bit 1 top to bottom)
        int compositionGuide = 0;
        int compositionGuideTurn = 0;
        // the first-run card's steps done by name, and whether it was closed (see UI::GettingStarted)
        std::vector<std::string> gettingStartedDone;
        bool gettingStartedHidden = false;

        float freecamSpeed = 300.0f;
        float freecamMouseSpeed = 0.1f;

        float orbitRotationSpeed = 0.15f;
        float orbitMoveSpeed = 0.3f;
        float orbitZoomSpeed = 0.8f;

        // Auto Ease (see Components::KeyframeManager): whether new campaths ease out of
        // their first node and into their last (or of every node, 6.5), and by how much (0 to 1)
        bool autoEase = true;
        float autoEaseStart = 0.3f;
        float autoEaseEnd = 0.3f;
        Types::AutoEaseNodes autoEaseNodes = Types::AutoEaseNodes::FirstAndLast;

        std::filesystem::path captureOutputDirectory = std::filesystem::path();

        std::vector<std::filesystem::path> additionalDemoSearchDirectories;  // Directories added by the user, to be searched

        std::vector<std::filesystem::path> recentVisualPresets;  // Presets of the Visuals tab, the most recent last

        std::vector<std::string> favoriteDeathAnimations;  // by name, see Components::PlayerAnimation
        std::vector<std::string> favoriteActorAnimations;  // by name, see Components::Actors
        std::vector<std::string> favoriteCharacters;       // by id, see Components::Actors
        std::vector<std::string> recentActorAnimations;    // the latest first
        // the effects starred in the effect browser and those last added to the scene, the latest first, by name (see
        // Components::Actors)
        std::vector<std::string> favoriteEffects;
        std::vector<std::string> recentEffects;
        // the props last added to the scene, the latest first
        std::vector<std::string> recentProps;
        // the pages of an actor whose Advanced fold is open ("look", "clip", "movement", "event")
        std::vector<std::string> actorsAdvancedOpen;
        // the Look tab's sections open (Components::VisualsLogic::ReadOpenSections), none at first
        std::vector<std::string> lookSectionsOpen;
        // the Camera, Lens and Record tabs' sections closed, none at first
        std::vector<std::string> panelSectionsClosed;
        // presets of actors' looks and clips by name: {"looks": {name: look}, "clips": {name: clips}}, see
        // Components::Actors
        nlohmann::json actorPresets = nlohmann::json::object();
        // presets of the lens and its bokeh by name: {name: preset}, see Components::BokehPresets
        nlohmann::json bokehPresets = nlohmann::json::object();
        // what the user says of reload animations, by animation (see Components::ReloadProfiles)
        nlohmann::json reloadProfiles = nlohmann::json::object();
        // this PC's values of the Look tab's Quality section, while working and while Record runs (see
        // Components::QualityLogic)
        nlohmann::json quality = nlohmann::json::object();
        // the map effects hidden in the Look tab, by level: {level: [definition...]}
        nlohmann::json hiddenMapEffects = nlohmann::json::object();
        // the Look tab's Light section's values and the sun's shine, by name, kept for the next time
        // the game runs (they are the screen passes' settings, not part of a film's look)
        nlohmann::json lighting = nlohmann::json::object();
        // and the Weather section's, the same way
        nlohmann::json weather = nlohmann::json::object();

       private:
        PreferencesConfiguration();

        const std::string_view NODE_SHOW_KEYBIND_HINTS = "showKeybindHints";
        const std::string_view NODE_PALETTE = "palette";
        const std::string_view NODE_APPEARANCE = "appearance";
        const std::string_view NODE_GAME_MOD = "gameMod";
        const std::string_view NODE_UI_SCALE = "uiScale";
        const std::string_view NODE_LAYOUT = "layout";
        const std::string_view NODE_SHOW_CAMPATH = "showCampath";
        const std::string_view NODE_SHOW_ACTOR_RINGS = "showActorRings";
        const std::string_view NODE_SHOW_ACTOR_PATHS = "showActorPaths";
        const std::string_view NODE_SHOW_SAFE_FRAMES = "showSafeFrames";
        const std::string_view NODE_VIEW_LINES = "viewLines";
        const std::string_view NODE_DEVELOPER_TOOLS = "developerTools";
        const std::string_view NODE_SCENE_IN_FILM = "sceneInFilm";
        const std::string_view NODE_GETTING_STARTED = "gettingStarted";
        const std::string_view NODE_FREECAM_SPEED = "freecamSpeed";
        const std::string_view NODE_FREECAM_MOUSE_SPEED = "freecamMouseSpeed";
        const std::string_view NODE_ORBIT_ROTATION_SPEED = "orbitRotationSpeed";
        const std::string_view NODE_ORBIT_MOVE_SPEED = "orbitMoveSpeed";
        const std::string_view NODE_ORBIT_ZOOM_SPEED = "orbitZoomSpeed";
        const std::string_view NODE_AUTO_EASE = "autoEase";
        const std::string_view NODE_CAPTURE_OUTPUT_DIRECTORY = "captureOutputDirectory";
        const std::string_view NODE_ADDITIONAL_DEMO_SEARCH_DIRECTORIES = "additionalDemoSearchDirectories";
        const std::string_view NODE_RECENT_VISUAL_PRESETS = "recentVisualPresets";
        const std::string_view NODE_FAVORITE_DEATH_ANIMATIONS = "favoriteDeathAnimations";
        const std::string_view NODE_FAVORITE_ACTOR_ANIMATIONS = "favoriteActorAnimations";
        const std::string_view NODE_FAVORITE_CHARACTERS = "favoriteCharacters";
        const std::string_view NODE_RECENT_ACTOR_ANIMATIONS = "recentActorAnimations";
        const std::string_view NODE_FAVORITE_EFFECTS = "favoriteEffects";
        const std::string_view NODE_RECENT_EFFECTS = "recentEffects";
        const std::string_view NODE_RECENT_PROPS = "recentProps";
        const std::string_view NODE_ACTORS_ADVANCED = "actorsAdvanced";
        const std::string_view NODE_LOOK_SECTIONS_OPEN = "lookSectionsOpen";
        const std::string_view NODE_PANEL_SECTIONS_CLOSED = "panelSectionsClosed";
        const std::string_view NODE_ACTOR_PRESETS = "actorPresets";
        const std::string_view NODE_BOKEH_PRESETS = "bokehPresets";
        const std::string_view NODE_RELOAD_PROFILES = "reloadProfiles";
        const std::string_view NODE_QUALITY = "quality";
        const std::string_view NODE_HIDDEN_MAP_EFFECTS = "hiddenMapEffects";

    };
}  // namespace IWXMVM