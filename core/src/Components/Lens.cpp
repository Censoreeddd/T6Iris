#include "StdInclude.hpp"
#include "Lens.hpp"
#include "Tracking.hpp"

namespace IWXMVM::Components::Lens
{
    namespace
    {
        std::mutex mutex;
        Settings current;

        constexpr std::array<Preset, 9> PRESETS = {{
            {"Fisheye", Projection::Fisheye, 8.0f, 0.0f, 0.35f},
            {"14 mm", Projection::Rectilinear, 14.0f, 0.25f, 0.25f},
            {"18 mm", Projection::Rectilinear, 18.0f, 0.15f, 0.2f},
            {"24 mm", Projection::Rectilinear, 24.0f, 0.08f, 0.15f},
            {"35 mm", Projection::Rectilinear, 35.0f, 0.03f, 0.1f},
            {"50 mm", Projection::Rectilinear, 50.0f, 0.0f, 0.05f},
            {"75 mm", Projection::Rectilinear, 75.0f, -0.03f, 0.05f},
            {"85 mm", Projection::Rectilinear, 85.0f, -0.04f, 0.05f},
            {"135 mm", Projection::Rectilinear, 135.0f, -0.06f, 0.03f},
        }};

        // the picture's shape (its height / its width) as the game draws it, the common 16:9 before there is a view
        float CurrentAspect()
        {
            const auto view = Tracking::GetView();
            return view && view->tanHalfFovX > 0.0f ? view->tanHalfFovY / view->tanHalfFovX : 9.0f / 16.0f;
        }

        // the widest picture the game is asked to draw
        float WidestRenderTan()
        {
            return std::tan(Fit::MAX_RENDER_HALF);
        }
    }  // namespace

    Settings GetSettings()
    {
        std::lock_guard lock(mutex);
        return current;
    }

    void SetSettings(const Settings& settings)
    {
        std::lock_guard lock(mutex);
        current = settings;
    }

    std::span<const Preset> GetPresets()
    {
        return PRESETS;
    }

    Settings ApplyPreset(Settings settings, std::size_t preset)
    {
        const auto& p = PRESETS[std::min(preset, PRESETS.size() - 1)];
        settings.projection = p.projection;
        if (p.projection == Projection::Rectilinear)
            settings.focalLength = p.focalLength;
        settings.distortion = p.distortion;
        settings.chromatic = p.chromatic;
        return settings;
    }

    float FovOf(float focalLength)
    {
        return glm::degrees(2.0f * std::atan(18.0f / std::max(focalLength, 1.0f)));
    }

    float EquivalentFocalLength(const Settings& settings)
    {
        if (settings.projection == Projection::Rectilinear)
            return settings.focalLength;
        // an equisolid fisheye's: r = 2 f sin(theta / 2), half the frame (18 mm) at half its view (what of it the
        // game's picture holds)
        const float fov = Fit::ShownFov(settings.fisheyeFov, CurrentAspect(), settings.circular, WidestRenderTan());
        return 18.0f / (2.0f * std::sin(glm::radians(fov) / 4.0f));
    }

    float FisheyeFillLimit(bool circular)
    {
        return Fit::FillLimit(CurrentAspect(), circular, WidestRenderTan());
    }

    std::optional<float> FisheyeAngle(float fov, bool circular, glm::vec2 point, float aspect)
    {
        const float unit = circular ? aspect : 1.0f;
        const float half = glm::radians(std::clamp(fov, Fit::MIN_SHOWN, Fit::MAX_FOV)) * 0.5f;
        const float s = glm::length(point) / unit * std::sin(half * 0.5f);
        if (circular && glm::length(point) > unit)
            return std::nullopt;
        if (s >= 1.0f)
            return std::nullopt;
        return 2.0f * std::asin(s);
    }

    std::optional<float> RenderTanHalfX(float aspect)
    {
        const auto settings = GetSettings();
        if (!settings.enabled)
            return std::nullopt;
        if (settings.projection == Projection::Rectilinear)
        {
            if (!settings.setsFov)
                return std::nullopt;
            return 18.0f / std::max(settings.focalLength, 1.0f);
        }
        // the fisheye: wide enough for every point of the picture it shows (its field of view held to what the widest
        // picture the game is asked for can fill: not wider, or the edges would show nothing)
        const float shown = Fit::ShownFov(settings.fisheyeFov, aspect, settings.circular, WidestRenderTan());
        return std::clamp(Fit::NeededTan(shown, aspect, settings.circular) * Fit::FILL_MARGIN, 0.01f,
                          WidestRenderTan());
    }

    glm::vec2 PictureToRender(glm::vec2 uv)
    {
        const auto settings = GetSettings();
        const bool fisheye = settings.projection == Projection::Fisheye;
        if (!settings.enabled || (!fisheye && std::abs(settings.distortion) < 0.001f))
            return uv;
        const auto view = Tracking::GetView();
        const float aspect = view && view->tanHalfFovX > 0.0f ? view->tanHalfFovY / view->tanHalfFovX : 9.0f / 16.0f;
        const glm::vec2 p((uv.x * 2.0f - 1.0f), (uv.y * 2.0f - 1.0f) * aspect);
        glm::vec2 q;
        if (!fisheye)
        {
            const float bend = std::clamp(settings.distortion, -1.0f, 1.0f) * 0.25f;
            const float a2 = aspect * aspect;
            const float fit = std::max({1.0f + bend, 1.0f + bend * a2, 1.0f + bend * (1.0f + a2), 0.05f});
            q = p * (1.0f + bend * glm::dot(p, p)) / fit;
        }
        else
        {
            if (!view)
                return uv;
            // (the field of view the picture the game drew holds, as the lens's shader has it)
            const float renderTan = std::max(view->tanHalfFovX, 0.01f);
            const float shown = Fit::ShownFov(settings.fisheyeFov, aspect, settings.circular, renderTan);
            const auto angle = FisheyeAngle(shown, settings.circular, p, aspect);
            const float r = glm::length(p);
            if (!angle || r <= 0.0f)
                return uv;
            q = p / r * std::tan(std::min(*angle, Fit::LARGEST_ANGLE)) / renderTan;
        }
        return {0.5f + 0.5f * q.x, 0.5f + 0.5f * q.y / aspect};
    }
}  // namespace IWXMVM::Components::Lens
