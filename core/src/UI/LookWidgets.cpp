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
    }  // namespace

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
        const float rounding = skin.tabs == Styles::Tabs::Round || skin.tabs == Styles::Tabs::Pill
                                   ? std::floor(fontSize * 1.1f)
                                   : std::floor(fontSize * (skin.tabs == Styles::Tabs::Line ? 0.25f : 0.6f));
        DrawPane(draw, min, max, rounding, skin, 1.0f);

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
}  // namespace IWXMVM::UI::LookWidgets
