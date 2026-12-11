#include "StdInclude.hpp"
#include "LookWidgets.hpp"

#include "UI/Theme.hpp"

#include <unordered_map>

namespace IWXMVM::UI::LookWidgets
{
    namespace
    {
        using Palettes::Color;
        using Palettes::Mix;

        // what a widget is drawn with: the look's palette and how it marks its tabs, which the strip and the cards
        // follow (Studio's bars, Cockpit's round buttons, Motion's lines, Glass's pills)
        struct Skin
        {
            Palettes::Palette palette;
            Styles::Tabs tabs;
            bool glass;
        };

        Skin GetSkin()
        {
            const auto* look = Theme::CurrentLook();
            return {Theme::Current(), look ? look->tabs : Styles::Tabs::Bar, Theme::IsGlass()};
        }

        ImU32 U32(Color color, float alpha = 1.0f)
        {
            return Theme::U32(color, alpha);
        }

        // how the editor moves: the style of animation in use (UI/Motions.hpp)
        const Motions::Motion& Moving()
        {
            return Theme::CurrentMotion();
        }

        // a value eased toward a target at a speed times the style's rate (at once when it is Off)
        float Approach(float value, float target, float speed)
        {
            return Motions::Approach(value, target, speed * Moving().rate, ImGui::GetIO().DeltaTime);
        }

        // a button's motion: how much the mouse is over it and how much it is pressed, 0 to 1 (and how far a section is
        // open, which turns its triangle). Each is held to 0 to 1 for the colours that use it, with the value as it was
        // eased beside it (a springy style takes it past 0 or 1 for a moment, which sizes and turns follow) and the
        // speed it is going at.
        struct Motion
        {
            float hover = 0.0f;
            float press = 0.0f;
            float open = 0.0f;
            float hoverRaw = 0.0f;
            float pressRaw = 0.0f;
            float openRaw = 0.0f;
            float hoverSpeed = 0.0f;
            float pressSpeed = 0.0f;
            float openSpeed = 0.0f;
        };

        // one of them eased: on a spring in a springy style, else as Approach does it
        void Ease(float& share, float& raw, float& speed, float target, float rate)
        {
            Motions::Ease(Moving(), raw, speed, target, rate, ImGui::GetIO().DeltaTime);
            share = std::clamp(raw, 0.0f, 1.0f);
        }

        Motion& GetMotion(std::uint32_t id)
        {
            static std::unordered_map<std::uint32_t, Motion> motions;
            return motions[id];
        }

        bool Inside(ImVec2 point, ImVec2 min, ImVec2 max)
        {
            return point.x >= min.x && point.y >= min.y && point.x < max.x && point.y < max.y;
        }

        // a color with its alpha scaled
        ImU32 Fade(ImU32 color, float alpha)
        {
            const auto faded = std::clamp(static_cast<float>((color >> IM_COL32_A_SHIFT) & 0xFF) * alpha, 0.0f, 255.0f);
            return (color & ~IM_COL32_A_MASK) | (static_cast<ImU32>(faded + 0.5f) << IM_COL32_A_SHIFT);
        }

        // a color part of the way to another
        ImU32 Blend(ImU32 from, ImU32 to, float amount)
        {
            const auto a = ImGui::ColorConvertU32ToFloat4(from), b = ImGui::ColorConvertU32ToFloat4(to);
            return ImGui::ColorConvertFloat4ToU32(ImVec4(a.x + (b.x - a.x) * amount, a.y + (b.y - a.y) * amount,
                                                         a.z + (b.z - a.z) * amount, a.w + (b.w - a.w) * amount));
        }

        // a soft shadow under a panel: rounded rects spreading out, fainter the further
        void DrawShadow(ImDrawList* draw, ImVec2 min, ImVec2 max, float rounding, float fontSize, bool glass)
        {
            // (fainter under a light look's cards, where a dark shadow stands out)
            const auto bg = Theme::Current().bg;
            const bool light = bg.R() * 0.299f + bg.G() * 0.587f + bg.B() * 0.114f > 140.0f;
            for (int i = 3; i >= 1; --i)
            {
                const auto spread = fontSize * 0.12f * static_cast<float>(i);
                draw->AddRectFilled(ImVec2(min.x - spread, min.y - spread * 0.5f),
                                    ImVec2(max.x + spread, max.y + spread * 1.5f),
                                    Theme::U32({0x000000}, glass ? 0.07f : light ? 0.045f : 0.10f), rounding + spread);
            }
        }

        // The pane everything here sits on, as the look draws a panel over the picture: rounded as its buttons are, a
        // fine outline in the flat looks, frosted (its edge lit, brighter along the top) in glass
        void DrawPane(ImDrawList* draw, ImVec2 min, ImVec2 max, float rounding, const Skin& skin, float alpha)
        {
            const auto& p = skin.palette;
            const auto fontSize = ImGui::GetFontSize();
            DrawShadow(draw, min, max, rounding, fontSize, skin.glass);
            if (skin.glass)
            {
                draw->AddRectFilled(min, max, U32(Mix(p.bg, {0x000000}, 0.25f), 0.62f * alpha), rounding);
                draw->AddRectFilledMultiColor(min, ImVec2(max.x, min.y + (max.y - min.y) * 0.5f),
                                              Theme::U32({0xFFFFFF}, 0.07f * alpha), Theme::U32({0xFFFFFF}, 0.07f * alpha),
                                              Theme::U32({0xFFFFFF}, 0.0f), Theme::U32({0xFFFFFF}, 0.0f));
                draw->AddRect(min, max, Theme::U32({0xFFFFFF}, 0.14f * alpha), rounding);
                return;
            }
            draw->AddRectFilled(min, max, U32(Mix(p.bg, p.surface, 0.5f), 0.90f * alpha), rounding);
            draw->AddRect(min, max, U32(skin.tabs == Styles::Tabs::Line ? Mix(p.border, p.bg, 0.25f)
                                                                         : Mix(p.surface, p.text, 0.10f),
                                        alpha),
                          rounding);
        }
    }  // namespace

    // an icon of the strip's font centred in a box, scaled; "+" is drawn as two bars (Font Awesome 6 has its plus
    // at the ASCII one's place, which the strip's icon font, of the icons' range alone, doesn't have)
    void DrawIcon(ImDrawList* draw, ImFont* font, ImVec2 min, ImVec2 max, const char* icon, ImU32 color,
                  float scale)
    {
        if (icon[0] == '+' && icon[1] == '\0')
        {
            const auto fontSize = ImGui::GetFontSize();
            const auto arm = std::floor(fontSize * 0.5f * scale), thickness = std::max(2.0f, std::floor(fontSize * 0.15f));
            const auto cx = std::floor((min.x + max.x) * 0.5f), cy = std::floor((min.y + max.y) * 0.5f);
            const auto half = std::floor(thickness * 0.5f);
            draw->AddRectFilled(ImVec2(cx - arm, cy - half), ImVec2(cx + arm + 1.0f, cy - half + thickness), color);
            draw->AddRectFilled(ImVec2(cx - half, cy - arm), ImVec2(cx - half + thickness, cy + arm + 1.0f), color);
            return;
        }
        if (!font)
            font = ImGui::GetFont();
        const auto size = font->FontSize * scale;
        const auto text = font->CalcTextSizeA(size, FLT_MAX, 0.0f, icon);
        draw->AddText(font, size,
                      ImVec2(std::floor((min.x + max.x - text.x) * 0.5f), std::floor((min.y + max.y - text.y) * 0.5f)),
                      color, icon);
    }

    void DrawCard(ImDrawList* draw, ImVec2 min, ImVec2 max)
    {
        DrawPane(draw, min, max, GetCardRounding(), GetSkin(), 1.0f);
    }

