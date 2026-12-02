#include "StdInclude.hpp"
#include "Rendering.hpp"

#include "Mod.hpp"
#include "D3D9.hpp"

namespace IWXMVM::Components::Rendering
{
    std::atomic<Types::RenderingFlags> renderingFlags;

    void SetGreenscreenColor(uint32_t color)
    {
        // (a game without them, T6 without r_clear, has no green screen: ending a capture threw there)
        auto r_clearcolor = Mod::GetGameInterface()->GetDvar("r_clearcolor");
        auto r_clear = Mod::GetGameInterface()->GetDvar("r_clear");
        if (!r_clearcolor || !r_clear)
            return;
        r_clearcolor->value->uint32 = color;
        r_clear->value->int32 = 3; // 3 = "steady" - clear every frame with the specified color
    }

    void SetDrawGun(bool drawGun)
    {
		if (auto cg_drawgun = Mod::GetGameInterface()->GetDvar("cg_drawgun"))
		    cg_drawgun->value->int32 = drawGun;
        else
        {
            static bool told = false;
            if (!std::exchange(told, true))
                LOG_WARN("No cg_drawgun dvar: the first person gun can't be shown or hidden for a pass");
        }
	}

    Types::RenderingFlags GetRenderingFlags()
    {
        return renderingFlags;
    }

    void SetRenderingFlags(Types::RenderingFlags flags)
    {
        renderingFlags = flags;
    }

    // (gun: the first person gun, where the pass says itself whether it is drawn. Set once: the game reads the dvar
    // from another thread, and a gun turned off and on again each frame was there in some frames and not others)
    void SetVisibleElements(VisibleElements elements, std::optional<bool> gun)
    {
        if (elements == VisibleElements::Everything)
        {
            // (not ResetVisibleElements: a Wireframe pass shows everything, and its frames are being drawn)
            SetRenderingFlags(Types::RenderingFlags_DrawEverything);
            SetDrawGun(1);
            SetGreenscreenColor(0xFF000000);
			return;
		}

        // the players are drawn on black and get their green from the depth after the game's post-processing (see
        // GraphicsManager::DrawShaderForPassIndex), which blends a green background into them and shades it unevenly
        SetGreenscreenColor(elements == VisibleElements::OnlyPlayers && D3D9::GetDepthTexture() ? 0xFF000000
                                                                                                 : 0xFF00FF00);

        if (elements == VisibleElements::WorldAndPlayers)
        {
			SetRenderingFlags(Types::RenderingFlags_DrawEverything);
            SetDrawGun(0);
		} 
        else if (elements == VisibleElements::OnlyGun)
        {
            SetRenderingFlags(Types::RenderingFlags_DrawEverything);
            SetDrawGun(1);

            // The visuals for this will be drawn via a shader, 
            // see Graphics/Graphics.cpp
        }
        else if (elements == VisibleElements::OnlyWorld)
        {
			SetRenderingFlags(Types::RenderingFlags_DrawWorld);
            SetDrawGun(0);
		}
        else if (elements == VisibleElements::OnlyPlayers)
        {
            SetRenderingFlags(Types::RenderingFlags_DrawPlayers);
            SetDrawGun(gun.value_or(false));
        }
        else
        {
			LOG_WARN("Unknown pass elements: {0}", magic_enum::enum_name(elements));
		}
    }

    std::atomic<std::uint32_t> greenScreenKeeps = GreenScreen_Players | GreenScreen_Actors | GreenScreen_Guns;

    std::atomic<std::uint32_t> keyColor = 0x00FF00;  // (0xRRGGBB)

    // a Wireframe pass's frames: the game draws its triangles as their edges
    std::atomic<bool> wireframe = false;

    bool IsWireframe()
    {
        return wireframe.load(std::memory_order_relaxed);
    }

    // (0xRRGGBB each) the lines' colour and what is behind them, and whether the lines are in the surfaces' colours
    std::atomic<std::uint32_t> wireColor = 0xFFFFFF, wireBackground = 0x000000;
    std::atomic<bool> wireShaded = false;

    glm::vec3 Unpacked(std::uint32_t packed)
    {
        return {((packed >> 16) & 0xFF) / 255.0f, ((packed >> 8) & 0xFF) / 255.0f, (packed & 0xFF) / 255.0f};
    }

