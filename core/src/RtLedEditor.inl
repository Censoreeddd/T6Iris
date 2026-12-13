// Only a click in the visible game image is passed to this picker.
enum class RtLedMark { Off, TopLeft, BottomRight };
RtLedMark rtLedMark = RtLedMark::Off;
glm::vec3 rtLedCorner{}, rtLedMarkNormal{}, rtLedMarkRight{}, rtLedMarkDown{};

std::optional<RtLedPanel> PickRtLedPanel(glm::vec2 uv, float* distance = nullptr)
{
    const auto view = Components::Tracking::GetView();
    std::shared_ptr<const LabGeometry> mesh;
    { std::lock_guard lock(labMutex); mesh = labGeometry; }
    if (!view || !mesh) return {};
    const auto ray = glm::normalize(view->axis[0] - view->axis[1] * ((uv.x * 2 - 1) * view->tanHalfFovX) +
                                    view->axis[2] * ((1 - uv.y * 2) * view->tanHalfFovY));
    float nearest = FLT_MAX;
    const LabGeometry::MaterialRange* picked = nullptr;
    std::size_t pickedTriangle = 0;
    for (const auto& r : mesh->materialRanges) {
        if (RtIsInvisible(r) || RtIsDecal(r) || (RtIsGlass(r) && !RtIsHologramScreen(r))) continue;
        const auto end = std::min(mesh->triangles.size(), std::size_t(r.first) + r.count);
        for (std::size_t i = r.first; i + 2 < end; i += 3) {
            const auto hit = LabTriangleDistance(view->position, ray, mesh->triangles[i], mesh->triangles[i+1], mesh->triangles[i+2]);
            if (hit < nearest) { nearest = hit; picked = &r; pickedTriangle = i; }
        }
    }
    if (rtLedMark == RtLedMark::TopLeft) {
        if (!picked) return {};
        const auto& a = mesh->triangles[pickedTriangle];
        auto n = glm::normalize(glm::cross(mesh->triangles[pickedTriangle+1]-a, mesh->triangles[pickedTriangle+2]-a));
        if (std::abs(n.z) >= 0.9f) return {};
        if (glm::dot(n,ray) > 0) n = -n;
        rtLedCorner = view->position+ray*nearest+n*0.65f;
        rtLedMarkNormal = n;
        rtLedMarkRight = glm::normalize(glm::cross(glm::vec3(0,0,1),n));
        rtLedMarkDown = glm::cross(rtLedMarkRight,n);
        rtLedMark = RtLedMark::BottomRight;
        return {};
    }
    if (rtLedMark == RtLedMark::BottomRight) {
        const float denom = glm::dot(ray,rtLedMarkNormal);
        if (std::abs(denom) < 0.01f) return {};
        const float t = glm::dot(rtLedCorner-view->position,rtLedMarkNormal)/denom;
        const auto delta = view->position+ray*t-rtLedCorner;
        const float w = glm::dot(delta,rtLedMarkRight), h = glm::dot(delta,rtLedMarkDown);
        if (t <= 0 || w < 4 || h < 4 || w > 1600 || h > 1200) return {};
        RtLedManualScreen screen{Mod::GetGameInterface()->GetDemoInfo().name, rtLedCorner,
            rtLedCorner+rtLedMarkRight*w, rtLedCorner+rtLedMarkDown*h};
        const auto key = std::format("marked/{}@{:.1f},{:.1f},{:.1f}/{:.1f}x{:.1f}", screen.demo,
            rtLedCorner.x,rtLedCorner.y,rtLedCorner.z,w,h);
        if (!SaveRtLedArea(key,screen)) return {};
        rtLedMark = RtLedMark::Off;
        return RtLedManualPanel(key,screen);
    }
    std::optional<RtLedPanel> marked;
    const auto demo = Mod::GetGameInterface()->GetDemoInfo().name;
    for (const auto* areas : {&rtLedTalentScreens, static_cast<const decltype(rtLedManualScreens)*>(&rtLedManualScreens)})
    for (const auto& [key, a] : *areas) {
        if (!RtLedAreaMatches(a,demo,areas == &rtLedTalentScreens)) continue;
        auto panel = RtLedManualPanel(key,a);
        const float denom = glm::dot(ray,panel.normal);
        if (std::abs(denom) < 0.01f) continue;
        const float t = glm::dot(panel.center-view->position,panel.normal)/denom;
        if (t <= 0 || t > nearest+3) continue;
        const auto at = panel.Uv(view->position+ray*t);
        if (glm::any(glm::lessThan(at,glm::vec2(0))) || glm::any(glm::greaterThan(at,glm::vec2(1)))) continue;
        nearest = t;
        marked = std::move(panel);
    }
    if (marked) {
        if (distance) *distance = nearest;
        LOG_INFO("LED Screens: picked {} at distance {:.1f}", marked->key, nearest);
        return marked;
    }
    if (!picked) return {};
    auto result = RtLedDescribe(*mesh, *picked);
    if (result) {
        if (distance) *distance = nearest;
        LOG_INFO("LED Screens: picked {} at distance {:.1f}", result->key, nearest);
    }
    return result;
}

