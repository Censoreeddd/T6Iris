#pragma once
#include "UI/TrackTarget.hpp"
#include <set>
#include "UI/UIComponent.hpp"
#include "nlohmann/json.hpp"
#include "glm/vec3.hpp"
#include "Types/dof.hpp"
#include "Types/Filmtweaks.hpp"
#include "Components/VisualConfiguration.hpp"
#include "Components/VisualsLogic.hpp"
#include "Components/QualityLogic.hpp"
#include "Components/ReShadeLogic.hpp"
#include "Components/LensTypes.hpp"

namespace IWXMVM::UI
{
    class VisualsMenu : public UIComponent
    {
       public:
        void Render() final;
        void Release() final;

        // the settings as the tab has them (keyed ones as they were applied last)
        const Components::VisualConfiguration::Settings& GetSettings() const
        {
            return visuals;
        }
        // what Reset goes back to, the map's (the harness's)
        const Components::VisualConfiguration::Settings& GetDefaults() const
        {
            return defaultVisuals;
        }
        // Loads a preset file (nothing: the Default preset) as its combo does, once the tab draws next
        void RequestPreset(std::optional<std::filesystem::path> path);
        // opens or closes a fold of the ReShade section, by its technique's id (the harness's)
        void SetReShadeFoldOpen(const std::string& techniqueId, bool open);
        // sets Surface depth's rows as the tab would, a step of the undo history (the harness's)
        void SetSurface(bool on, float depth, float bumpStrength);
        // shows a property's row when the tab draws next: its section open, scrolled to and flashing (a key picked on
        // the timeline)
        void ShowRow(Types::KeyframeablePropertyType type);
        // the ReShade tab: whether ReShade is there and has its effects loaded, and its effects (RenderReShade)
        void RenderReShadeTab();
        // The Depth of Field as a band of the Camera tab's Lens section (CameraMenu draws it there): its edits are
        // steps of the undo history as in the Look tab
        void RenderDepthOfFieldSection();
        // A key of the depth of field's or the lens flare's picked on the timeline: the Lens section and the band of
        // its row open and the row flashes (the Camera menu calls it as it starts the Lens section)
        void ShowRequestedLensRow();
        // The Lens Type picker (the Camera menu draws it, with the lens's rows): the kind of lens the lens and the
        // Depth of Field's bokeh are (Components::LensTypes), or none; and a kind (by its place in TYPES) put on the
        // bokeh when the Depth of Field section draws next, a step of the undo history as a bokeh preset's is
        const Components::LensTypes::Type* GetLensType(const Components::Lens::Settings& lens) const;
        void RequestLensType(std::size_t type);
        // opens or closes a section, saved in config.json
        void SetSectionOpen(Components::VisualsLogic::Section section, bool open);
        // The depth of field's settings as the project saves them ({dvar: [values]}), and set from a project's once
        // the tab has its map's (the next frame in a demo)
        nlohmann::json WriteDepthOfField() const;
        void ReadDepthOfField(const nlohmann::json& saved);

       private:
        struct Preset
        {
            std::string name;
            std::filesystem::path path;
        };
        std::vector<Preset> recentPresets;
        std::optional<nlohmann::json> pendingDepthOfField;

        void Initialize() final;
        // A section's band: folds, as config.json's lookSectionsOpen has it; says whether
        // it's open. With a tooltip, Reset on the band, working closed, sets *reset when pressed; closed, its marks
        // (GetSectionMarks). What's drawn after it when open ends with EndSection.
        bool DrawSection(Components::VisualsLogic::Section section, const char* label,
                         const char* resetTooltip = nullptr, bool* reset = nullptr);
        void EndSection(Components::VisualsLogic::Section section);
        Components::VisualsLogic::SectionMarks GetSectionMarks(Components::VisualsLogic::Section section);
        // opens the section of the row ShowRow asked for and flashes the row, as the tab draws
        void ShowRequestedRow();