    std::uint32_t Packed(glm::vec3 color)
    {
        const auto byte = [](float value) {
            return static_cast<std::uint32_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
        };
        return (byte(color.r) << 16) | (byte(color.g) << 8) | byte(color.b);
    }

    std::optional<WireColors> GetWireColors()
    {
        if (!wireframe || wireShaded)
            return std::nullopt;
        return WireColors{Unpacked(wireColor), Unpacked(wireBackground)};
    }

    void SetWireframe(bool wanted, bool shaded = false)
    {
        const bool was = wireframe.exchange(wanted);
        const bool wasShaded = wireShaded.exchange(wanted && shaded);
        if (was != wanted || wasShaded != (wanted && shaded))
            Mod::GetGameInterface()->SetWireframe(wanted, wanted && shaded);
    }

    // What a pass draws: a Wireframe that shows only some of the scene is drawn as a Green screen keeps some (the
    // rest left out), its lines on black
    PassData EffectivePass(const PassData& pass)
    {
        if (pass.type != PassType::Wireframe || pass.WireShowsAll())
            return pass;
        auto drawn = pass;
        drawn.elements = VisibleElements::OnlyPlayers;
        drawn.keepWorld = pass.wireWorld;
        drawn.keepPlayers = pass.wirePlayers;
        drawn.keepActors = pass.wireActors;
        drawn.keepProps = pass.wireProps;
        drawn.keepGuns = pass.wireGuns;
        return drawn;
    }

    void SetVisiblePass(const PassData& given)
    {
        const auto pass = EffectivePass(given);
        static std::optional<VisibleElements> last;
        if (last != pass.elements)
        {
            last = pass.elements;
            LOG_INFO("A pass's elements: {} (keeps players {}, actors {}, props {})",
                     magic_enum::enum_name(pass.elements), pass.keepPlayers, pass.keepActors, pass.keepProps);
        }
        // (a Green screen's first person gun: there with the guns, gone without)
        SetVisibleElements(pass.elements, pass.keepGuns);
        // (a Wireframe's lines are on black whatever it leaves out: not the Green screen's green)
        if (pass.type == PassType::Wireframe)
            SetGreenscreenColor(0xFF000000);
        // (after it: showing everything resets, the wires too)
        wireColor = Packed(pass.wireColor);
        wireBackground = Packed(pass.wireBackground);
        SetWireframe(pass.type == PassType::Wireframe);
        greenScreenKeeps = (pass.keepPlayers ? GreenScreen_Players : 0u) | (pass.keepActors ? GreenScreen_Actors : 0u) |
                           (pass.keepProps ? GreenScreen_Props : 0u) | (pass.keepGuns ? GreenScreen_Guns : 0u) |
                           (pass.keepWorld ? GreenScreen_World : 0u) | (pass.keepEffects ? GreenScreen_Effects : 0u);
        {
            const auto byte = [](float value) {
                return static_cast<std::uint32_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
            };
            keyColor = (byte(pass.keyColor.r) << 16) | (byte(pass.keyColor.g) << 8) | byte(pass.keyColor.b);
        }
    }

    glm::vec3 GetKeyColor()
    {
        const auto packed = keyColor.load();
        return {((packed >> 16) & 0xFF) / 255.0f, ((packed >> 8) & 0xFF) / 255.0f, (packed & 0xFF) / 255.0f};
    }

    std::uint32_t GetGreenScreenKeeps()
    {
        return greenScreenKeeps;
    }

    void SetVisibleElementsOfScene(const PassData& given)
    {
        const auto pass = EffectivePass(given);
        const auto elements = pass.elements;
        // (a Green screen's: there with the guns it keeps)
        SetDrawGun(elements == VisibleElements::Everything || elements == VisibleElements::OnlyGun ||
                   (elements == VisibleElements::OnlyPlayers && pass.keepGuns));
    }

    void ResetVisibleElements()
    {
        SetWireframe(false);
        SetRenderingFlags(Types::RenderingFlags_DrawEverything);
        SetDrawGun(1);
        SetGreenscreenColor(0xFF000000);
    }

    void Initialize()
    {
        renderingFlags = Types::RenderingFlags_DrawEverything;
    }
}  // namespace IWXMVM::Components::Rendering