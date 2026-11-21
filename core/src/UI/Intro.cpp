#include "StdInclude.hpp"
#include "Intro.hpp"

#include "UI/UIManager.hpp"
#include "Configuration/PreferencesConfiguration.hpp"
#include "imgui_internal.h"

namespace IWXMVM::UI::Intro
{
    namespace
    {
        // its phases, in seconds from the start: fragments, the huge flash, the letters settling, the title held, the
        // fade into the editor
        constexpr float FRAGMENTS = 0.35f, FLASH = 0.85f, SETTLED = 1.4f, HELD = 2.25f, END = 2.75f;
        constexpr const char* TITLE = "T6Iris";
        constexpr const char* CREDIT = "MADE BY CENSORED & NANO";
        constexpr ImU32 RED = IM_COL32(230, 20, 32, 255);
        constexpr ImU32 BLUE = IM_COL32(120, 140, 255, 255);

        std::optional<double> started;
        bool done = false;

        // a random number from 0 to 1 for a seed, the same every time (the glitches change with the frame of 24 a
        // second they're in, as the video's do)
        float Random(std::uint32_t seed)
        {
            seed ^= seed >> 16;
            seed *= 0x7FEB352Du;
            seed ^= seed >> 15;
            seed *= 0x846CA68Bu;
            seed ^= seed >> 16;
            return static_cast<float>(seed & 0xFFFFFF) / static_cast<float>(0xFFFFFF);
        }

        float Ease(float t)
        {
            t = std::clamp(t, 0.0f, 1.0f);
            return 1.0f - std::pow(1.0f - t, 3.0f);
        }

        ImU32 Fade(ImU32 color, float alpha)
        {
            const auto a = static_cast<float>((color >> IM_COL32_A_SHIFT) & 0xFF) * std::clamp(alpha, 0.0f, 1.0f);
            return (color & ~IM_COL32_A_MASK) | (static_cast<ImU32>(a + 0.5f) << IM_COL32_A_SHIFT);
        }

        // the vertices drawn since a point scaled about a centre (x and y apart, so text stretches)
        void Scale(ImDrawList* draw, int from, ImVec2 center, ImVec2 scale)
        {
            for (int i = from; i < draw->VtxBuffer.Size; ++i)
            {
                auto& pos = draw->VtxBuffer[i].pos;
                pos.x = center.x + (pos.x - center.x) * scale.x;
                pos.y = center.y + (pos.y - center.y) * scale.y;
            }
        }

        // text cut in horizontal bands, each pushed sideways (a glitch), the bands by a seed
        void DrawSliced(ImDrawList* draw, ImFont* font, float size, ImVec2 at, ImU32 color, const char* begin,
                        const char* end, int bands, float push, std::uint32_t seed, ImVec2 scale = {1, 1},
                        std::optional<ImVec2> pivot = std::nullopt)
        {
            const auto textSize = font->CalcTextSizeA(size, FLT_MAX, 0.0f, begin, end);
            const auto center = pivot.value_or(ImVec2(at.x + textSize.x * 0.5f, at.y + textSize.y * 0.5f));
            const auto top = center.y + (at.y - center.y) * scale.y;
            const auto height = textSize.y * scale.y;
            for (int band = 0; band < bands; ++band)
            {
                const auto y0 = top + height * static_cast<float>(band) / bands;
                const auto y1 = top + height * static_cast<float>(band + 1) / bands;
                const auto shift = (Random(seed * 31u + band) - 0.5f) * 2.0f * push;
                draw->PushClipRect(ImVec2(-10000.0f, y0), ImVec2(10000.0f, y1), false);
                const auto from = draw->VtxBuffer.Size;
                draw->AddText(font, size, ImVec2(at.x + shift / std::max(scale.x, 0.01f), at.y), color, begin, end);
                Scale(draw, from, center, scale);
                draw->PopClipRect();
            }
        }

