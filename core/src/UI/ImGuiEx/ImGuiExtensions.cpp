#include "StdInclude.hpp"
#include "ImGuiExtensions.hpp"

#include <unordered_map>

#include "Resources.hpp"

#ifndef IMGUI_DEFINE_MATH_OPERATORS
#define IMGUI_DEFINE_MATH_OPERATORS
#endif


#include "Components/Playback.hpp"
#include "Utilities/MathUtils.hpp"
#include "Components/CameraManager.hpp"
#include "UI/LookWidgets.hpp"
#include "UI/Theme.hpp"
#include "UI/UIManager.hpp"

namespace ImGuiEx
{
    void DrawLine3D(glm::vec3 from, glm::vec3 to, ImVec4 color, float thickness)
    {
        using namespace IWXMVM;

        const auto& camera = Components::CameraManager::Get().GetActiveCamera();
        auto screenPosition1 = MathUtils::WorldToScreenPoint(from, *camera);
        auto screenPosition2 = MathUtils::WorldToScreenPoint(to, *camera);

        if (screenPosition1.has_value() && screenPosition2.has_value())
        {
            ImGui::GetWindowDrawList()->AddLine(screenPosition1.value(), screenPosition2.value(),
                                                ImGui::ColorConvertFloat4ToU32(color), thickness);
        }
    }

    void DrawPoint3D(glm::vec3 point, ImVec4 color, ImVec2 size)
    {
        using namespace IWXMVM;

        const auto& camera = Components::CameraManager::Get().GetActiveCamera();
        auto screenPosition = MathUtils::WorldToScreenPoint(point, *camera);

        if (screenPosition.has_value())
        {
            ImGui::GetWindowDrawList()->AddRectFilled(screenPosition.value() - size, screenPosition.value() + size,
                                                      ImGui::ColorConvertFloat4ToU32(color));
        }
    }

