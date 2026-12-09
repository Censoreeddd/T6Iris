#include "StdInclude.hpp"
#include "Preferences.hpp"

#include "UI/Theme.hpp"
#include "UI/Fonts.hpp"
#include "Utilities/PathUtils.hpp"

#include "Configuration/PreferencesConfiguration.hpp"
#include "UI/UIManager.hpp"
#include "UI/Layout.hpp"
#include "UI/Components/UpdateCheck.hpp"
#include "Mod.hpp"
#include "Version.hpp"

namespace IWXMVM::UI
{
    namespace
    {
        // whether a control changed a preference this frame, to save them once (not every frame of a drag)
        bool changed = false;
    }  // namespace

    void Preferences::Initialize()
    {
    }

    // a color of the preferences (0xRRGGBB) with ImGui's picker; whether it changed
    bool EditColor(const char* label, std::uint32_t& rgb)
    {
        float color[3] = {static_cast<float>((rgb >> 16) & 0xFF) / 255.0f, static_cast<float>((rgb >> 8) & 0xFF) / 255.0f,
                          static_cast<float>(rgb & 0xFF) / 255.0f};
        if (!ImGui::ColorEdit3(label, color, ImGuiColorEditFlags_NoInputs))
            return false;
        const auto channel = [](float value) {
            return static_cast<std::uint32_t>(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
        };
        rgb = channel(color[0]) << 16 | channel(color[1]) << 8 | channel(color[2]);
        return true;
    }

    void DrawMiscSection()
    {
        auto& preferences = PreferencesConfiguration::Get();

        // the palette, shared with the launcher: a dot of each one's accent (and the user's own last), the one in use
        // ringed, seven a row
        ImGui::TextDisabled("Colors");
        const auto& current = Theme::Current();
        const float dot = ImGui::GetFrameHeight() * 1.1f;
        auto* drawList = ImGui::GetWindowDrawList();
        const auto custom = Palettes::MakeCustom({preferences.customBackground}, {preferences.customText},
                                                 {preferences.customAccent});
        std::vector<const Palettes::Palette*> palettes;
        for (const auto& palette : Palettes::ALL)
            palettes.push_back(&palette);
        palettes.push_back(&custom);
        for (std::size_t i = 0; i < palettes.size(); ++i)
        {
            const auto& palette = *palettes[i];
            ImGui::PushID(palette.id.data());
            if (i % 7 != 0)
                ImGui::SameLine(0.0f, dot * 0.35f);
            if (ImGui::InvisibleButton("##palette", ImVec2(dot, dot)))
            {
                preferences.palette = palette.id;
                UIManager::Get().ApplyPalette();
                changed = true;
            }
            const auto center = (ImGui::GetItemRectMin() + ImGui::GetItemRectMax()) * 0.5f;
            if (palette.id == current.id)
                drawList->AddCircle(center, dot * 0.5f - 1.0f, Theme::U32(current.text), 24, 2.0f);
            else if (ImGui::IsItemHovered())
                drawList->AddCircle(center, dot * 0.5f - 1.0f, Theme::U32(current.muted), 24, 1.5f);
            // (the background's half and the accent's)
            drawList->AddCircleFilled(center, dot * 0.5f - 4.0f, Theme::U32(palette.bg), 24);
            drawList->PathArcTo(center, dot * 0.5f - 4.0f, -1.5708f, 1.5708f, 16);
            drawList->PathFillConvex(Theme::U32(palette.accent));
            drawList->AddCircle(center, dot * 0.5f - 4.0f, Theme::U32(palette.raised), 24, 1.0f);
            ImGui::SetItemTooltip("%s", std::string(palette.name).c_str());
            ImGui::PopID();
        }
        ImGui::AlignTextToFramePadding();
        ImGui::Text("%s", std::string(current.name).c_str());
        ImGui::SetItemTooltip("The editor's colors (and the launcher's, but for Custom)");

        // the user's own: its three colors
        if (preferences.palette == Palettes::CUSTOM_ID)
        {
            bool edited = EditColor("Background##customBackground", preferences.customBackground);
            ImGui::SameLine();
            edited |= EditColor("Text##customText", preferences.customText);
            ImGui::SameLine();
            edited |= EditColor("Accent##customAccent", preferences.customAccent);
            if (edited)
            {
                UIManager::Get().ApplyPalette();
                changed = true;
            }
        }

        // the timeline's playhead: a colour of its own, or the palette's accent
        changed |= ImGui::Checkbox("Timeline marker in its own color", &preferences.playheadOwnColor);
        ImGui::SetItemTooltip("The line that shows where you are on the timeline; off, it takes the accent color");
        if (preferences.playheadOwnColor)
        {
            ImGui::SameLine();
            changed |= EditColor("##playheadColor", preferences.playheadColor);
        }

        // the shape: corners, spacing and borders
        ImGui::Dummy(ImVec2(0, 4));
        ImGui::TextDisabled("Style");
        const auto row = [](const char* text) {
            ImGui::AlignTextToFramePadding();
            ImGui::Text("%s", text);
            ImGui::SameLine(ImGui::GetFontSize() * 7.0f);
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
        };
        bool styled = false;
        row("Corners");
        styled |= ImGui::SliderFloat("##uiRounding", &preferences.uiRounding, 0.0f, 1.0f,
                                     preferences.uiRounding < 0.01f ? "Square" : "%.2f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SetItemTooltip("Square to round corners on buttons, fields, panels and tabs");
        row("Spacing");
        constexpr std::array SPACINGS = {"Compact", "Normal", "Roomy"};
        styled |= ImGui::Combo("##uiSpacing", &preferences.uiSpacing, SPACINGS.data(), static_cast<int>(SPACINGS.size()));
        styled |= ImGui::Checkbox("Borders round fields and buttons", &preferences.uiBorders);
        styled |= ImGui::Checkbox("Glass panels", &preferences.uiGlass);
        ImGui::SetItemTooltip("See-through, frosted panels over a wallpaper");
        if (preferences.uiGlass)
        {
            row("Wallpaper");
            const std::string wallpaper = preferences.uiWallpaper.empty()
                                              ? "The palette's own"
                                              : PathUtils::ToUtf8(PathUtils::FromUtf8(preferences.uiWallpaper).filename());
            if (ImGui::BeginCombo("##uiWallpaper", wallpaper.c_str()))
            {
                if (ImGui::Selectable("The palette's own", preferences.uiWallpaper.empty()))
                {
                    preferences.uiWallpaper.clear();
                    changed = true;
                }
                if (ImGui::Selectable("An image file..."))
                {
                    if (const auto path = PathUtils::OpenFileDialog(
                            false, OFN_EXPLORER | OFN_FILEMUSTEXIST,
                            "Images\0*.png;*.jpg;*.jpeg;*.bmp;*.dds\0All Files\0*.*\0", "png"))
                    {
                        preferences.uiWallpaper = PathUtils::ToUtf8(*path);
                        changed = true;
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::SetItemTooltip("The picture behind the glass panels (PNG, JPG, BMP or DDS)");
            // the liquid gradient's colours, which the editor's own colours come from while it's glass
            row("Gradient");
            bool tinted = EditColor("Glow##uiGlassColor", preferences.uiGlassColor);
            ImGui::SameLine();
            tinted |= EditColor("Deep##uiGlassBase", preferences.uiGlassBase);
            ImGui::SameLine();
            if (ImGui::SmallButton("Reset##uiGlassReset"))
            {
                preferences.uiGlassColor = 0x000000;
                preferences.uiGlassBase = 0x000000;
                tinted = true;
            }
            if (tinted)
            {
                UIManager::Get().ApplyPalette();
                changed = true;
            }
        }
        if (styled)
        {
            UIManager::Get().ApplyPalette();
            changed = true;
        }

        // the font: Rubik, a Windows one, or a file
        ImGui::Dummy(ImVec2(0, 4));
        ImGui::TextDisabled("Font");
        row("Font");
        const std::string shown = preferences.uiFont.empty() ? "Alte Haas Grotesk (T6Iris)"
                                  : PathUtils::FromUtf8(preferences.uiFont).has_extension()
                                      ? PathUtils::ToUtf8(PathUtils::FromUtf8(preferences.uiFont).filename())
                                      : preferences.uiFont;
        bool fontChanged = false;
        if (ImGui::BeginCombo("##uiFont", shown.c_str()))
        {
            if (ImGui::Selectable("Alte Haas Grotesk (T6Iris)", preferences.uiFont.empty()))
            {
                preferences.uiFont.clear();
                fontChanged = true;
            }
            for (const auto& font : Fonts::ALL)
            {
                const std::string name(font.name);
                if (ImGui::Selectable(name.c_str(), preferences.uiFont == name))
                {
                    preferences.uiFont = name;
                    fontChanged = true;
                }
            }
            if (ImGui::Selectable("A font file..."))
            {
                if (const auto path = PathUtils::OpenFileDialog(false, OFN_EXPLORER | OFN_FILEMUSTEXIST,
                                                                "Fonts\0*.ttf;*.otf\0All Files\0*.*\0", "ttf"))
                {
                    preferences.uiFont = PathUtils::ToUtf8(*path);
                    fontChanged = true;
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("The editor's font. Its size is the UI scale's (View menu)");
        if (fontChanged)
        {
            UIManager::Get().ReloadFonts();
            changed = true;
        }

        ImGui::Dummy(ImVec2(0, 4));
        changed |= ImGui::Checkbox("Blur and lens effects after ReShade's effects", &preferences.effectsAfterReShade);
        ImGui::SetItemTooltip("Depth of field, blur, flares, lens dirt and the shutter are drawn over ReShade's effects, "
                              "not under them. For ReShade effects that read the depth, like MXAO, which shade a "
                              "blurred picture with sharp shadows otherwise. ReShade's grain or sharpening gets blurred "
                              "with it then");
        if (Mod::GetGameInterface()->GetGame() == Types::Game::T6)
        {
            changed |= ImGui::Checkbox("ReShade depth with anti-aliasing", &preferences.reshadeAntiAliasedDepth);
            ImGui::SetItemTooltip("ReShade can't read the game's depth with its anti-aliasing (MSAA) on, so effects that "
                                  "use the depth, like MXAO, depth of field or fog, see none. This gives them the depth "
                                  "with its samples resolved to one, the one the lens blur reads, as ReShade's depth "
                                  "texture. Its depth settings (reversed, upside down) are as without anti-aliasing. With "
                                  "anti-aliasing off it does nothing");
        }
        if (Mod::GetGameInterface()->GetGame() == Types::Game::T6)
        {
            changed |= ImGui::Checkbox("Hide the game's sun flare behind things", &preferences.hideGameSunFlare);
            ImGui::SetItemTooltip("The game draws a flare, a glare and a whiteout of its own for the map's sun, and in the "
                                  "editor's cameras its own check of what hides the sun didn't (the flare showed through "
                                  "walls and props). With this on the editor looks at the depth buffer (and the map's "
                                  "walls) round the sun and fades them out while it's behind something. Off, they're "
                                  "the game's own. Not the Lens flare of the Camera tab, which has its own Hide behind "
                                  "things");
        }
        changed |= ImGui::Checkbox("Logo animation at start", &preferences.showIntroLogo);
        ImGui::SetItemTooltip("The logo plays once as the game starts (a click or a key skips it)");
        if (ReleaseRepository(Mod::GetGameInterface()->GetGame()))
        {
            constexpr std::array MODES = {"Ask me", "Check without asking", "Never"};
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
            changed |= ImGui::Combo("Check for updates at start", &preferences.updateCheck, MODES.data(),
                                    static_cast<int>(MODES.size()));
            ImGui::SetItemTooltip("As the game starts, the editor can look on GitHub for a newer release: one request to "
                                  "github.com, with nothing downloaded or installed (a newer version is only told of, "
                                  "with a link to its page). Ask me: it asks first, and nothing is sent unless you say "
                                  "yes. Check without asking: it looks at every start. Never: it doesn't");
            ImGui::BeginDisabled(UpdateCheck::IsLooking());
            if (ImGui::Button("Check for updates now"))
                UpdateCheck::CheckNow();
            ImGui::EndDisabled();
            if (const auto status = UpdateCheck::GetStatus(); !status.empty())
            {
                ImGui::SameLine();
                ImGui::TextDisabled("%s", status.c_str());
            }
        }
        if (Mod::GetGameInterface()->GetGame() == Types::Game::T6)
        {
            changed |= ImGui::Checkbox("Best model detail in demos", &preferences.bestModelDetail);
            ImGui::SetItemTooltip("Guns, characters and the map's models are drawn at their most detailed however far they "
                              "are. Off, the game simplifies them with distance, and some guns turn to boxes");
            changed |= ImGui::Checkbox("More multiplayer characters", &preferences.extraCharacters);
            ImGui::SetItemTooltip("The other factions' characters (PLA, PMC, SEALs, FBI, ISA and Cordis, with their snow, "
                                  "wet and sand looks) join the character browser, up to 68 beside the map's "
                                  "own. They are built a few seconds into a film from T6iris-mp-characters.bin, in "
                                  "Plugins\\T6iris\\packs. Switched off, none are built; the ones already built stay until "
                                  "the game closes");
            changed |= ImGui::Checkbox("Campaign characters", &preferences.campaignCharacters);
            ImGui::SetItemTooltip("The campaign's named people (Woods, Hudson, Menendez, Harper, Salazar, Briggs, Savimbi "
                                  "and others, 26 outfits) join the character browser's Campaign section, each named for "
                                  "its mission. They are built a little after the multiplayer ones from "
                                  "T6iris-campaign-models.bin, in Plugins\\T6iris\\packs. Switched off, none are built; "
                                  "the ones already built stay until the game closes");
            changed |= ImGui::Checkbox("Zombie characters", &preferences.zombieCharacters);
            ImGui::SetItemTooltip("The zombies maps' zombies join the character browser under Zombies "
                                  "(Tranzit, Nuketown, Die Rise, Mob of the Dead, Buried and Origins): the regular "
                                  "zombies with their heads and hats and glowing eyes, 50 models. They are built a "
                                  "little after the campaign's from T6iris-zombie-models.bin, in Plugins\\T6iris\\packs. "
                                  "Switched off, none are built; the ones already built stay until the game closes");
            changed |= ImGui::Checkbox("Moving faces", &preferences.movingFaces);
            ImGui::SetItemTooltip("Actors' faces move with the game's face animations, as its players' faces do: "
                                  "idling, alert while they aim or shoot, wincing when hit, dying (the Actors tab's Look "
                                  "page, Face: Auto, and the Face row under an actor's clips). Off, faces stay still but "
                                  "for the eyes and the lids' blink");
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
            ImGui::DragFloat("Camera near clip", &preferences.nearClip, 0.02f, 0.1f, 4.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            changed |= ImGui::IsItemDeactivatedAfterEdit();
            ImGui::SetItemTooltip("How close the camera can get to something before cutting into it. Lower for close-ups "
                                  "of a face; the game's own is 4. Right-click for 1");
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
            {
                preferences.nearClip = 1.0f;
                changed = true;
            }
        }
        changed |= ImGui::Checkbox("Keep each demo's scene and campath inside its file", &preferences.sceneInFilm);
        ImGui::SetItemTooltip("Anyone with T6Iris who plays a demo you share sees its actors, animations, campath, keys "
                              "and effects. The demo still plays as before for everyone; its original is kept in "
                              "iris\\film-backups");
        changed |= ImGui::Checkbox("Developer tools", &preferences.developerTools);
        ImGui::SetItemTooltip("The ImGui demo and the debug panel, in the Help menu");
    }

    void Preferences::Render()
    {
        if (!visible)
            return;

        changed = false;
        if (ImGui::Begin("Preferences", &visible, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse))
        {
            DrawMiscSection();
        }
        ImGui::End();

        // once an edit is done (a drag let go, a box ticked), rather than every second while the window is open
        if (changed)
            Configuration::Get().Write(true);
    }

    void Preferences::Release()
    {
    }
}  // namespace IWXMVM::UI