        // the construction lines and points over the title, as the video's design marks
        void DrawMarks(ImDrawList* draw, ImVec2 min, ImVec2 max, float alpha, std::uint32_t seed, float unit)
        {
            if (alpha <= 0.01f)
                return;
            const auto line = Fade(IM_COL32(150, 150, 170, 255), alpha * 0.35f);
            for (int i = 0; i < 6; ++i)
            {
                const auto x = min.x + (max.x - min.x) * Random(seed + i * 7u);
                draw->AddLine(ImVec2(x, min.y - unit * 2), ImVec2(x, max.y + unit * 2), line, 1.0f);
            }
            for (int i = 0; i < 3; ++i)
            {
                const auto y = min.y + (max.y - min.y) * Random(seed + 100u + i * 5u);
                draw->AddLine(ImVec2(min.x - unit * 3, y), ImVec2(max.x + unit * 3, y), line, 1.0f);
            }
            for (int i = 0; i < 40; ++i)
            {
                const ImVec2 point(min.x + (max.x - min.x) * Random(seed + 300u + i),
                                   min.y + (max.y - min.y) * Random(seed + 600u + i));
                const auto dot = std::max(unit * 0.12f, 2.0f);
                draw->AddRectFilled(ImVec2(point.x - dot, point.y - dot), ImVec2(point.x + dot, point.y + dot),
                                    Fade(i % 7 == 0 ? RED : BLUE, alpha * 0.8f));
            }
        }

        void DrawChecker(ImDrawList* draw, ImVec2 min, ImVec2 max, float cell, float alpha)
        {
            int row = 0;
            for (float y = min.y; y < max.y; y += cell, ++row)
            {
                int column = 0;
                for (float x = min.x; x < max.x; x += cell, ++column)
                    draw->AddRectFilled(ImVec2(x, y), ImVec2(std::min(x + cell, max.x), std::min(y + cell, max.y)),
                                        Fade((row + column) % 2 ? IM_COL32_WHITE : IM_COL32_BLACK, alpha));
            }
        }
    }  // namespace

    bool IsPlaying()
    {
        return started.has_value() && !done;
    }

    void Draw()
    {
        if (done)
            return;
        if (!PreferencesConfiguration::Get().uiIntro)
        {
            done = true;
            return;
        }
        const auto& io = ImGui::GetIO();
        if (io.DisplaySize.x <= 0 || io.DisplaySize.y <= 0)
            return;
        if (!started)
            started = ImGui::GetTime();
        auto t = static_cast<float>(ImGui::GetTime() - *started);
        // a click or a key skips to the fade
        if (t < HELD && t > 0.2f &&
            (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right) ||
             ImGui::IsKeyPressed(ImGuiKey_Escape) || ImGui::IsKeyPressed(ImGuiKey_Space) ||
             ImGui::IsKeyPressed(ImGuiKey_Enter)))
        {
            started = ImGui::GetTime() - HELD;
            t = HELD;
        }
        if (t >= END)
        {
            done = true;
            return;
        }

        auto* draw = ImGui::GetForegroundDrawList();
        auto* font = UIManager::Get().GetIntroFont();
        auto* creditFont = UIManager::Get().GetBoldFont();
        const auto display = io.DisplaySize;
        const auto frame = static_cast<std::uint32_t>(t * 24.0f);
        const auto fade = t > HELD ? 1.0f - Ease((t - HELD) / (END - HELD)) : 1.0f;

        // the black it plays on, fading out at its end
        draw->AddRectFilled(ImVec2(0, 0), display, Fade(IM_COL32_BLACK, fade));

        // the title as it ends up: its size, where it sits, and where each letter goes
        const auto size = std::floor(std::min(display.y * 0.24f, display.x * 0.15f));
        const auto unit = size * 0.1f;
        const auto titleSize = font->CalcTextSizeA(size, FLT_MAX, 0.0f, TITLE);
        const ImVec2 titleAt(std::floor((display.x - titleSize.x) * 0.5f),
                             std::floor((display.y - titleSize.y) * 0.5f - unit * 1.5f));
        const auto center = ImVec2(titleAt.x + titleSize.x * 0.5f, titleAt.y + titleSize.y * 0.5f);
        const auto count = static_cast<int>(std::strlen(TITLE));
        std::array<float, 8> letterX{};
        for (int i = 0; i < count; ++i)
            letterX[i] = titleAt.x + font->CalcTextSizeA(size, FLT_MAX, 0.0f, TITLE, TITLE + i).x;
        // (the fade's last zoom)
        const auto zoom = t > HELD ? 1.0f + 0.06f * Ease((t - HELD) / (END - HELD)) : 1.0f;
        const auto drawnFrom = draw->VtxBuffer.Size;