    bool TimescaleSliderInternal(const char* label, ImGuiDataType data_type, void* p_data, const void* p_min,
                                 const void* p_max, const char* format, ImGuiSliderFlags flags, auto ClampValueFn)
    {
        using namespace ImGui;

        ImGuiWindow* window = GetCurrentWindow();
        if (window->SkipItems)
            return false;

        ImGuiContext& g = *GImGui;
        const ImGuiStyle& style = g.Style;
        const ImGuiID id = window->GetID(label);
        const float w = CalcItemWidth();

        const ImVec2 label_size = CalcTextSize(label, NULL, true);
        const ImRect frame_bb(window->DC.CursorPos,
                              window->DC.CursorPos + ImVec2(w, label_size.y + style.FramePadding.y * 2.0f));
        const ImRect total_bb(
            frame_bb.Min,
            frame_bb.Max + ImVec2(label_size.x > 0.0f ? style.ItemInnerSpacing.x + label_size.x : 0.0f, 0.0f));

        const bool temp_input_allowed = (flags & ImGuiSliderFlags_NoInput) == 0;
        ItemSize(total_bb, style.FramePadding.y);
        if (!ItemAdd(total_bb, id, &frame_bb, temp_input_allowed ? ImGuiItemFlags_Inputable : 0))
            return false;

        // Default format string when passing NULL
        if (format == NULL)
            format = DataTypeGetInfo(data_type)->PrintFmt;

        const bool hovered = ItemHoverable(frame_bb, id, g.LastItemData.InFlags);
        bool temp_input_is_active = temp_input_allowed && TempInputIsActive(id);
        if (!temp_input_is_active)
        {
            // Tabbing or CTRL-clicking on Slider turns it into an input box
            const bool input_requested_by_tabbing =
                temp_input_allowed && (g.LastItemData.StatusFlags & ImGuiItemStatusFlags_FocusedByTabbing) != 0;
            const bool clicked = hovered && IsMouseClicked(0, id);
            const bool make_active = (input_requested_by_tabbing || clicked || g.NavActivateId == id);
            if (make_active && clicked)
                SetKeyOwner(ImGuiKey_MouseLeft, id);
            if (make_active && temp_input_allowed)
                if (input_requested_by_tabbing || (clicked && g.IO.KeyCtrl) ||
                    (g.NavActivateId == id && (g.NavActivateFlags & ImGuiActivateFlags_PreferInput)))
                    temp_input_is_active = true;

            if (make_active && !temp_input_is_active)
            {
                SetActiveID(id, window);
                SetFocusID(id, window);
                FocusWindow(window);
                g.ActiveIdUsingNavDirMask |= (1 << ImGuiDir_Left) | (1 << ImGuiDir_Right);
            }
        }

        if (temp_input_is_active)
        {
            // Only clamp CTRL+Click input when ImGuiSliderFlags_AlwaysClamp is set
            const bool is_clamp_input = (flags & ImGuiSliderFlags_AlwaysClamp) != 0;
            return TempInputScalar(frame_bb, id, label, data_type, p_data, format, is_clamp_input ? p_min : NULL,
                                   is_clamp_input ? p_max : NULL);
        }

        // Draw frame
        const ImU32 frame_col = GetColorU32(g.ActiveId == id
                                                ? ImGuiCol_FrameBgActive
                                                : hovered
                                                ? ImGuiCol_FrameBgHovered
                                                : ImGuiCol_FrameBg);
        RenderNavHighlight(frame_bb, id);
        RenderFrame(frame_bb.Min, frame_bb.Max, frame_col, true, g.Style.FrameRounding);

        // Slider behavior
        ImRect grab_bb;
        const bool value_changed =
            SliderBehavior(frame_bb, id, data_type, p_data, p_min, p_max, format, flags, &grab_bb);
        if (value_changed)
        {
            MarkItemEdited(id);

            ClampValueFn(static_cast<float*>(p_data));
        }

        // Render grab
        if (grab_bb.Max.x > grab_bb.Min.x)
            window->DrawList->AddRectFilled(
                grab_bb.Min, grab_bb.Max,
                GetColorU32(g.ActiveId == id ? ImGuiCol_SliderGrabActive : ImGuiCol_SliderGrab), style.GrabRounding);

        // Display value using user-provided display format so user can add prefix/suffix/decorations to the value.
        char value_buf[64];
        const char* value_buf_end =
            value_buf + DataTypeFormatString(value_buf, IM_ARRAYSIZE(value_buf), data_type, p_data, format);
        if (g.LogEnabled)
            LogSetNextTextDecoration("{", "}");
        RenderTextClipped(frame_bb.Min, frame_bb.Max, value_buf, value_buf_end, NULL, ImVec2(0.5f, 0.5f));

        if (label_size.x > 0.0f)
            RenderText(ImVec2(frame_bb.Max.x + style.ItemInnerSpacing.x, frame_bb.Min.y + style.FramePadding.y), label);

        IMGUI_TEST_ENGINE_ITEM_INFO(
            id, label, g.LastItemData.StatusFlags | (temp_input_allowed ? ImGuiItemStatusFlags_Inputable : 0));
        return value_changed;
    }

    bool TimescaleSlider(const char* label, float* v, float v_min, float v_max, const char* format,
                         ImGuiSliderFlags flags)
    {
        auto ClampValue = [](void* p_data) {
            static constexpr double ROUNDING = 0.00000001;
            static constexpr std::array TIMESCALE_STEPS = IWXMVM::Components::Playback::TIMESCALE_STEPS;

            float* ptr = static_cast<float*>(p_data);
            const auto it = std::upper_bound(TIMESCALE_STEPS.begin(), TIMESCALE_STEPS.end(), *ptr - ROUNDING);

            *ptr = (it != TIMESCALE_STEPS.end()) ? *it : TIMESCALE_STEPS.back();
        };

        // TimescaleSliderInternal is a copy of SliderScalar with the intended behavior of being a slider with fixed
        // steps; the only change to SliderScalar is the above lambda and its execution, to clamp the slider value if it
        // has changed
        return ImGuiEx::TimescaleSliderInternal(label, ImGuiDataType_Float, v, &v_min, &v_max, format, flags,
                                                ClampValue);
    }