    float GetCardRounding()
    {
        const auto skin = GetSkin();
        const auto fontSize = ImGui::GetFontSize();
        return skin.tabs == Styles::Tabs::Round || skin.tabs == Styles::Tabs::Pill
                   ? std::floor(fontSize * 1.1f)
                   : std::floor(fontSize * (skin.tabs == Styles::Tabs::Line ? 0.25f : 0.6f));
    }

    void DrawDivider(ImDrawList* draw, ImVec2 from, ImVec2 to)
    {
        const auto skin = GetSkin();
        const auto& p = skin.palette;
        draw->AddLine(from, to, skin.glass ? Theme::U32({0xFFFFFF}, 0.16f) : U32(Mix(p.surface, p.text, 0.16f)));
    }

    RowColors DrawRow(ImDrawList* draw, std::uint32_t id, ImVec2 min, ImVec2 max, bool hovered, bool pressed,
                      bool selected, float strength)
    {
        const auto skin = GetSkin();
        const auto& p = skin.palette;
        const auto fontSize = ImGui::GetFontSize();
        const auto height = max.y - min.y;
        auto& motion = GetMotion(id);
        Ease(motion.hover, motion.hoverRaw, motion.hoverSpeed, hovered ? 1.0f : 0.0f, 20.0f);
        Ease(motion.press, motion.pressRaw, motion.pressSpeed, hovered && pressed ? 1.0f : 0.0f, 30.0f);

        RowColors colors{U32(p.text), U32(p.muted), U32(Mix(p.muted, p.text, motion.hover))};
        float rounding = std::floor(fontSize * 0.35f);
        const auto edgeBar = [&] {
            // the line at the row's edge, as the strip's selected button has
            const auto barWidth = std::max(std::floor(fontSize * 0.18f), 2.0f);
            const auto inset = std::floor(height * 0.2f);
            draw->AddRectFilled(ImVec2(min.x + 1.0f, min.y + inset), ImVec2(min.x + 1.0f + barWidth, max.y - inset),
                                U32(p.accent));
        };
        switch (skin.tabs)
        {
            case Styles::Tabs::Round:
                // a pill: the accent when selected, its contents on it; else the surface lifting under the mouse
                rounding = height * 0.5f;
                if (selected)
                {
                    draw->AddRectFilled(min, max, U32(p.accent), rounding);
                    colors = {U32(p.onAccent), U32(Mix(p.onAccent, p.accent, 0.25f)), U32(p.onAccent)};
                }
                else if (motion.hover > 0.01f)
                    draw->AddRectFilled(min, max, U32(p.raised, motion.hover), rounding);
                break;
            case Styles::Tabs::Pill:
                // frosted: tinted by the accent with its edge lit when selected, else lit a little under the mouse
                rounding = height * 0.5f;
                if (selected)
                {
                    draw->AddRectFilled(min, max, U32(p.accent, 0.30f), rounding);
                    draw->AddRect(min, max, U32(p.accent, 0.55f), rounding);
                    colors.icon = U32(Mix(p.accent, p.text, 0.2f));
                }
                else if (motion.hover > 0.01f)
                    draw->AddRectFilled(min, max, Theme::U32({0xFFFFFF}, 0.10f * motion.hover), rounding);
                break;
            case Styles::Tabs::Line:
                // a washed row with the line at its edge and its icon in the accent
                rounding = std::floor(fontSize * 0.25f);
                if (selected)
                {
                    draw->AddRectFilled(min, max, U32(p.accent, 0.12f), rounding);
                    edgeBar();
                    colors.icon = U32(p.accent);
                }
                else if (motion.hover > 0.01f)
                    draw->AddRectFilled(min, max, U32(p.raised, motion.hover), rounding);
                break;
            case Styles::Tabs::Bar:
            default:
                // raised, with the bar at its edge and its icon in the accent
                if (selected)
                {
                    draw->AddRectFilled(min, max, U32(p.raised), rounding);
                    edgeBar();
                    colors.icon = U32(p.accent);
                }
                else if (motion.hover > 0.01f)
                    draw->AddRectFilled(min, max, U32(p.raised, motion.hover * 0.7f), rounding);
                break;
        }
        if (motion.press > 0.01f)
            draw->AddRectFilled(min, max, Theme::U32({0x000000}, 0.12f * motion.press), rounding);

        colors.text = Fade(colors.text, strength);
        colors.muted = Fade(colors.muted, strength);
        colors.icon = Fade(colors.icon, strength);
        return colors;
    }

