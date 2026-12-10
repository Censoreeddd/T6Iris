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

        float Approach(float value, float target, float speed)
        {
            const auto t = 1.0f - std::exp(-ImGui::GetIO().DeltaTime * speed);
            return std::abs(target - value) < 0.005f ? target : value + (target - value) * t;
        }

        // a button's motion: how much the mouse is over it and how much it is pressed, 0 to 1
        struct Motion
        {
            float hover = 0.0f;
            float press = 0.0f;
        };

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
            for (int i = 3; i >= 1; --i)
            {
                const auto spread = fontSize * 0.12f * static_cast<float>(i);
                draw->AddRectFilled(ImVec2(min.x - spread, min.y - spread * 0.5f),
                                    ImVec2(max.x + spread, max.y + spread * 1.5f),
                                    Theme::U32({0x000000}, glass ? 0.07f : 0.10f), rounding + spread);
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
        motion.hover = Approach(motion.hover, hovered ? 1.0f : 0.0f, 20.0f);
        motion.press = Approach(motion.press, hovered && pressed ? 1.0f : 0.0f, 30.0f);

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
        motion.hover = Approach(motion.hover, hovered ? 1.0f : 0.0f, 20.0f);
        motion.press = Approach(motion.press, hovered && pressed ? 1.0f : 0.0f, 30.0f);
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
        DrawIcon(draw, icons, min, max, icon, Blend(rest, lit, motion.hover),
                 0.78f * (1.0f - motion.press * 0.12f + motion.hover * 0.04f));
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
            motion.hover = Approach(motion.hover, over && button.enabled ? 1.0f : 0.0f, 20.0f);
            motion.press = Approach(motion.press, over && button.enabled && pointer.down ? 1.0f : 0.0f, 30.0f);
            const float alpha = button.enabled ? 1.0f : 0.4f;
            const bool lit = button.selected || button.primary;
            const auto centre = ImVec2((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f);
            // (a lit button's icon on its accent, but in the looks of lines, which light the icon itself)
            Color iconColor = lit && skin.tabs != Styles::Tabs::Line ? p.onAccent : Mix(p.muted, p.text, motion.hover);
            const auto scale = 1.12f * (1.0f - motion.press * 0.12f + motion.hover * 0.04f);

            switch (skin.tabs)
            {
                case Styles::Tabs::Round:
                {
                    // a circle of its own: lit in the accent, else the surface lifting under the mouse
                    const auto radius = side * 0.5f;
                    DrawShadow(draw, min, max, radius, fontSize, false);
                    const auto fill = lit ? p.accent : Mix(Mix(p.bg, p.surface, 0.5f), p.raised, motion.hover);
                    draw->AddCircleFilled(centre, radius, U32(fill, alpha * 0.94f), 32);
                    if (!lit)
                        draw->AddCircle(centre, radius - 0.5f, U32(Mix(p.surface, p.text, 0.10f), alpha), 32);
                    break;
                }
                case Styles::Tabs::Pill:
                {
                    const auto radius = side * 0.5f;
                    if (lit)
                    {
                        Theme::DrawGlow(draw, centre, side * 1.1f, p.accent, 0.40f * alpha);
                        draw->AddCircleFilled(centre, radius, U32(p.accent, alpha), 32);
                    }
                    else if (motion.hover > 0.01f)
                        draw->AddCircleFilled(centre, radius, Theme::U32({0xFFFFFF}, 0.12f * motion.hover * alpha), 32);
                    break;
                }
                case Styles::Tabs::Line:
                {
                    const auto rounding = std::floor(fontSize * 0.25f);
                    if (button.primary)
                        draw->AddRectFilled(min, max, U32(p.accent, alpha), rounding);
                    else if (motion.hover > 0.01f)
                        draw->AddRectFilled(min, max, U32(p.raised, motion.hover * alpha), rounding);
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
                        draw->AddRectFilled(min, max, U32(p.accent, alpha), rounding);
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
                        draw->AddRectFilled(min, max, U32(p.raised, motion.hover * alpha), rounding);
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

    std::pair<ImVec2, ImVec2> DrawChip(ImDrawList* draw, ImVec2 anchor, const Chip& chip)
    {
        const auto skin = GetSkin();
        const auto& p = skin.palette;
        const auto fontSize = ImGui::GetFontSize();
        const auto padX = std::floor(fontSize * 0.65f), padY = std::floor(fontSize * 0.35f);
        const auto height = std::floor(ImGui::GetTextLineHeight() + padY * 2.0f);
        const auto dot = chip.recording ? fontSize * 0.56f + fontSize * 0.45f : 0.0f;

        std::string lead = chip.icon;
        if (!lead.empty())
            lead += "  ";
        const auto leadWidth = lead.empty() ? 0.0f : ImGui::CalcTextSize(lead.c_str()).x;
        const auto labelWidth = chip.label.empty() ? 0.0f : ImGui::CalcTextSize(chip.label.c_str()).x;
        const auto valueWidth = chip.value.empty() ? 0.0f : ImGui::CalcTextSize(chip.value.c_str()).x;
        const auto between = !chip.label.empty() && !chip.value.empty() ? std::floor(fontSize * 0.4f) : 0.0f;
        const auto width = std::floor(padX * 2.0f + dot + leadWidth + labelWidth + between + valueWidth);

        const ImVec2 min(anchor.x - width, anchor.y), max(anchor.x, anchor.y + height);
        const float rounding = skin.tabs == Styles::Tabs::Round || skin.tabs == Styles::Tabs::Pill
                                   ? height * 0.5f
                                   : std::floor(fontSize * (skin.tabs == Styles::Tabs::Line ? 0.2f : 0.35f));
        DrawPane(draw, min, max, rounding, skin, 1.0f);

        auto x = min.x + padX;
        const auto textY = std::floor(min.y + padY);
        if (chip.recording)
        {
            // a dot that pulses, in the color of a problem
            const auto pulse = 0.55f + 0.45f * std::sin(static_cast<float>(ImGui::GetTime()) * 5.0f);
            const auto red = Theme::Vec4(p.bad);
            draw->AddCircleFilled(ImVec2(x + fontSize * 0.28f, min.y + height * 0.5f), fontSize * 0.28f,
                                  ImGui::ColorConvertFloat4ToU32(ImVec4(red.x, red.y, red.z, pulse)), 16);
            x += dot;
        }
        if (!lead.empty())
        {
            draw->AddText(ImVec2(x, textY), U32(p.muted), lead.c_str());
            x += leadWidth;
        }
        if (!chip.label.empty())
        {
            draw->AddText(ImVec2(x, textY), U32(p.muted), chip.label.c_str());
            x += labelWidth + between;
        }
        if (!chip.value.empty())
            draw->AddText(ImVec2(x, textY), U32(p.text), chip.value.c_str());
        return {min, max};
    }

    std::pair<ImVec2, ImVec2> DrawCompassCard(ImDrawList* draw, ImVec2 anchor, float headingDegrees,
                                              const std::string& first, const std::string& second)
    {
        const auto skin = GetSkin();
        const auto& p = skin.palette;
        const auto fontSize = ImGui::GetFontSize();
        const auto pad = std::floor(fontSize * 0.5f);
        const auto radius = std::floor(fontSize * 1.15f);
        const auto firstWidth = ImGui::CalcTextSize(first.c_str()).x, secondWidth = ImGui::CalcTextSize(second.c_str()).x;
        const auto textWidth = std::max(firstWidth, secondWidth);
        const auto width = std::floor(pad * 3.0f + radius * 2.0f + textWidth);
        const auto height = std::floor(pad * 2.0f + radius * 2.0f);

        const ImVec2 min(anchor.x - width, anchor.y), max(anchor.x, anchor.y + height);
        DrawPane(draw, min, max, GetCardRounding(), skin, 1.0f);

        // the dial: a ring with a tick every 30 degrees, the four points of the compass, north up
        const ImVec2 centre(min.x + pad + radius, min.y + height * 0.5f);
        draw->AddCircle(centre, radius, U32(Mix(p.border, p.text, 0.25f)), 48, 1.0f);
        for (int tick = 0; tick < 12; ++tick)
        {
            const auto angle = static_cast<float>(tick) * 3.14159265f / 6.0f;
            const ImVec2 direction(std::sin(angle), -std::cos(angle));
            const auto inner = tick % 3 == 0 ? radius * 0.80f : radius * 0.88f;
            draw->AddLine(ImVec2(centre.x + direction.x * inner, centre.y + direction.y * inner),
                          ImVec2(centre.x + direction.x * (radius - 1.0f), centre.y + direction.y * (radius - 1.0f)),
                          U32(Mix(p.border, p.text, 0.35f)));
        }
        const auto letterSize = fontSize * 0.62f;
        const auto letter = [&](const char* text, float angle, Color color) {
            const ImVec2 direction(std::sin(angle), -std::cos(angle));
            const auto size = ImGui::GetFont()->CalcTextSizeA(letterSize, FLT_MAX, 0.0f, text);
            draw->AddText(ImGui::GetFont(), letterSize,
                          ImVec2(std::floor(centre.x + direction.x * radius * 0.58f - size.x * 0.5f),
                                 std::floor(centre.y + direction.y * radius * 0.58f - size.y * 0.5f)),
                          U32(color), text);
        };
        letter("N", 0.0f, p.accent);
        letter("E", 3.14159265f * 0.5f, p.muted);
        letter("S", 3.14159265f, p.muted);
        letter("W", 3.14159265f * 1.5f, p.muted);

        // the needle: where the camera looks
        const auto angle = headingDegrees * 3.14159265f / 180.0f;
        const ImVec2 direction(std::sin(angle), -std::cos(angle)), across(-direction.y, direction.x);
        const auto length = radius * 0.62f, tail = radius * 0.28f, half = radius * 0.13f;
        draw->AddTriangleFilled(ImVec2(centre.x + direction.x * length, centre.y + direction.y * length),
                                ImVec2(centre.x + across.x * half, centre.y + across.y * half),
                                ImVec2(centre.x - across.x * half, centre.y - across.y * half), U32(p.text));
        draw->AddTriangleFilled(ImVec2(centre.x - direction.x * tail, centre.y - direction.y * tail),
                                ImVec2(centre.x + across.x * half, centre.y + across.y * half),
                                ImVec2(centre.x - across.x * half, centre.y - across.y * half),
                                U32(Mix(p.muted, p.bg, 0.3f)));
        draw->AddCircleFilled(centre, std::max(1.5f, radius * 0.07f), U32(p.bg), 12);

        // the two lines beside it
        const auto textX = std::floor(min.x + pad * 2.0f + radius * 2.0f);
        const auto line = ImGui::GetTextLineHeight();
        const auto top = std::floor(min.y + (height - line * 2.0f - 2.0f) * 0.5f);
        draw->AddText(ImVec2(textX, top), U32(p.text), first.c_str());
        draw->AddText(ImVec2(textX, top + line + 2.0f), U32(p.muted), second.c_str());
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
        motion.hover = Approach(motion.hover, hovered ? 1.0f : 0.0f, 20.0f);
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
}  // namespace IWXMVM::UI::LookWidgets