        if (t < FRAGMENTS)
        {
            // fragments: bands of the letters, small and scattered, flickering in
            const auto u = t / FRAGMENTS;
            for (int i = 0; i < count; ++i)
            {
                if (Random(frame * 13u + i) > 0.35f + u * 0.6f)
                    continue;
                const auto letterSize = size * (0.3f + 0.35f * Random(frame * 5u + i));
                const ImVec2 at(center.x + (letterX[i] - center.x) * 0.7f + (Random(frame * 3u + i) - 0.5f) * unit * 6,
                                titleAt.y + (Random(frame * 11u + i * 3u) - 0.5f) * size * 1.2f);
                DrawSliced(draw, font, letterSize, at, IM_COL32_WHITE, TITLE + i, TITLE + i + 1, 3, unit * 2.5f,
                           frame * 17u + i);
            }
            DrawMarks(draw, ImVec2(titleAt.x - unit * 4, titleAt.y - size * 0.6f),
                      ImVec2(titleAt.x + titleSize.x + unit * 4, titleAt.y + size * 1.4f), u, frame / 2u, unit);
        }
        else if (t < FLASH)
        {
            // the flash: the word huge, stretched wide, jumping between places, cut in bands
            const auto u = (t - FRAGMENTS) / (FLASH - FRAGMENTS);
            const auto jump = frame / 3u;
            const ImVec2 offset((Random(jump * 7u) - 0.5f) * size * 2.0f, (Random(jump * 9u) - 0.5f) * size * 1.2f);
            const ImVec2 stretch(3.4f - u * 1.2f, 2.0f - u * 0.6f);
            DrawSliced(draw, font, size, ImVec2(titleAt.x + offset.x, titleAt.y + offset.y), IM_COL32_WHITE, TITLE,
                       nullptr, 6, size * 0.5f * (1.0f - u * 0.5f), frame * 23u, stretch,
                       ImVec2(center.x + offset.x, center.y + offset.y));
            // (the letters' small ghosts behind, where they'll settle)
            DrawSliced(draw, font, size * 0.6f, ImVec2(center.x - titleSize.x * 0.3f, center.y + size * 0.4f),
                       Fade(IM_COL32_WHITE, 0.6f), TITLE, nullptr, 3, unit * 2, frame * 29u);
            DrawMarks(draw, ImVec2(titleAt.x - unit * 6, titleAt.y - size * 0.8f),
                      ImVec2(titleAt.x + titleSize.x + unit * 6, titleAt.y + size * 1.6f), 1.0f, frame / 2u, unit);
        }
        else
        {
            // the letters settling into place one after another, the glitch dying down; then the title held
            const auto settle = (t - FLASH) / (SETTLED - FLASH);
            for (int i = 0; i < count; ++i)
            {
                const auto e = Ease(settle * 1.4f - static_cast<float>(i) * 0.08f);
                const auto scale = 1.0f + (1.0f - e) * 1.6f;
                const auto push = (1.0f - e) * size * 0.45f;
                const bool six = TITLE[i] == '6';
                const ImVec2 at(letterX[i], titleAt.y + (1.0f - e) * (Random(i * 3u) - 0.5f) * size);
                const auto letterWidth = font->CalcTextSizeA(size, FLT_MAX, 0.0f, TITLE + i, TITLE + i + 1).x;
                const ImVec2 pivot(letterX[i] + letterWidth * 0.5f, center.y);
                if (!six || settle < 0.3f)
                    DrawSliced(draw, font, size, at, IM_COL32_WHITE, TITLE + i, TITLE + i + 1, e < 0.98f ? 4 : 1,
                               push, frame * 37u + i, ImVec2(scale, scale), pivot);
                // the 6 in red, as the video's red stroke: shaky copies over it that steady as it settles
                if (six && settle >= 0.2f)
                {
                    const auto shake = std::max((1.0f - e) * unit * 1.2f, t < HELD && Random(frame * 3u) < 0.15f
                                                                               ? unit * 0.25f
                                                                               : 0.0f);
                    for (int copy = 0; copy < 3; ++copy)
                    {
                        const ImVec2 jitter((Random(frame * 41u + copy) - 0.5f) * 2.0f * shake,
                                            (Random(frame * 43u + copy) - 0.5f) * 2.0f * shake);
                        DrawSliced(draw, font, size, ImVec2(at.x + jitter.x, at.y + jitter.y),
                                   copy == 0 ? RED : Fade(RED, 0.45f), TITLE + i, TITLE + i + 1, e < 0.98f ? 3 : 1,
                                   push * 0.5f, frame * 47u + copy, ImVec2(scale, scale), pivot);
                    }
                }
                // a checkered block glitching over a letter now and then, while they settle
                if (settle < 0.75f && Random(frame * 53u + i) < 0.12f)
                    DrawChecker(draw, ImVec2(letterX[i], center.y - size * 0.1f),
                                ImVec2(letterX[i] + letterWidth * 0.6f, center.y + size * 0.3f), unit * 0.6f, 1.0f);
            }
            // the credit typed out under it, and a little label over it
            if (t >= SETTLED - 0.15f)
            {
                const auto typed = std::clamp((t - SETTLED + 0.15f) / 0.55f, 0.0f, 1.0f);
                const auto creditLength = static_cast<int>(std::strlen(CREDIT) * typed);
                const auto creditSize = std::max(size * 0.14f, ImGui::GetFontSize());
                const auto creditWidth = creditFont->CalcTextSizeA(creditSize, FLT_MAX, 0.0f, CREDIT).x;
                const ImVec2 creditAt(std::floor(center.x - creditWidth * 0.5f),
                                      std::floor(titleAt.y + titleSize.y + unit * 0.5f));
                draw->AddText(creditFont, creditSize, creditAt, IM_COL32(235, 235, 240, 255), CREDIT,
                              CREDIT + creditLength);
                // (a cursor while it types)
                if (typed < 1.0f && frame % 4 < 2)
                {
                    const auto x = creditAt.x + creditFont->CalcTextSizeA(creditSize, FLT_MAX, 0.0f, CREDIT,
                                                                     CREDIT + creditLength).x;
                    draw->AddRectFilled(ImVec2(x + 2, creditAt.y), ImVec2(x + creditSize * 0.5f, creditAt.y + creditSize),
                                        RED);
                }
                const auto labelSize = std::max(size * 0.09f, ImGui::GetFontSize() * 0.8f);
                draw->AddText(creditFont, labelSize, ImVec2(titleAt.x + titleSize.x * 0.62f, titleAt.y - labelSize * 1.4f),
                              Fade(IM_COL32(200, 205, 255, 255), typed), "BLACK OPS II // IRIS STUDIO");
            }
            DrawMarks(draw, ImVec2(titleAt.x - unit * 3, titleAt.y - size * 0.3f),
                      ImVec2(titleAt.x + titleSize.x + unit * 3, titleAt.y + size * 1.3f),
                      1.0f - Ease((t - SETTLED) / 0.6f) * 0.7f, frame / 3u, unit);
        }

        // the fade: the whole of it zooming a touch and going clear
        if (zoom != 1.0f)
            Scale(draw, drawnFrom, center, ImVec2(zoom, zoom));
        if (fade < 1.0f)
            for (int i = drawnFrom; i < draw->VtxBuffer.Size; ++i)
                draw->VtxBuffer[i].col = Fade(draw->VtxBuffer[i].col, fade);
    }
}  // namespace IWXMVM::UI::Intro