    bool DragSlider(const char* label, float* v, float v_min, float v_max, const char* format,
                    const DragSliderOptions& options)
    {
        using namespace ImGui;
        namespace Styles = IWXMVM::UI::Styles;

        ImGuiWindow* window = GetCurrentWindow();
        if (window->SkipItems)
            return false;

        // how a built-in look draws a value (Classic's, and the looks of fields filled to the value, are drawn below as
        // they always were; the others by LookWidgets, which has the number alone, a line or a track)
        const auto* look = IWXMVM::UI::Theme::CurrentLook();
        const auto sliders = look ? look->sliders : Styles::Sliders::Fill;
        const bool filled = sliders == Styles::Sliders::Fill;
        const auto& palette = IWXMVM::UI::Theme::Current();

        const ImGuiStyle& style = GetStyle();
        // (a track needs room under the number for itself)
        const float room = filled ? 0.0f : IWXMVM::UI::LookWidgets::GetSliderPadding();
        if (room > 0.0f)
            PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(style.FramePadding.x, style.FramePadding.y + room));
        // (a track and a number to scrub have no field to outline)
        const bool fieldless = sliders == Styles::Sliders::Track || sliders == Styles::Sliders::Scrub;
        if (fieldless)
            PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
        const ImRect frame(window->DC.CursorPos, window->DC.CursorPos + ImVec2(CalcItemWidth(), GetFrameHeight()));
        const float speed = (v_max - v_min) / ImMax(frame.GetWidth(), 1.0f);

        // DragFloat draws the frame and the value on top of each other, so its frame is hidden and drawn again on a
        // channel underneath, together with the fill
        ImDrawListSplitter splitter;
        splitter.Split(window->DrawList, 2);
        splitter.SetCurrentChannel(window->DrawList, 1);

        PushStyleColor(ImGuiCol_FrameBg, IM_COL32_BLACK_TRANS);
        PushStyleColor(ImGuiCol_FrameBgHovered, IM_COL32_BLACK_TRANS);
        PushStyleColor(ImGuiCol_FrameBgActive, IM_COL32_BLACK_TRANS);
        // (the look draws the number itself, where it has it: a track's over its track, a scrub's at the left, in the
        // accent. Until it is typed, when ImGui's field takes over.)
        const bool hideNumber = IWXMVM::UI::LookWidgets::SliderDrawsNumber() && !TempInputIsActive(window->GetID(label));
        if (hideNumber)
            PushStyleColor(ImGuiCol_Text, IM_COL32_BLACK_TRANS);
        const bool changed = DragFloat(label, v, speed, v_min, v_max, format, options.flags);
        PopStyleColor(hideNumber ? 4 : 3);
        if (fieldless)
            PopStyleVar();
        if (room > 0.0f)
            PopStyleVar();

        const bool active = IsItemActive();
        const bool hovered = IsItemHovered();
        splitter.SetCurrentChannel(window->DrawList, 0);
        if (filled)
        {
            window->DrawList->AddRectFilled(frame.Min, frame.Max,
                                            GetColorU32(active    ? ImGuiCol_FrameBgActive
                                                        : hovered ? ImGuiCol_FrameBgHovered
                                                                  : ImGuiCol_FrameBg),
                                            style.FrameRounding);
        }

        const bool typing = TempInputIsActive(GetItemID());
        if (!typing && v_max > v_min)
        {
            const auto ToX = [&](float value) {
                return frame.Min.x + (ImClamp(value, v_min, v_max) - v_min) / (v_max - v_min) * frame.GetWidth();
            };

            const float origin = options.origin.value_or(v_min < 0.0f && v_max > 0.0f ? 0.0f : v_min);
            const float originX = ToX(origin);
            const float valueX = ToX(*v);
            const ImU32 color = GetColorU32(active ? ImGuiCol_SliderGrabActive : ImGuiCol_SliderGrab);

            if (filled)
            {
                window->DrawList->AddRectFilled(ImVec2(ImMin(originX, valueX), frame.Min.y),
                                                ImVec2(ImMax(originX, valueX), frame.Max.y),
                                                (color & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, 90));
                // the edge at the value stays visible when the value is at the origin
                const float edgeX = ImClamp(valueX, frame.Min.x + 1.0f, frame.Max.x - 1.0f);
                window->DrawList->AddLine(ImVec2(edgeX, frame.Min.y), ImVec2(edgeX, frame.Max.y), color, 2.0f);
            }
            else
            {
                char numberText[64];
                ImFormatString(numberText, IM_ARRAYSIZE(numberText), format, *v);
                IWXMVM::UI::LookWidgets::DrawSliderBack(
                    window->DrawList, {frame.Min, frame.Max, originX, valueX, numberText, hovered, active, false});
                if (sliders == Styles::Sliders::Scrub && hovered)
                    SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            }
        }
        else if (!filled)
        {
            // (a number being typed, or a range with nothing in it, has the plain field)
            IWXMVM::UI::LookWidgets::DrawSliderBack(
                window->DrawList, {frame.Min, frame.Max, frame.Min.x, frame.Min.x, "", hovered, active, true});
        }