    void DrawIconButton(ImDrawList* draw, ImFont* icons, std::uint32_t id, ImVec2 min, ImVec2 max, const char* icon,
                        bool hovered, bool pressed, ImU32 rest, ImU32 lit)
    {
        const auto skin = GetSkin();
        const auto& p = skin.palette;
        auto& motion = GetMotion(id);
        Ease(motion.hover, motion.hoverRaw, motion.hoverSpeed, hovered ? 1.0f : 0.0f, 20.0f);
        Ease(motion.press, motion.pressRaw, motion.pressSpeed, hovered && pressed ? 1.0f : 0.0f, 30.0f);
        if (motion.hover > 0.01f)
        {
            if (skin.tabs == Styles::Tabs::Round || skin.tabs == Styles::Tabs::Pill)
                draw->AddCircleFilled(ImVec2((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f),
                                      std::min(max.x - min.x, max.y - min.y) * 0.5f,
                                      skin.glass ? Theme::U32({0xFFFFFF}, 0.14f * motion.hover)
                                                 : U32(p.raised, motion.hover),
                                      24);
            else
                draw->AddRectFilled(min, max, U32(p.raised, motion.hover), std::floor(ImGui::GetFontSize() * 0.25f));
        }
        const auto pop = Moving().pop;
        DrawIcon(draw, icons, min, max, icon, Blend(rest, lit, motion.hover),
                 0.78f * (1.0f - motion.pressRaw * (0.12f + pop) + motion.hoverRaw * (0.04f + pop * 0.8f)));
    }

    StripResult DrawStrip(ImDrawList* draw, ImFont* icons, ImVec2 origin, std::span<const StripButton> buttons,
                          const Pointer& pointer)
    {
        const auto skin = GetSkin();
        const auto& p = skin.palette;
        const auto fontSize = ImGui::GetFontSize();
        const auto side = std::floor(fontSize * 2.1f);
        const auto gap = std::floor(fontSize * 0.2f);
        const bool round = skin.tabs == Styles::Tabs::Round;
        // (a panel round the buttons, but for round ones, which float apart)
        const auto pad = round ? 0.0f : std::floor(fontSize * 0.35f);
        const auto spread = round ? std::floor(fontSize * 0.45f) : gap;

        StripResult result;
        result.min = origin;
        result.buttonMin.reserve(buttons.size());
        result.buttonMax.reserve(buttons.size());
        // (a button that ends a group leaves room before the next, and the line that tells them apart sits in it)
        const auto groupGap = std::floor(fontSize * 0.5f);
        std::vector<float> separators;
        auto y = origin.y + pad;
        for (const auto& button : buttons)
        {
            const ImVec2 min(origin.x + pad, y);
            result.buttonMin.push_back(min);
            result.buttonMax.push_back(ImVec2(min.x + side, min.y + side));
            y += side + spread;
            if (button.separatorAfter)
            {
                separators.push_back(y - spread + (spread + groupGap) * 0.5f);
                y += groupGap;
            }
        }
        const auto bottom = buttons.empty() ? origin.y : y - spread + pad;
        result.max = ImVec2(origin.x + pad * 2.0f + side, bottom);

        // the panel behind them
        const float rounding = skin.tabs == Styles::Tabs::Pill   ? (result.max.x - result.min.x) * 0.5f
                               : skin.tabs == Styles::Tabs::Line ? std::floor(fontSize * 0.25f)
                                                                 : std::floor(fontSize * 0.6f);
        if (!round && !buttons.empty())
        {
            DrawPane(draw, result.min, result.max, rounding, skin, 1.0f);
            for (const auto at : separators)
                draw->AddLine(ImVec2(std::floor(result.min.x + pad + side * 0.25f), std::floor(at)),
                              ImVec2(std::floor(result.min.x + pad + side * 0.75f), std::floor(at)),
                              skin.glass ? Theme::U32({0xFFFFFF}, 0.16f) : U32(Mix(p.surface, p.text, 0.16f)));
        }

        for (std::size_t i = 0; i < buttons.size(); ++i)
        {
            const auto& button = buttons[i];
            const auto min = result.buttonMin[i], max = result.buttonMax[i];
            const bool over = pointer.hovering && Inside(pointer.position, min, max);
            if (over)
                result.hovered = static_cast<int>(i);
            if (over && button.enabled && pointer.clicked)
                result.clicked = static_cast<int>(i);
            if (over && button.enabled && pointer.rightClicked)
                result.rightClicked = static_cast<int>(i);
            auto& motion = GetMotion(button.id);
            Ease(motion.hover, motion.hoverRaw, motion.hoverSpeed, over && button.enabled ? 1.0f : 0.0f, 20.0f);
            Ease(motion.press, motion.pressRaw, motion.pressSpeed, over && button.enabled && pointer.down ? 1.0f : 0.0f, 30.0f);
            const float alpha = button.enabled ? 1.0f : 0.4f;
            const bool lit = button.selected || button.primary;
            const auto centre = ImVec2((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f);
            // (a lit button's icon on its accent, but in the looks of lines, which light the icon itself)
            Color iconColor = lit && skin.tabs != Styles::Tabs::Line ? p.onAccent : Mix(p.muted, p.text, motion.hover);
            // (a style that pops swells the icon and the shape behind it under the mouse, and shrinks them pressed; a
            // springy one takes them past, and back)
            const auto pop = Moving().pop;
            const auto scale = 1.12f * (1.0f - motion.pressRaw * (0.12f + pop) + motion.hoverRaw * (0.04f + pop * 0.8f));
            const auto swell = 1.0f + (motion.hoverRaw - motion.pressRaw) * pop * 0.5f;
            const auto grow = (swell - 1.0f) * side * 0.5f;
            const ImVec2 shapeMin(min.x - grow, min.y - grow), shapeMax(max.x + grow, max.y + grow);

            switch (skin.tabs)
            {
                case Styles::Tabs::Round:
                {
                    // a circle of its own: lit in the accent, else the surface lifting under the mouse
                    const auto radius = side * 0.5f;
                    DrawShadow(draw, min, max, radius, fontSize, false);
                    const auto fill = lit ? p.accent : Mix(Mix(p.bg, p.surface, 0.5f), p.raised, motion.hover);
                    draw->AddCircleFilled(centre, radius * swell, U32(fill, alpha * 0.94f), 32);
                    if (!lit)
                        draw->AddCircle(centre, radius * swell - 0.5f, U32(Mix(p.surface, p.text, 0.10f), alpha), 32);
                    break;
                }
                case Styles::Tabs::Pill:
                {
                    const auto radius = side * 0.5f;
                    if (lit)
                    {
                        Theme::DrawGlow(draw, centre, side * 1.1f, p.accent, 0.40f * alpha);
                        draw->AddCircleFilled(centre, radius * swell, U32(p.accent, alpha), 32);
                    }
                    else if (motion.hover > 0.01f)
                        draw->AddCircleFilled(centre, radius * swell, Theme::U32({0xFFFFFF}, 0.12f * motion.hover * alpha),
                                              32);
                    break;
                }
                case Styles::Tabs::Line:
                {
                    const auto rounding = std::floor(fontSize * 0.25f);
                    if (button.primary)
                        draw->AddRectFilled(shapeMin, shapeMax, U32(p.accent, alpha), rounding);
                    else if (motion.hover > 0.01f)
                        draw->AddRectFilled(shapeMin, shapeMax, U32(p.raised, motion.hover * alpha), rounding);
                    if (button.selected && !button.primary)
                    {
                        // the bar at the panel's edge, and the icon in the accent
                        const auto barWidth = std::max(std::floor(fontSize * 0.18f), 2.0f);
                        const auto inset = std::floor(side * 0.15f);
                        draw->AddRectFilled(ImVec2(result.min.x + 1.0f, min.y + inset),
                                            ImVec2(result.min.x + 1.0f + barWidth, max.y - inset), U32(p.accent, alpha));
                        iconColor = p.accent;
                    }
                    else if (button.primary)
                        iconColor = p.onAccent;
                    break;
                }
                case Styles::Tabs::Bar:
                default:
                {
                    const auto rounding = std::floor(fontSize * 0.35f);
                    if (button.primary)
                        draw->AddRectFilled(shapeMin, shapeMax, U32(p.accent, alpha), rounding);
                    else if (button.selected)
                    {
                        draw->AddRectFilled(min, max, U32(p.raised, alpha), rounding);
                        const auto barWidth = std::max(std::floor(fontSize * 0.18f), 2.0f);
                        const auto inset = std::floor(side * 0.2f);
                        draw->AddRectFilled(ImVec2(result.min.x + 1.0f, min.y + inset),
                                            ImVec2(result.min.x + 1.0f + barWidth, max.y - inset), U32(p.accent, alpha));
                        iconColor = p.accent;
                    }
                    else if (motion.hover > 0.01f)
                        draw->AddRectFilled(shapeMin, shapeMax, U32(p.raised, motion.hover * alpha), rounding);
                    if (button.primary)
                        iconColor = p.onAccent;
                    break;
                }
            }
            DrawIcon(draw, icons, min, max, button.icon, U32(iconColor, alpha), scale);
        }
        if (result.hovered >= 0 && !buttons[static_cast<std::size_t>(result.hovered)].tooltip.empty())
            ImGui::SetTooltip("%s", buttons[static_cast<std::size_t>(result.hovered)].tooltip.c_str());
        return result;
    }

    namespace
    {
        // what a chip is made of, measured: the padding, the text in front of it, and the widths of its parts
        struct ChipMetrics
        {
            float padX = 0.0f, padY = 0.0f;
            float height = 0.0f, width = 0.0f;
            float dot = 0.0f;  // room for REC's dot
            float leadWidth = 0.0f, labelWidth = 0.0f, between = 0.0f;
            std::string lead;
        };

        ChipMetrics MeasureChipParts(const Chip& chip)
        {
            const auto fontSize = ImGui::GetFontSize();
            ChipMetrics m;
            m.padX = std::floor(fontSize * 0.65f);
            m.padY = std::floor(fontSize * 0.35f);
            m.height = std::floor(ImGui::GetTextLineHeight() + m.padY * 2.0f);
            m.dot = chip.recording ? fontSize * 0.56f + fontSize * 0.45f : 0.0f;
            m.lead = chip.icon;
            if (!m.lead.empty())
                m.lead += "  ";
            m.leadWidth = m.lead.empty() ? 0.0f : ImGui::CalcTextSize(m.lead.c_str()).x;
            m.labelWidth = chip.label.empty() ? 0.0f : ImGui::CalcTextSize(chip.label.c_str()).x;
            const auto valueWidth = chip.value.empty() ? 0.0f : ImGui::CalcTextSize(chip.value.c_str()).x;
            m.between = !chip.label.empty() && !chip.value.empty() ? std::floor(fontSize * 0.4f) : 0.0f;
            m.width = std::floor(m.padX * 2.0f + m.dot + m.leadWidth + m.labelWidth + m.between + valueWidth);
            return m;
        }
    }  // namespace

    void DrawBreath(ImDrawList* draw, ImVec2 min, ImVec2 max)
    {
        DrawBreath(draw, min, max, Moving());
    }

    void DrawBreath(ImDrawList* draw, ImVec2 min, ImVec2 max, const Motions::Motion& motion)
    {
        const auto pulse = motion.pulse;
        if (pulse <= 0.0f || max.x <= min.x || max.y <= min.y)
            return;
        // a light about as wide as the mark and a half, swelling and fading about every 2.6 seconds
        const auto breath = 0.5f + 0.5f * std::sin(static_cast<float>(ImGui::GetTime()) * 2.4f);
        const auto width = max.x - min.x, height = max.y - min.y;
        Theme::DrawGlow(draw, ImVec2((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f),
                        std::max(width, height) * (0.8f + 0.25f * breath), Theme::Current().accent,
                        (0.12f + 0.20f * breath) * pulse, std::clamp(height / std::max(width, 1.0f) * 1.4f, 0.4f, 1.0f));
    }

    ImVec2 MeasureChip(const Chip& chip)
    {
        const auto m = MeasureChipParts(chip);
        return {m.width, m.height};
    }

    std::pair<ImVec2, ImVec2> DrawChip(ImDrawList* draw, ImVec2 anchor, const Chip& chip)
    {
        const auto skin = GetSkin();
        const auto& p = skin.palette;
        const auto fontSize = ImGui::GetFontSize();
        const auto m = MeasureChipParts(chip);

        const ImVec2 min(anchor.x - m.width, anchor.y), max(anchor.x, anchor.y + m.height);
        const float rounding = skin.tabs == Styles::Tabs::Round || skin.tabs == Styles::Tabs::Pill
                                   ? m.height * 0.5f
                                   : std::floor(fontSize * (skin.tabs == Styles::Tabs::Line ? 0.2f : 0.35f));
        DrawPane(draw, min, max, rounding, skin, 1.0f);

        auto x = min.x + m.padX;
        const auto textY = std::floor(min.y + m.padY);
        if (chip.recording)
        {
            // a dot that pulses, in the color of a problem (steady when nothing moves), and in a style that breathes a
            // ring that grows from it and fades, once every 1.2 seconds
            const auto& moving = Moving();
            const auto time = static_cast<float>(ImGui::GetTime());
            const auto pulse = moving.rate > 0.0f ? 0.55f + 0.45f * std::sin(time * 5.0f) : 1.0f;
            const auto red = Theme::Vec4(p.bad);
            const ImVec2 dot(x + fontSize * 0.28f, min.y + m.height * 0.5f);
            draw->AddCircleFilled(dot, fontSize * 0.28f,
                                  ImGui::ColorConvertFloat4ToU32(ImVec4(red.x, red.y, red.z, pulse)), 16);
            if (moving.pulse > 0.0f)
            {
                const auto phase = std::fmod(time, 1.2f) / 1.2f;
                draw->AddCircle(dot, fontSize * 0.28f * (1.0f + 1.4f * phase),
                                ImGui::ColorConvertFloat4ToU32(ImVec4(red.x, red.y, red.z, 0.55f * moving.pulse * (1.0f - phase))),
                                20, 1.5f);
            }
            x += m.dot;
        }
        if (!m.lead.empty())
        {
            draw->AddText(ImVec2(x, textY), U32(p.muted), m.lead.c_str());
            x += m.leadWidth;
        }
        if (!chip.label.empty())
        {
            draw->AddText(ImVec2(x, textY), U32(p.muted), chip.label.c_str());
            x += m.labelWidth + m.between;
        }
        if (!chip.value.empty())
            draw->AddText(ImVec2(x, textY), U32(p.text), chip.value.c_str());
        return {min, max};
    }

    namespace
    {
        // The corners of a row of the timeline, in pixels: a pill in Cockpit, rounded as a button is in Glass, square in
        // Motion (which has no fill to round), a little rounded in Studio
        float GetLaneRounding(const Skin& skin, float height)
        {
            const auto fontSize = ImGui::GetFontSize();
            switch (skin.tabs)
            {
                case Styles::Tabs::Round:
                    return std::floor(std::min(height * 0.5f, fontSize * 0.75f));
                case Styles::Tabs::Pill:
                    return std::floor(std::min(height * 0.5f, fontSize * 0.6f));
                case Styles::Tabs::Line:
                    return 0.0f;
                default:
                    return std::floor(fontSize * 0.2f);
            }
        }
    }  // namespace

    bool DrawRowBack(ImDrawList* draw, ImVec2 min, ImVec2 max, Back back)
    {
        if (!Theme::CurrentLook())
            return false;
        const auto skin = GetSkin();
        const auto& p = skin.palette;
        const auto rounding = GetLaneRounding(skin, max.y - min.y);
        const auto line = U32(Mix(p.border, p.bg, 0.3f));

        // a heading is solid: rows scroll by behind it
        if (back == Back::Heading)
        {
            const auto fill = skin.tabs == Styles::Tabs::Line ? Mix(p.surface, p.raised, 0.5f)
                              : skin.glass                    ? Mix(p.raised, p.accent, 0.12f)
                                                              : p.raised;
            draw->AddRectFilled(min, max, U32(fill), rounding);
            if (skin.tabs == Styles::Tabs::Line)
            {
                draw->AddLine(ImVec2(min.x, min.y + 0.5f), ImVec2(max.x, min.y + 0.5f), line);
                draw->AddLine(ImVec2(min.x, max.y - 0.5f), ImVec2(max.x, max.y - 0.5f), line);
            }
            return true;
        }

        const bool name = back == Back::Name;
        switch (skin.tabs)
        {
            case Styles::Tabs::Line:
                // no fill: a fine line under the row
                draw->AddLine(ImVec2(min.x, max.y - 0.5f), ImVec2(max.x, max.y - 0.5f), line);
                break;
            case Styles::Tabs::Pill:
                draw->AddRectFilled(min, max, Theme::U32({0xFFFFFF}, name ? 0.08f : 0.05f), rounding);
                draw->AddRect(min, max, Theme::U32({0xFFFFFF}, 0.10f), rounding);
                break;
            case Styles::Tabs::Round:
                draw->AddRectFilled(min, max, U32(Mix(p.surface, p.raised, name ? 0.5f : 0.2f)), rounding);
                break;
            default:
                draw->AddRectFilled(min, max, U32(Mix(p.surface, p.raised, name ? 0.55f : 0.3f)), rounding);
                break;
        }
        return true;
    }

    std::optional<ImU32> DrawNameCell(ImDrawList* draw, std::uint32_t id, ImVec2 min, ImVec2 max, bool hovered,
                                      bool selected)
    {
        if (!DrawRowBack(draw, min, max, Back::Name))
            return std::nullopt;
        const auto skin = GetSkin();
        const auto& p = skin.palette;
        const auto fontSize = ImGui::GetFontSize();
        // (a tall cell, an actor's, is lit along its top only, where its name is)
        max.y = std::min(max.y, min.y + ImGui::GetFrameHeight());
        const auto height = max.y - min.y;
        const auto rounding = GetLaneRounding(skin, height);
        auto& motion = GetMotion(id);
        Ease(motion.hover, motion.hoverRaw, motion.hoverSpeed, hovered ? 1.0f : 0.0f, 20.0f);
        auto text = U32(p.text);
        // the line at the cell's edge, as the strip's selected button has it, short of its ends
        const auto edgeBar = [&] {
            const auto inset = std::min(std::floor(height * 0.2f), std::floor(fontSize * 0.4f));
            const auto width = std::max(std::floor(fontSize * 0.18f), 2.0f);
            draw->AddRectFilled(ImVec2(min.x + 1.0f, min.y + inset), ImVec2(min.x + 1.0f + width, max.y - inset),
                                U32(p.accent));
        };
        switch (skin.tabs)
        {
            case Styles::Tabs::Round:
                if (selected)
                {
                    draw->AddRectFilled(min, max, U32(p.accent), rounding);
                    text = U32(p.onAccent);
                }
                else if (motion.hover > 0.01f)
                    draw->AddRectFilled(min, max, U32(p.raised, motion.hover), rounding);
                break;
            case Styles::Tabs::Pill:
                if (selected)
                {
                    draw->AddRectFilled(min, max, U32(p.accent, 0.30f), rounding);
                    draw->AddRect(min, max, U32(p.accent, 0.55f), rounding);
                }
                else if (motion.hover > 0.01f)
                    draw->AddRectFilled(min, max, Theme::U32({0xFFFFFF}, 0.10f * motion.hover), rounding);
                break;
            case Styles::Tabs::Line:
                if (selected)
                {
                    draw->AddRectFilled(min, max, U32(p.accent, 0.12f), rounding);
                    edgeBar();
                }
                else if (motion.hover > 0.01f)
                    draw->AddRectFilled(min, max, U32(p.raised, motion.hover), rounding);
                break;
            default:
                if (selected)
                {
                    draw->AddRectFilled(min, max, U32(Mix(p.raised, p.accent, 0.2f)), rounding);
                    edgeBar();
                }
                else if (motion.hover > 0.01f)
                    draw->AddRectFilled(min, max, U32(p.raised, motion.hover * 0.7f), rounding);
                break;
        }
        return text;
    }

    std::optional<ClipLook> DrawClip(ImDrawList* draw, ImVec2 min, ImVec2 max, ClipState state, bool chained)
    {
        if (!Theme::CurrentLook())
            return std::nullopt;
        const auto skin = GetSkin();
        const auto& p = skin.palette;
        const auto fontSize = ImGui::GetFontSize();
        const bool selected = state == ClipState::Selected, hovered = state == ClipState::Hover;
        // (those a transition put in are paler, while nothing marks them)
        const auto pale = chained && state == ClipState::Rest ? 0.55f : 1.0f;
        const auto height = max.y - min.y;
        ClipLook look{U32(p.text), 0.0f};

        switch (skin.tabs)
        {
            case Styles::Tabs::Round:
                look.rounding = std::floor(std::min(height * 0.5f, fontSize * 0.5f));
                draw->AddRectFilled(min, max,
                                    selected ? U32(p.accent) : U32(Mix(p.raised, p.accent, hovered ? 0.42f : 0.28f), pale),
                                    look.rounding);
                if (selected)
                    look.text = U32(p.onAccent);
                break;
            case Styles::Tabs::Line:
                look.rounding = std::floor(fontSize * 0.15f);
                draw->AddRectFilled(min, max, U32(p.accent, (selected ? 0.30f : hovered ? 0.18f : 0.10f) * pale),
                                    look.rounding);
                draw->AddRect(min, max, U32(p.accent, (selected ? 1.0f : hovered ? 0.90f : 0.65f) * pale),
                              look.rounding, 0, selected ? 1.5f : 1.0f);
                break;
            case Styles::Tabs::Pill:
                look.rounding = std::floor(std::min(height * 0.5f, fontSize * 0.6f));
                if (selected)
                    // (a soft glow round it, two rings fainter outward)
                    for (int ring = 2; ring >= 1; --ring)
                    {
                        const auto grow = static_cast<float>(ring) * 1.5f;
                        draw->AddRect(ImVec2(min.x - grow, min.y - grow), ImVec2(max.x + grow, max.y + grow),
                                      U32(p.accent, 0.16f / static_cast<float>(ring)), look.rounding + grow, 0, 1.5f);
                    }
                draw->AddRectFilled(min, max,
                                    selected ? U32(p.accent, 0.50f)
                                             : Theme::U32({0xFFFFFF}, (hovered ? 0.22f : 0.14f) * pale),
                                    look.rounding);
                draw->AddRect(min, max,
                              selected ? U32(p.accent, 0.95f) : Theme::U32({0xFFFFFF}, (hovered ? 0.36f : 0.24f) * pale),
                              look.rounding);
                break;
            default:
                look.rounding = std::floor(fontSize * 0.2f);
                draw->AddRectFilled(min, max,
                                    selected ? U32(p.accent) : U32(Mix(p.raised, p.accent, hovered ? 0.5f : 0.34f), pale),
                                    look.rounding);
                if (selected)
                {
                    draw->AddRect(min, max, U32(Mix(p.accent, {0xFFFFFF}, 0.4f)), look.rounding);
                    look.text = U32(p.onAccent);
                }
                else
                    // (a bar of the accent at its start)
                    draw->AddRectFilled(min, ImVec2(min.x + 3.0f, max.y), U32(p.accent, pale), look.rounding,
                                        ImDrawFlags_RoundCornersLeft);
                break;
        }
        return look;
    }

    namespace
    {
        // A chevron, a "v" turned by turn (0 pointing right, 1 pointing down), centred at a point; arm is half its width
        void DrawChevron(ImDrawList* draw, ImVec2 centre, float arm, float turn, ImU32 color, float thickness)
        {
            const auto angle = std::clamp(turn, -0.3f, 1.3f) * 1.5707963f;
            const auto c = std::cos(angle), s = std::sin(angle);
            const auto rotate = [&](float x, float y) {
                return ImVec2(centre.x + x * c - y * s, centre.y + x * s + y * c);
            };
            const ImVec2 points[3] = {rotate(-arm * 0.5f, -arm), rotate(arm * 0.5f, 0.0f), rotate(-arm * 0.5f, arm)};
            draw->AddPolyline(points, 3, color, ImDrawFlags_None, thickness);
        }

        // A small solid triangle turned the same way, size its half height
        void DrawTriangle(ImDrawList* draw, ImVec2 centre, float size, float turn, ImU32 color)
        {
            const auto angle = std::clamp(turn, -0.3f, 1.3f) * 1.5707963f;
            const auto c = std::cos(angle), s = std::sin(angle);
            const auto rotate = [&](float x, float y) {
                return ImVec2(centre.x + x * c - y * s, centre.y + x * s + y * c);
            };
            draw->AddTriangleFilled(rotate(-size * 0.6f, -size), rotate(size * 0.9f, 0.0f), rotate(-size * 0.6f, size),
                                    color);
        }

        // What a widget draws while ImGui's alpha is down (the page fading in as a tab changes, a disabled panel): the
        // colours made here don't know of it, so the vertices a scope drew are given it when it ends
        struct AlphaScope
        {
            ImDrawList* draw;
            int start;
            explicit AlphaScope(ImDrawList* list) : draw(list), start(list->VtxBuffer.Size)
            {
            }
            ~AlphaScope()
            {
                const auto alpha = ImGui::GetStyle().Alpha;
                if (alpha >= 1.0f)
                    return;
                for (int i = start; i < draw->VtxBuffer.Size; ++i)
                    draw->VtxBuffer[i].col = Fade(draw->VtxBuffer[i].col, alpha);
            }
        };

        // ASCII capitals, the rest of a title as it is
        std::string Capitals(std::string_view text)
        {
            std::string upper(text);
            for (auto& character : upper)
                if (character >= 'a' && character <= 'z')
                    character = static_cast<char>(character - 'a' + 'A');
            return upper;
        }

        // text at a point in a font at a size, clipped to a box on the right
        void DrawTitle(ImDrawList* draw, ImFont* font, float size, ImVec2 at, ImU32 color, const std::string& text,
                       ImVec2 clipMin, ImVec2 clipMax)
        {
            const ImVec4 clip(clipMin.x, clipMin.y, clipMax.x, clipMax.y);
            draw->AddText(font, size, at, color, text.c_str(), nullptr, 0.0f, &clip);
        }
    }  // namespace

    float GetSectionPadding()
    {
        const auto* look = Theme::CurrentLook();
        if (!look)
            return 1.0f;
        switch (look->sections)
        {
            case Styles::Sections::Caps:
                return 0.95f;
            case Styles::Sections::Card:
                return 1.15f;
            case Styles::Sections::Rule:
                return 0.9f;
            default:
                return 1.0f;
        }
    }

    void DrawSection(ImDrawList* draw, ImVec2 min, ImVec2 max, const Section& section, ImFont* bold)
    {
        const auto* look = Theme::CurrentLook();
        if (!look)
            return;
        const AlphaScope alpha(draw);
        const auto skin = GetSkin();
        const auto& p = skin.palette;
        const auto fontSize = ImGui::GetFontSize();
        const auto height = max.y - min.y;
        auto& motion = GetMotion(section.id);
        Ease(motion.hover, motion.hoverRaw, motion.hoverSpeed, section.hovered ? 1.0f : 0.0f, 20.0f);
        Ease(motion.press, motion.pressRaw, motion.pressSpeed, section.held ? 1.0f : 0.0f, 30.0f);
        Ease(motion.open, motion.openRaw, motion.openSpeed, section.open ? 1.0f : 0.0f, 14.0f);

        auto* font = bold ? bold : ImGui::GetFont();
        const auto size = font->FontSize;
        const std::string label(section.label);
        const auto midY = std::floor((min.y + max.y) * 0.5f);
        const auto lift = std::max(motion.hover, motion.open);
        // (the title's top, for a text of a size, centred between the header's edges)
        const auto titleY = [&](float textSize) { return std::floor(min.y + (height - textSize) * 0.5f); };
        const auto darken = [&](float rounding) {
            if (motion.press > 0.01f)
                draw->AddRectFilled(min, max, Theme::U32({0x000000}, 0.12f * motion.press), rounding);
        };

        switch (look->sections)
        {
            case Styles::Sections::Stripe:
            {
                const auto rounding = std::floor(fontSize * 0.3f);
                draw->AddRectFilled(min, max, U32(Mix(Mix(p.surface, p.raised, 0.45f), p.raised, motion.hover * 0.6f)),
                                    rounding);
                // the stripe of the accent at its edge, paler while the section is shut
                const auto barWidth = std::max(std::floor(fontSize * 0.2f), 2.0f);
                const auto inset = std::floor(height * 0.18f);
                draw->AddRectFilled(ImVec2(min.x, min.y + inset), ImVec2(min.x + barWidth, max.y - inset),
                                    U32(Mix(Mix(p.raised, p.accent, 0.45f), p.accent, motion.open)), barWidth * 0.5f);
                DrawTriangle(draw, ImVec2(min.x + fontSize * 1.05f, midY), fontSize * 0.26f, motion.openRaw,
                             U32(Mix(p.muted, p.text, lift)));
                DrawTitle(draw, font, size, ImVec2(min.x + fontSize * 1.75f, titleY(size)), U32(p.text), label, min, max);
                darken(rounding);
                break;
            }
            case Styles::Sections::Rule:
            {
                if (motion.hover > 0.01f)
                    draw->AddRectFilled(min, max, U32(p.raised, 0.35f * motion.hover), std::floor(fontSize * 0.2f));
                DrawTriangle(draw, ImVec2(min.x + fontSize * 0.5f, midY), fontSize * 0.2f, motion.openRaw,
                             U32(Mix(p.muted, p.text, lift)));
                const auto textX = min.x + fontSize * 1.15f;
                DrawTitle(draw, font, size, ImVec2(textX, titleY(size)), U32(Mix(p.text, {0xFFFFFF}, motion.hover * 0.1f)),
                          label, min, max);
                // the rule along its foot, and under the title a stretch of the accent while the section is open
                const auto y = std::floor(max.y) - 0.5f;
                draw->AddLine(ImVec2(min.x, y), ImVec2(max.x, y), U32(Mix(p.border, p.bg, 0.3f)));
                if (motion.open > 0.01f)
                {
                    const auto titleWidth = textX - min.x + font->CalcTextSizeA(size, FLT_MAX, 0.0f, label.c_str()).x;
                    draw->AddLine(ImVec2(min.x, y), ImVec2(min.x + std::min(titleWidth, max.x - min.x) * motion.open, y),
                                  U32(p.accent), 2.0f);
                }
                darken(0.0f);
                break;
            }
            case Styles::Sections::Caps:
            {
                // a round button at the right end that turns accent when open; the title in small capitals before it
                const auto radius = std::floor(height * 0.32f);
                const ImVec2 centre(max.x - radius - std::floor(fontSize * 0.1f), midY);
                const auto fill = Mix(Mix(p.raised, p.accent, motion.open), p.text, motion.hover * 0.12f);
                draw->AddCircleFilled(centre, radius, U32(fill), 24);
                DrawChevron(draw, ImVec2(centre.x - radius * 0.1f * (1.0f - motion.open), centre.y), radius * 0.4f,
                            motion.openRaw, Blend(U32(Mix(p.muted, p.text, motion.hover)), U32(p.onAccent), motion.open),
                            std::max(1.5f, std::floor(fontSize * 0.09f)));
                const auto capsSize = std::floor(size * 0.82f);
                DrawTitle(draw, font, capsSize, ImVec2(min.x + std::floor(fontSize * 0.1f), titleY(capsSize)),
                          U32(Mix(p.muted, p.text, motion.hover)), Capitals(label), min,
                          ImVec2(centre.x - radius - fontSize * 0.3f, max.y));
                break;
            }
            case Styles::Sections::Card:
            {
                const auto rounding = std::floor(std::min(height * 0.5f, fontSize * 0.9f));
                if (skin.glass)
                {
                    draw->AddRectFilled(min, max, Theme::U32({0xFFFFFF}, 0.07f + 0.07f * motion.hover), rounding);
                    draw->AddRect(min, max, Theme::U32({0xFFFFFF}, 0.14f + 0.10f * motion.hover), rounding);
                }
                else
                {
                    draw->AddRectFilled(min, max, U32(Mix(p.raised, p.text, 0.05f * motion.hover)), rounding);
                    if (look->shape.borders)
                        draw->AddRect(min, max, U32(Mix(p.border, p.bg, 0.25f)), rounding);
                }
                const auto radius = std::floor(height * 0.3f);
                const ImVec2 centre(max.x - radius - std::floor(fontSize * 0.45f), midY);
                const auto rest = skin.glass ? Theme::U32({0xFFFFFF}, 0.12f) : U32(Mix(p.raised, p.text, 0.10f));
                draw->AddCircleFilled(centre, radius, Blend(rest, U32(p.accent), motion.open), 24);
                DrawChevron(draw, ImVec2(centre.x - radius * 0.1f * (1.0f - motion.open), centre.y), radius * 0.4f,
                            motion.openRaw, Blend(U32(Mix(p.muted, p.text, motion.hover)), U32(p.onAccent), motion.open),
                            std::max(1.5f, std::floor(fontSize * 0.09f)));
                DrawTitle(draw, font, size, ImVec2(min.x + std::floor(fontSize * 0.8f), titleY(size)), U32(p.text), label,
                          min, ImVec2(centre.x - radius - fontSize * 0.3f, max.y));
                darken(rounding);
                break;
            }
            case Styles::Sections::Bar:
            {
                // a bar a step up from the panel, with its triangle at the left and a fine outline where the look has them
                const auto rounding = ImGui::GetStyle().FrameRounding;
                draw->AddRectFilled(min, max, U32(Mix(Mix(p.surface, p.raised, 0.7f), p.text, motion.hover * 0.06f)),
                                    rounding);
                if (look->shape.borders)
                    draw->AddRect(min, max, U32(Mix(p.border, p.bg, 0.25f)), rounding);
                DrawTriangle(draw, ImVec2(min.x + fontSize * 0.8f, midY), fontSize * 0.24f, motion.openRaw,
                             U32(Mix(p.muted, p.text, lift)));
                DrawTitle(draw, font, size, ImVec2(min.x + fontSize * 1.45f, titleY(size)), U32(p.text), label, min, max);
                darken(rounding);
                break;
            }
        }
    }

    float GetSliderPadding()
    {
        const auto* look = Theme::CurrentLook();
        // (a track has the number over it, and room for both)
        return look && look->sliders == Styles::Sliders::Track ? std::floor(ImGui::GetFontSize() * 0.2f) : 0.0f;
    }

    bool SliderDrawsNumber()
    {
        const auto* look = Theme::CurrentLook();
        return look && (look->sliders == Styles::Sliders::Track || look->sliders == Styles::Sliders::Scrub);
    }

    void DrawSliderBack(ImDrawList* draw, const Slider& slider)
    {
        const auto* look = Theme::CurrentLook();
        if (!look)
            return;
        const AlphaScope alpha(draw);
        const auto skin = GetSkin();
        const auto& p = skin.palette;
        const auto fontSize = ImGui::GetFontSize();
        const auto& style = ImGui::GetStyle();
        const auto rounding = style.FrameRounding;
        // (ImGui's field colours, whose alpha the scope gives at the end)
        const auto field = ImGui::ColorConvertFloat4ToU32(
            style.Colors[slider.active ? ImGuiCol_FrameBgActive : slider.hovered ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg]);
        // a number being typed has ImGui's own field, whichever the look
        if (slider.typing)
        {
            draw->AddRectFilled(slider.min, slider.max, field, rounding);
            return;
        }
        const auto lo = std::min(slider.fromX, slider.toX), hi = std::max(slider.fromX, slider.toX);
        const auto width = std::max(slider.max.x - slider.min.x, 1.0f);
        const auto numberSize = ImGui::CalcTextSize(slider.text);

        switch (look->sliders)
        {
            case Styles::Sliders::Line:
            {
                // the field, and along its foot a line that runs from the origin to the value in the accent
                draw->AddRectFilled(slider.min, slider.max, field, rounding);
                const auto thick = std::max(std::floor(fontSize * 0.12f), 2.0f);
                const auto y = std::floor(slider.max.y - thick * 0.5f - 1.0f);
                const auto from = slider.min.x + std::floor(rounding * 0.5f), to = slider.max.x - std::floor(rounding * 0.5f);
                draw->AddLine(ImVec2(from, y), ImVec2(to, y), U32(Mix(p.border, p.bg, 0.2f)), 1.0f);
                draw->AddLine(ImVec2(std::max(lo, from), y), ImVec2(std::min(std::max(hi, lo + 2.0f), to), y),
                              U32(slider.active ? Mix(p.accent, {0xFFFFFF}, 0.2f) : p.accent), thick);
                break;
            }
            case Styles::Sliders::Track:
            {
                // no field: the number over a thin track, and a knob at the value
                const auto thick = std::max(std::floor(fontSize * 0.2f), 3.0f);
                const auto knob = std::floor(fontSize * 0.28f) + (slider.active ? 1.0f : slider.hovered ? 0.5f : 0.0f);
                const auto y = std::floor(slider.max.y - knob - 1.5f);
                const auto from = slider.min.x + knob, to = slider.max.x - knob;
                // (the frame's x onto the track, which ends a knob in from the frame's)
                const auto onTrack = [&](float x) {
                    return from + std::clamp((x - slider.min.x) / width, 0.0f, 1.0f) * (to - from);
                };
                // the number centred over it, in the room the frame's padding leaves above
                const auto padY = (slider.max.y - slider.min.y - numberSize.y) * 0.5f;
                draw->AddText(ImVec2(std::floor((slider.min.x + slider.max.x - numberSize.x) * 0.5f),
                                     std::floor(slider.min.y + padY * 0.45f)),
                              U32(p.text), slider.text);
                draw->AddRectFilled(ImVec2(from, y - thick * 0.5f), ImVec2(to, y + thick * 0.5f),
                                    U32(Mix(p.surface, p.raised, 0.9f)), thick * 0.5f);
                const auto start = onTrack(lo), end = onTrack(hi);
                if (end > start)
                    draw->AddRectFilled(ImVec2(start, y - thick * 0.5f), ImVec2(end, y + thick * 0.5f), U32(p.accent),
                                        thick * 0.5f);
                const ImVec2 at(onTrack(slider.toX), y);
                draw->AddCircleFilled(at, knob + 1.5f, U32(skin.glass ? Mix(p.bg, {0x000000}, 0.3f) : p.surface), 20);
                draw->AddCircleFilled(at, knob, U32(slider.active ? Mix(p.accent, {0xFFFFFF}, 0.25f) : p.accent), 20);
                break;
            }
            case Styles::Sliders::Scrub:
            {
                // no field: the number at the left in the accent with a dotted line under it, and a faint wash under
                // the mouse
                if (slider.hovered || slider.active)
                    draw->AddRectFilled(slider.min, slider.max, U32(p.accent, slider.active ? 0.18f : 0.09f), rounding);
                const ImVec2 at(std::floor(slider.min.x + style.FramePadding.x),
                                std::floor((slider.min.y + slider.max.y - numberSize.y) * 0.5f));
                const auto color = U32(slider.active ? Mix(p.accent, {0xFFFFFF}, 0.2f) : p.accent);
                draw->AddText(at, color, slider.text);
                const auto y = std::floor(at.y + numberSize.y) + 1.0f;
                const auto dots = U32(p.accent, slider.active ? 1.0f : slider.hovered ? 0.9f : 0.6f);
                for (float x = at.x; x < at.x + numberSize.x; x += 4.0f)
                    draw->AddLine(ImVec2(x, y), ImVec2(std::min(x + 2.0f, at.x + numberSize.x), y), dots);
                break;
            }
            case Styles::Sliders::Fill:
                break;
        }
    }

    TopTabsResult DrawTopTabs(std::span<const TopTab> tabs, std::size_t selected, ImFont* icons,
                              const std::function<void(std::size_t)>& afterItem, std::uint32_t id)
    {
        TopTabsResult result;
        const auto count = tabs.size();
        if (count == 0)
            return result;
        const AlphaScope alpha(ImGui::GetWindowDrawList());
        const auto skin = GetSkin();
        const auto& p = skin.palette;
        const bool filled = skin.tabs == Styles::Tabs::Pill || skin.tabs == Styles::Tabs::Round;
        const auto fontSize = ImGui::GetFontSize();
        const auto origin = ImGui::GetCursorScreenPos();
        const auto width = std::floor(ImGui::GetContentRegionAvail().x);
        const auto height = std::floor(ImGui::GetFrameHeight() + fontSize * 0.5f);
        auto* draw = ImGui::GetWindowDrawList();
        auto* textFont = ImGui::GetFont();
        if (!icons)
            icons = textFont;
        selected = std::min(selected, count - 1);

        // each tab's text (the icon, two spaces, the name), and how wide it wants to be with its name
        std::vector<std::string> texts(count);
        std::vector<float> wanted(count), target(count);
        const auto padding = std::floor(fontSize * 0.7f);
        float all = 0.0f;
        for (std::size_t i = 0; i < count; i++)
        {
            texts[i] = std::format("{}  {}", tabs[i].icon, tabs[i].label);
            wanted[i] = std::floor(ImGui::CalcTextSize(texts[i].c_str()).x) + padding * 2.0f;
            all += wanted[i];
        }
        // Every tab with its name where they fit; else the shown one with its name and the others as icons if that
        // fits; else icons alone (whose names are tooltips, and the panel's title)
        const auto icon = std::floor(fontSize * 2.2f);
        const bool everyName = all <= width;
        const bool shownName = !everyName && wanted[selected] + icon * static_cast<float>(count - 1) <= width;
        result.named = everyName || shownName;
        for (std::size_t i = 0; i < count; i++)
        {
            if (everyName)
                target[i] = wanted[i] + (width - all) / static_cast<float>(count);
            else if (shownName)
                target[i] = i == selected ? wanted[i] : (width - wanted[selected]) / static_cast<float>(count - 1);
            else
                target[i] = width / static_cast<float>(count);
        }

        // the widths ease to what they should be (so the shown tab's name opens as the mark arrives), and the row's
        // lefts follow from them
        struct RowState
        {
            std::vector<float> widthNow, hovers, presses;
            Motions::Span marker;
        };
        static std::unordered_map<std::uint32_t, RowState> rows;
        auto& row = rows[id];
        auto& widthNow = row.widthNow;
        auto& hovers = row.hovers;
        auto& presses = row.presses;
        auto& marker = row.marker;
        const bool first = widthNow.size() != count;
        widthNow.resize(count);
        hovers.resize(count);
        presses.resize(count);
        std::vector<float> lefts(count);
        float x = 0.0f;
        for (std::size_t i = 0; i < count; i++)
        {
            widthNow[i] = first ? std::floor(target[i]) : Approach(widthNow[i], target[i], 16.0f);
            lefts[i] = x;
            x += std::floor(widthNow[i]);
        }
        // (whatever the rounding or the easing leaves goes to the last, which has no say in where the others are)
        const float lastWidth = std::floor(widthNow[count - 1]) + (std::abs(width - x) < 2.0f ? width - x : 0.0f);
        const auto widthOf = [&](std::size_t i) { return i + 1 == count ? lastWidth : std::floor(widthNow[i]); };
        // the mark travels to the shown tab as the style of animation has it (gliding, stretching, on a spring, or at once)
        Motions::StepSpan(Moving(), marker, lefts[selected], lefts[selected] + widthOf(selected), 16.0f,
                          ImGui::GetIO().DeltaTime, 0.05f);
        const auto markerX = marker.a, markerWidth = std::max(marker.b - marker.a, 1.0f);

        // the line the tabs stand on, and the mark under (or behind) the shown one
        const auto lineY = origin.y + height - 0.5f;
        draw->AddLine(ImVec2(origin.x, lineY), ImVec2(origin.x + width, lineY), U32(Mix(p.border, p.surface, 0.3f)));
        const auto rounding = skin.tabs == Styles::Tabs::Round ? height * 0.5f : ImGui::GetStyle().FrameRounding;
        DrawBreath(draw, ImVec2(origin.x + markerX, origin.y), ImVec2(origin.x + markerX + markerWidth, origin.y + height));
        if (filled)
        {
            const auto inset = std::floor(height * 0.12f);
            const ImVec2 min(origin.x + markerX + inset * 0.5f, origin.y + inset);
            const ImVec2 max(origin.x + markerX + markerWidth - inset * 0.5f, origin.y + height - inset);
            if (skin.tabs == Styles::Tabs::Round)
                draw->AddRectFilled(min, max, U32(p.accent), (max.y - min.y) * 0.5f);
            else
            {
                draw->AddRectFilled(min, max, U32(p.accent, 0.30f), (max.y - min.y) * 0.5f);
                draw->AddRect(min, max, U32(p.accent, 0.55f), (max.y - min.y) * 0.5f);
            }
        }
        else
        {
            if (skin.tabs == Styles::Tabs::Bar)
                draw->AddRectFilled(ImVec2(origin.x + markerX, origin.y + std::floor(height * 0.1f)),
                                    ImVec2(origin.x + markerX + markerWidth, origin.y + height), U32(p.raised), rounding,
                                    ImDrawFlags_RoundCornersTop);
            const auto line = std::max(std::floor(fontSize * 0.15f), 2.0f);
            draw->AddRectFilled(ImVec2(origin.x + markerX, origin.y + height - line),
                                ImVec2(origin.x + markerX + markerWidth, origin.y + height), U32(p.accent));
        }

        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
        for (std::size_t i = 0; i < count; i++)
        {
            ImGui::SetCursorScreenPos(ImVec2(origin.x + lefts[i], origin.y));
            if (ImGui::InvisibleButton(std::format("##topTab.{}", i).c_str(), ImVec2(std::max(widthOf(i), 1.0f), height)))
                result.clicked = static_cast<int>(i);
            if (afterItem)
                afterItem(i);
            const bool hovered = ImGui::IsItemHovered();
            const bool held = ImGui::IsItemActive();
            const bool withName = everyName || (shownName && i == selected);
            if (!withName)
                ImGui::SetItemTooltip("%s", tabs[i].label);
            hovers[i] = Approach(hovers[i], hovered ? 1.0f : 0.0f, 20.0f);
            presses[i] = Approach(presses[i], held ? 1.0f : 0.0f, 30.0f);
            const auto min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
            // how much of the mark is over this tab
            const auto cover = std::clamp(1.0f - std::abs(markerX - lefts[i]) / std::max(widthOf(i), 1.0f), 0.0f, 1.0f);
            if (hovers[i] > 0.01f && cover < 0.99f && skin.tabs != Styles::Tabs::Line)
                draw->AddRectFilled(ImVec2(min.x, min.y + std::floor(height * 0.1f)), max,
                                    U32(p.raised, hovers[i] * (1.0f - cover)), rounding,
                                    filled ? ImDrawFlags_RoundCornersAll : ImDrawFlags_RoundCornersTop);
            const auto rest = Mix(p.muted, p.text, hovers[i]);
            const auto lit = skin.tabs == Styles::Tabs::Round ? p.onAccent : p.text;
            const auto color = Blend(U32(rest), U32(lit), cover);
            ImFont* font = withName ? textFont : icons;
            const auto fontPixels = font->FontSize * (1.0f - presses[i] * 0.06f);
            const char* text = withName ? texts[i].c_str() : tabs[i].icon;
            const auto size = font->CalcTextSizeA(fontPixels, FLT_MAX, 0.0f, text);
            // (clipped to the tab, whose width is still easing)
            const ImVec4 clip(min.x, min.y, max.x, max.y);
            draw->AddText(font, fontPixels,
                          ImVec2(std::floor((min.x + max.x - size.x) * 0.5f),
                                 std::floor((min.y + max.y - size.y) * 0.5f - 1.0f)),
                          color, text, nullptr, 0.0f, &clip);
        }
        ImGui::PopStyleVar();
        ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + height));
        ImGui::Dummy(ImVec2(0, 0));
        return result;
    }
}  // namespace IWXMVM::UI::LookWidgets