void SelectRtLedFromView(glm::vec2 uv)
{
    const auto before = rtLedMark;
    rtLedSelected = PickRtLedPanel(uv);
    if (rtLedSelected) rtLedMessage.clear();
    else if (before == RtLedMark::Off)
        rtLedMessage = "Screen not detected. Try Mark screen area for effects drawn on a wall.";
    else if (rtLedMark == RtLedMark::TopLeft)
        rtLedMessage = "Click the top-left corner on the wall behind the display.";
    else
        rtLedMessage = before == RtLedMark::TopLeft ? "Now click the bottom-right corner." : "Choose a bottom-right corner on the same wall.";
    rtLedPicking = !rtLedSelected;

}

void CancelRtLedPicking()
{
    rtLedPicking = false;
    rtLedMark = RtLedMark::Off;
    rtLedMessage.clear();
}

const std::map<std::string, RtLedPanel>& RtLedAssignedPanels()
{
    static std::map<std::string, RtLedPanel> panels;
    static std::weak_ptr<const LabGeometry> cached;
    static std::string demo;
    static std::size_t revision = SIZE_MAX;
    std::shared_ptr<const LabGeometry> mesh;
    { std::lock_guard lock(labMutex); mesh = labGeometry; }
    const auto current = Mod::GetGameInterface()->GetDemoInfo().name;
    if (cached.lock() == mesh && revision == rtLedRevision && demo == current) return panels;
    if (!demo.empty() && demo != current) {
        rtLedSelected.reset();
        CancelRtLedPicking();
    }
    cached = mesh;
    revision = rtLedRevision;
    demo = current;
    panels.clear();
    if (mesh) for (const auto& range : mesh->materialRanges) {
        if (auto panel = RtLedDescribe(*mesh, range); panel && !RtLedGetBinding(*panel).asset.empty()) {
            const auto key = panel->key;
            panels.try_emplace(key, std::move(*panel));
        }
    }
    auto addAreas = [&](const auto& areas, bool builtin) {
        for (const auto& [key, area] : areas) {
            if (!RtLedAreaMatches(area, demo, builtin)) continue;
            auto panel = RtLedManualPanel(key, area);
            if (!RtLedGetBinding(panel).asset.empty()) panels.try_emplace(key, std::move(panel));
        }
    };
    addAreas(rtLedTalentScreens, true);
    addAreas(rtLedManualScreens, false);
    return panels;
}