        void RenderConfigSection();
        void RenderHud();
        void RenderGameConfigs();
        // The Map Effects section: on a campaign level, its ambient effects by definition,
        // each shown until turned off, which is a step of the undo history and kept for the level in config.json
        void RenderMapEffects();
        void SetHiddenMapEffects(const std::string& level, const std::set<std::string>& hidden);
        void RenderDOF();
        // An older project's directional or radial blur, kept as the depth of field's type, is the Blur section's now
        void UpgradeOlderBlurType();
        void RenderBlur();
        bool RenderLens();
        // The Lens's tilt shift (a band kept sharp, the picture blurring away from it) and split diopter (a second
        // sharp distance on one side of a line), keyed as the other rows are
        bool RenderLensBands();
        // The aperture image's rows, with the Bokeh Shape on Image: its picture, how it's turned, and Invert (not
        // keyed: the picture is the project's, Components::ApertureImage)
        void RenderApertureImage();
        // the Lens's bokeh presets: a combo that applies one and a button that saves the lens and bokeh as a new one
        bool RenderBokehPresets();
        void RenderSky();
        void RenderFog();
        void RenderDvars();
        bool DrawDvarRow(std::string_view dvar, const char* label, const char* tooltip, bool removable);
        // the Lens's focus pin over the game view, and picking it there (OnRenderGameView)
        void DrawFocusPin();
        // (Auto focus has no pin: its look area and the subject it found are drawn instead, while its Smoothing, Look
        // Area or Subject Size is hovered or dragged and a moment after)
        void DrawAutoFocusView(ImVec2 position, ImVec2 size);
        double autoFocusTouchedAt = -100.0;  // when (ImGui's time) one of those three was last hovered or dragged
        int lensRowsShownAt = -100;  // the frame the Lens rows were drawn last
        std::optional<std::size_t> requestedLensType;  // the Lens Type picked, for the section to put on the bokeh
        bool pickingFocus = false;
        bool applyPickedDistance = false;
        int pickedAtFrame = 0;
        // Track's pick on the picture (a player, or a spot of the map once its depth is read)
        TrackPicker focusPicker;
        // and the lens's second sharp point: its pick on the picture
        bool pickingFocus2 = false;
        TrackPicker focusPicker2;
        void RenderSun();
        void RenderLighting();
        void RenderWeather();
        // The sun aimed on the picture as Blender's is in its view: where it is drawn (a marker, or an arrow at the
        // edge toward it), and while aiming, dragged to where it should be
        void DrawSunAim();
        int sunRowsShownAt = -100;  // the frame the Sun rows were drawn last
        bool aimingSun = false;
        bool draggingSun = false;
        float sunTemperature = 5500.0f;  // Kelvin, as the Temperature row last set the color
        // the sun's direction from where it is (unit, toward it), as the game's angles: kept as the map's are (some
        // give the way the light goes, the opposite)
        glm::vec3 SunAngles(glm::vec3 toSun) const;
        glm::vec3 ToSun() const;
        // The Quality section (Features_ShadowQuality): Shadow distance, a setting of
        // the tab (keyed and in presets), the same while working and while Record runs; Shadow quality this PC's, with
        // a value for each (Components::QualityLogic); with Features_SurfaceDepth, Surface depth's On or Off, its Depth
        // and Bump strength, settings of the tab as Shadow distance is
        void RenderQuality();
        // its Surface depth rows, in the section's columns
        void RenderSurfaceRows(float x, float width);
        void RenderTextureRow(float x, float width);
        void RenderFilmtweaks();
        // The Low Poly section (a D3D11 game's), under Quality: small blocky textures and simple models, in the view
        // and in what is recorded (Components::DvarControls' retro look)
        void RenderLowPoly();
        // The ReShade section (under Filmtweaks): ReShade's effects as folds, each with its
        // on/off and its values as rows, keyed as the other rows are; the effects on or keyed first, then All effects
        void RenderReShade();
        void RenderReShadeFold(const ReShade::Effects& effects, const ReShade::Values& values,
                               const Components::ReShadeLogic::Fold& fold);
        void RenderReShadeMissing(const Components::ReShadeLogic::Missing& missing);
        bool RenderFilmtweakRanges();
        bool RenderFilmtweakRange(std::optional<std::size_t> range);  // nullopt edits all ranges

        void UpdateDof();
        void UpdateSun();
        void UpdateFilmtweaks();
        void UpdateHudInfo();
        void UpdateAll();
        // sm_sunSampleSizeNear for the Shadow distance with the shadow map's size now; each frame, as the size changes
        // with a restart of the renderer (a capture's, Apply)
        void UpdateShadows();
        // the Scene shadow quality, if the map isn't of it: the renderer restarts (about 0.6 s)
        void ApplySceneShadows();
        // Surface depth's rows, to the game's drawing (Components::SurfaceDepth); each frame, as keys change them
        void UpdateSurfaces();
        void SetQuality(const Components::QualityLogic::Settings& settings);

        // Keyed settings take their keys' values at the playhead, those the tab doesn't show now too (a range's tab
        // shows only its own); each frame
        void ApplyKeyed();
        // The defaults for the map loaded, as the game has them: settings still at the last map's follow it, and
        // those changed stay, given to the game again, as a world's load sets the sun's dvars back
        void TakeMapDefaults();

        // Changes of the settings are steps of the undo history: what a frame of
        // the tab changed (but keyed settings, which their keys' steps change) goes into an edit
        // (VisualsLogic::Edit), named after the control changed or what the tab says (a preset, a reset), until no
        // control is active (a drag, typing), then becomes one step
        void TrackEdit(const Components::VisualConfiguration::Settings& frameStart, const Preset& presetBefore);
        void EndEditWhenIdle();
        // names the change this frame makes, with a message once it is a step ("Filmtweaks reset")
        void NameChange(std::string label, std::string message);

        void LoadPreset(Preset);
        void LoadDefaultPreset();
        void AddPresetToRecent(Preset);

        Components::VisualConfiguration::Settings visuals;
        Components::QualityLogic::Settings quality;  // as config.json has it
        Components::VisualConfiguration::Settings defaultVisuals;
        // what keys have set since the last map's defaults were taken: those settings aren't the user's
        std::set<Types::KeyframeablePropertyType> keyedSettings;
        bool visualsInitialized = false;
        Preset defaultPreset;
        Preset currentPreset;
        // a preset the harness asked for (nothing inside: the Default preset)
        std::optional<std::optional<std::filesystem::path>> requestedPreset;

        Components::VisualsLogic::Edit edit;
        // the preset chosen before and after the edit, when it chose one
        std::optional<std::pair<Preset, Preset>> editPresets;
        std::optional<std::string> editMessage;
        // what the tab named the change of this frame, and its message
        std::optional<std::string> namedChange;
        std::optional<std::string> namedMessage;
        // the name typed for a bokeh preset to save
        std::string bokehPresetName;

        // the ReShade section's folds open, by their technique's id
        std::set<std::string> openReShadeFolds;
        // the effects it lists first, until a demo loads (ReShadeLogic::GetFolds)
        std::set<std::string> keptReShadeEffects;

        // the section just opened, scrolled into view once it's drawn, and where the one being drawn starts
        std::optional<Components::VisualsLogic::Section> sectionToShow;
        float sectionTop = 0.0f;
        // what ShowRow asked for, and the id of a ReShade row, whose fold opens
        std::optional<Types::KeyframeablePropertyType> requestedRow;
        std::optional<std::string> reShadeRowToShow;
    };
}  // namespace IWXMVM::UI