        splitter.Merge(window->DrawList);

        if (options.resetValue.has_value())
        {
            char valueText[64];
            ImFormatString(valueText, IM_ARRAYSIZE(valueText), format, options.resetValue.value());
            if (ResetMenu(valueText) && *v != options.resetValue.value())
            {
                *v = options.resetValue.value();
                return true;
            }
        }

        return changed;
    }

    bool ResetMenu(const char* valueText, const char* popupId)
    {
        bool reset = false;
        if (ImGui::BeginPopupContextItem(popupId))
        {
            reset = ImGui::Selectable(std::format(ICON_FA_ROTATE_LEFT " Reset to {}", valueText).c_str());
            ImGui::EndPopup();
        }
        return reset;
    }

    namespace
    {
        // what a section opened a moment ago drew: its window's draw list from a vertex on (to the next section's
        // header in the window, or what the window drew after), under its header's bottom, and how far it has got (what
        // the style of animation says it looks like by then)
        struct Reveal
        {
            ImGuiWindow* window = nullptr;
            int from = 0;
            int to = -1;
            float top = 0.0f;
            IWXMVM::UI::Motions::RevealPose pose;
        };
        std::vector<Reveal> reveals;
        std::unordered_map<ImGuiID, double> openedAt;

        // a page that arrived a moment ago: the windows it began (by their order in the frame), how far it was moved
        // and how much it was scaled
        struct PageMove
        {
            int first = 0;
            int last = 0;
            ImVec2 shift;
            float scale = 1.0f;
        };
        std::vector<PageMove> pageMoves;

        // a section's reveal ends where the window's next header starts
        void CloseReveals(ImGuiWindow* window)
        {
            for (auto& reveal : reveals)
            {
                if (reveal.window == window && reveal.to < 0)
                    reveal.to = window->DrawList->VtxBuffer.Size;
            }
        }
    }  // namespace

    bool CollapsingHeader(const char* label, ImGuiTreeNodeFlags flags)
    {
        namespace Styles = IWXMVM::UI::Styles;
        auto* window = ImGui::GetCurrentWindow();
        CloseReveals(window);
        // a built-in look may draw its headers its own way: ImGui keeps what a header does (whether it is open, the
        // click, the keys) and is left to draw nothing, the look drawing over the item's corners what it is for
        const auto* look = IWXMVM::UI::Theme::CurrentLook();
        const bool own = look != nullptr;
        bool open;
        if (own)
        {
            const auto& style = ImGui::GetStyle();
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                                ImVec2(style.FramePadding.x,
                                       style.FramePadding.y * IWXMVM::UI::LookWidgets::GetSectionPadding()));
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
            ImGui::PushStyleColor(ImGuiCol_Header, IM_COL32_BLACK_TRANS);
            ImGui::PushStyleColor(ImGuiCol_HeaderHovered, IM_COL32_BLACK_TRANS);
            ImGui::PushStyleColor(ImGuiCol_HeaderActive, IM_COL32_BLACK_TRANS);
            ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32_BLACK_TRANS);
            open = ImGui::CollapsingHeader(label, flags);
            ImGui::PopStyleColor(4);
            ImGui::PopStyleVar(2);
            const auto* labelEnd = ImGui::FindRenderedTextEnd(label);
            IWXMVM::UI::LookWidgets::DrawSection(
                window->DrawList, ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
                {ImGui::GetItemID(), std::string_view(label, static_cast<std::size_t>(labelEnd - label)), open,
                 ImGui::IsItemHovered(), ImGui::IsItemActive()},
                IWXMVM::UI::UIManager::Get().GetBoldFont());
        }
        else
        {
            open = ImGui::CollapsingHeader(label, flags);
        }
        const auto id = ImGui::GetItemID();
        const auto& motion = IWXMVM::UI::Theme::CurrentMotion();
        if (ImGui::IsItemToggledOpen() && open)
            openedAt[id] = ImGui::GetTime();
        if (open)
        {
            const auto found = openedAt.find(id);
            if (found != openedAt.end())
            {
                const auto since = static_cast<float>(ImGui::GetTime() - found->second);
                if (since < motion.revealSeconds)
                    reveals.push_back({window, window->DrawList->VtxBuffer.Size, -1, ImGui::GetItemRectMax().y,
                                       IWXMVM::UI::Motions::Revealed(motion.reveal, since, motion.revealSeconds)});
                else
                    openedAt.erase(found);
            }
        }
        return open;
    }

    int BeginPage()
    {
        return ImGui::GetCurrentContext()->WindowsActiveCount;
    }

    void EndPage(int page, ImVec2 shift, float scale)
    {
        if (shift.x == 0.0f && shift.y == 0.0f && scale == 1.0f)
            return;
        pageMoves.push_back({page, ImGui::GetCurrentContext()->WindowsActiveCount, shift, scale});
    }

    void ApplyReveals()
    {
        for (const auto& reveal : reveals)
        {
            auto* list = reveal.window->DrawList;
            const auto to = std::min(reveal.to < 0 ? list->VtxBuffer.Size : reveal.to, list->VtxBuffer.Size);
            if (reveal.from >= to)
                continue;
            // how far down the content goes, and how much of it shows: by the style of animation, a wipe from the header
            // down with a soft edge (the whole fading in as it goes, and lifted a little), or all of it at once fading
            // in, or dropping into place
            auto bottom = reveal.top;
            for (int i = reveal.from; i < to; ++i)
                bottom = std::max(bottom, list->VtxBuffer[i].pos.y);
            const auto edge = std::max(ImGui::GetFontSize() * 2.0f, 1.0f);
            const auto cut = reveal.top + (bottom - reveal.top + edge) * reveal.pose.wipe;
            const auto lift = reveal.pose.lift * ImGui::GetFontSize();
            for (int i = reveal.from; i < to; ++i)
            {
                auto& vertex = list->VtxBuffer[i];
                const auto shown = std::clamp((cut - vertex.pos.y) / edge, 0.0f, 1.0f) * reveal.pose.alpha;
                const auto alpha = static_cast<float>((vertex.col >> IM_COL32_A_SHIFT) & 0xFF) * shown;
                vertex.col = (vertex.col & ~IM_COL32_A_MASK) |
                             (static_cast<ImU32>(alpha + 0.5f) << IM_COL32_A_SHIFT);
                vertex.pos.y += lift;
            }
        }
        reveals.clear();

        // a page's windows moved and scaled about the top middle of each, with all they drew (their popups and tooltips,
        // which are not the page's, are left)
        auto* context = ImGui::GetCurrentContext();
        for (const auto& move : pageMoves)
        {
            for (auto* window : context->Windows)
            {
                if (!window->Active || window->BeginOrderWithinContext < move.first ||
                    window->BeginOrderWithinContext >= move.last ||
                    (window->Flags & (ImGuiWindowFlags_Popup | ImGuiWindowFlags_Tooltip)) != 0)
                    continue;
                const ImVec2 pivot(window->Pos.x + window->Size.x * 0.5f, window->Pos.y);
                auto* list = window->DrawList;
                for (int i = 0; i < list->VtxBuffer.Size; ++i)
                {
                    auto& position = list->VtxBuffer[i].pos;
                    position.x = pivot.x + (position.x - pivot.x) * move.scale + move.shift.x;
                    position.y = pivot.y + (position.y - pivot.y) * move.scale + move.shift.y;
                }
            }
        }
        pageMoves.clear();
    }

    std::string FitText(std::string_view text, float maxWidth)
    {
        const std::string whole(text);
        if (ImGui::CalcTextSize(whole.c_str()).x <= maxWidth)
            return whole;
        // (one character less until it and the dots fit)
        auto end = whole.size();
        while (end > 0)
        {
            --end;
            while (end > 0 && (static_cast<unsigned char>(whole[end]) & 0xC0) == 0x80)
                --end;
            const auto shortened = whole.substr(0, end) + "...";
            if (end == 0 || ImGui::CalcTextSize(shortened.c_str()).x <= maxWidth)
                return shortened;
        }
        return "...";
    }
}  // namespace ImGuiEx