void DrawRtLedEditor(bool open = false)
{
    if (open) ImGui::SetNextItemOpen(true);
    if (!ImGui::CollapsingHeader("LED Screens")) return;
    LoadRtLedBindings();
    const auto& panels = RtLedAssignedPanels();
    const auto active = std::count_if(panels.begin(), panels.end(),
        [](const auto& row) { return RtLedGetBinding(row.second).enabled; });
    ImGui::Text("%zu of %zu videos enabled on this map", static_cast<std::size_t>(active), panels.size());
    ImGui::BeginDisabled(active == 0 || rtLedImport.valid());
    if (ImGui::Button("Disable all")) {
        std::map<std::string, RtLedBinding> updates;
        for (const auto& [key, panel] : panels) {
            auto binding = RtLedGetBinding(panel);
            if (!binding.enabled) continue;
            binding.enabled = false;
            updates.emplace(key, std::move(binding));
        }
        rtLedMessage = SaveRtLedBindings(updates) ? "All videos disabled on this map." : "Could not save video settings.";
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(static_cast<std::size_t>(active) == panels.size() || rtLedImport.valid());
    if (ImGui::Button("Enable all")) {
        std::map<std::string, RtLedBinding> updates;
        for (const auto& [key, panel] : panels) {
            auto binding = RtLedGetBinding(panel);
            if (binding.enabled) continue;
            binding.enabled = true;
            updates.emplace(key, std::move(binding));
        }
        rtLedMessage = SaveRtLedBindings(updates) ? "All videos enabled on this map." : "Could not save video settings.";
    }
    ImGui::EndDisabled();
    constexpr auto restorePopup = "Restore all originals?";
    ImGui::BeginDisabled(panels.empty() || rtLedImport.valid());
    if (ImGui::Button("Restore all originals")) ImGui::OpenPopup(restorePopup);
    ImGui::EndDisabled();
    if (ImGui::BeginPopupModal(restorePopup, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetFontSize() * 24.0f);
        ImGui::TextWrapped("Clear every video assignment on this map and show the original screen artwork? Imported video files will stay available.");
        ImGui::PopTextWrapPos();
        ImGui::BeginDisabled(panels.empty() || rtLedImport.valid());
        if (ImGui::Button("Restore originals")) {
            std::map<std::string, RtLedBinding> updates;
            for (const auto& row : panels) updates.emplace(row.first, RtLedBinding{});
            rtLedMessage = SaveRtLedBindings(updates) ? "Original displays restored on this map." : "Could not save video settings.";
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::SetItemDefaultFocus();
        ImGui::EndPopup();
    }
    for (const auto& [key, panel] : panels) {
        ImGui::PushID(key.c_str());
        auto binding = RtLedGetBinding(panel);
        ImGui::BeginDisabled(rtLedImport.valid());
        if (ImGui::Checkbox("##enabled", &binding.enabled) && !SaveRtLedBinding(key, binding))
            rtLedMessage = "Could not save video settings.";
        ImGui::SetItemTooltip("Show this video");
        ImGui::SameLine();
        if (ImGui::SmallButton("Edit")) rtLedSelected = panel;
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::TextWrapped("%s", binding.label.c_str());
        ImGui::PopID();
    }
    ImGui::Separator();
    {
        if (!labSettings.enabled || !rtSettings.enabled || !rtSettings.ledVideo || rtSettings.debugView < 7 || rtSettings.debugView > 8)
            if (ImGui::Button("Enable screen playback")) EnableRtLedPlayback();
        if (ImGui::Button(rtLedPicking ? "Cancel picking" : "Pick screen in view")) {
            rtLedPicking = !rtLedPicking;
            rtLedMark = RtLedMark::Off;
            rtLedMessage.clear();
        }
        if (!rtLedPicking && ImGui::Button("Mark screen area")) {
            rtLedPicking = true;
            rtLedMark = RtLedMark::TopLeft;
            rtLedSelected.reset();
            rtLedMessage = "Click the top-left corner on the wall behind the display.";
        }
        if (rtLedPicking && rtLedMark == RtLedMark::Off) ImGui::TextWrapped("Click the screen's picture in the viewport. Esc cancels.");
        if (rtLedSelected) {
            const auto& panel = *rtLedSelected;
            auto binding = RtLedGetBinding(panel);
            ImGui::TextWrapped("%s", panel.material.c_str());
            ImGui::TextWrapped("%s", binding.asset.empty() ? "Original map material" : binding.label.c_str());
            ImGui::BeginDisabled(rtLedImport.valid());
            if (ImGui::Button("Choose video...")) {
                const auto file = PathUtils::OpenFileDialog(false, OFN_EXPLORER | OFN_FILEMUSTEXIST,
                    "Videos\0*.mp4;*.mov;*.mkv;*.webm;*.avi\0All files\0*.*\0", "mp4");
                if (file) BeginRtLedImport(panel, *file);
            }
            if (!binding.asset.empty()) {
                ImGui::SameLine();
                if (ImGui::Button("Restore original")) {
                    if (!SaveRtLedBinding(panel.key, {})) rtLedMessage = "Could not save the screen assignment.";
                }
                bool changed = ImGui::Checkbox("Play spatial audio", &binding.sound);
                static int editedVolume = 0;
                if (!ImGui::IsAnyItemActive()) editedVolume = int(std::round(binding.volume * 100));
                ImGui::SetNextItemWidth(235);
                ImGui::SliderInt("Volume", &editedVolume, 0, 100, "%d%%", ImGuiSliderFlags_NoInput);
                if (ImGui::IsItemDeactivatedAfterEdit()) { binding.volume = editedVolume / 100.0f; changed = true; }
                if (changed && !SaveRtLedBinding(panel.key, binding)) rtLedMessage = "Could not save audio settings.";
            }
            ImGui::EndDisabled();
        }
        if (!rtLedMessage.empty()) ImGui::TextWrapped("%s", rtLedMessage.c_str());
    }
}
