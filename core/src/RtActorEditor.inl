// Click a part of a player or weapon in the game view and set what it is made of. Included by RtScene.inl (inside
// D3D11.cpp's private namespace). The settings are stored and applied in RtGBuffer.inl (RtActorLook).
std::string rtActorMessage;

// 'mc/mtl_c_mul_mp_pmc_balaclava' is shown as 'c mul mp pmc balaclava'.
std::string RtActorShortName(std::string name)
{
    for (const char* prefix : {"mc/", "mtl_"})
        if (name.starts_with(prefix)) name.erase(0, std::strlen(prefix));
    std::replace(name.begin(), name.end(), '_', ' ');
    return name;
}

// What is edited: the picked piece on its own, or every part wearing its material.
void RtActorSelectPicked()
{
    if (rtActorPickedPiece.empty()) return;
    rtActorSelected = rtActorPieceOnly ? RtActorPieceSlot(rtActorPickedPiece) : RtActorSlot(RtActorMaterialOf(rtActorPickedPiece));
    rtActorPiecesChanged = true;
}

// The material under a point of the game view (0..1): the nearest posed triangle on the ray through it.
bool RtActorPickFromView(glm::vec2 uv, float limit = FLT_MAX)
{
    const auto view = Components::Tracking::GetView();
    if (!view) return false;
    const auto ray = glm::normalize(view->axis[0] - view->axis[1] * ((uv.x * 2 - 1) * view->tanHalfFovX) +
                                    view->axis[2] * ((1 - uv.y * 2) * view->tanHalfFovY));
    float nearest = limit; int picked = 0; std::size_t triangle = 0;
    const auto& positions = rtActorFrame.positions;
    auto at = [&](std::size_t v) { return glm::vec3(positions[v * 3], positions[v * 3 + 1], positions[v * 3 + 2]); };
    for (const auto& d : rtActorFrame.draws) {
        const std::size_t end = std::min<std::size_t>(d.first + d.count, positions.size() / 3);
        for (std::size_t i = d.first; i + 2 < end; i += 3) {
            const float hit = LabTriangleDistance(view->position, ray, at(i), at(i + 1), at(i + 2));
            if (hit < nearest) { nearest = hit; picked = d.slot; triangle = i / 3; }
        }
    }
    if (picked > 0 && triangle < rtActorFrame.pieces.size() && rtActorFrame.pieces[triangle] < rtActorPieceKeys.size()) {
        rtActorPickedPiece = rtActorPieceKeys[rtActorFrame.pieces[triangle]]; rtActorMessage.clear();
        RtActorSelectPicked();
        LOG_INFO("Player materials: picked {} at distance {:.1f}", rtActorPickedPiece, nearest);
        return true;
    }
    if (limit == FLT_MAX) rtActorMessage = "No player or weapon there.";
    return false;
}

void DrawRtActorEditor(bool open = false)
{
    if (open) ImGui::SetNextItemOpen(true);
    if (!ImGui::CollapsingHeader("Player materials")) return;
    RtActorLooksLoad();
    ImGui::PushID("player materials");
    if (!rtSettings.actorMaterials || !rtSettings.actorGBuffer || !rtSettings.enabled || rtSettings.debugView < 7) {
        ImGui::TextWrapped("Player material shading is off.");
        if (ImGui::Button("Turn it on")) { rtSettings.actorMaterials = rtSettings.actorGBuffer = rtSettings.enabled = true; rtSettings.debugView = 8; labSettings.enabled = true; SaveRtLookSettings(); }
    }
    if (ImGui::Button(rtActorPicking ? "Stop picking" : "Pick a part in view")) { rtActorPicking = !rtActorPicking; rtActorMessage.clear(); }
    if (rtActorPicking) ImGui::TextWrapped("Click a mask, vest or weapon in the view. Its name shows below. Right mouse still flies. Esc stops.");
    ImGui::Checkbox("Mark the picked part in orange", &rtActorHighlight);
    if (!rtActorMessage.empty()) ImGui::TextWrapped("%s", rtActorMessage.c_str());

    if (!rtActorPickedPiece.empty()) {
        bool changedScope = ImGui::RadioButton("Same part on matching models", rtActorPieceOnly) && !rtActorPieceOnly;
        if (changedScope) rtActorPieceOnly = true;
        if (ImGui::RadioButton("Shared material", !rtActorPieceOnly) && rtActorPieceOnly) { rtActorPieceOnly = false; changedScope = true; }
        if (changedScope) RtActorSelectPicked();
    }
    auto label = [](const std::string& name) {
        const auto hash = name.find('#');
        return RtActorShortName(RtActorMaterialOf(name)) + (hash == std::string::npos ? std::string() : "  [piece " + name.substr(name.rfind('#') + 1) + "]");
    };
    const bool selected = rtActorSelected > 0 && static_cast<std::size_t>(rtActorSelected) <= rtActorSlots.size();
    const std::string current = selected ? label(rtActorSlots[rtActorSelected - 1]) : std::string("none");
    if (ImGui::BeginCombo("Material", current.c_str())) {
        for (std::size_t i = 0; i < rtActorSlots.size(); ++i) {
            const auto& name = rtActorSlots[i];
            const bool piece = name.find('#') != std::string::npos, changed = rtActorLooks.contains(name);
            if (piece && !changed) continue;
            ImGui::PushID(static_cast<int>(i));
            const std::string row = label(name) + (changed ? "  (changed)" : "");
            if (ImGui::Selectable(row.c_str(), rtActorSelected == static_cast<int>(i) + 1)) {
                rtActorSelected = static_cast<int>(i) + 1; rtActorPieceOnly = piece; rtActorPickedPiece = piece ? name : std::string(); rtActorPiecesChanged = true;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    static bool unsaved = false;
    if (selected) {
        const std::string name = rtActorSlots[rtActorSelected - 1];
        const RtActorLook* effective = RtActorLookOf(rtActorSelected);   // a piece starts from its material's settings
        RtActorLook look = effective ? *effective : RtActorLook{};
        bool changed = false;
        changed |= ImGui::Combo("Surface type", &look.kind, "Automatic\0Skin\0Eye\0Glass and goggles\0Cloth\0Leather and rubber\0Webbing and gear\0Hard plastic\0Weapon metal\0Other\0");
        // a value left on "auto" comes from the game's own maps and the surface type
        auto automatic = [&](const char* label, float& value, float start, float highest) {
            ImGui::PushID(label);
            bool own = value >= 0;
            if (ImGui::Checkbox("##own", &own)) { value = own ? start : -1.0f; changed = true; }
            ImGui::SetItemTooltip("Ticked: your value. Clear: automatic.");
            ImGui::SameLine();
            ImGui::BeginDisabled(!own);
            float shown = own ? value : start;
            if (ImGui::SliderFloat(label, &shown, 0.0f, highest, own ? "%.2f" : "auto") && own) { value = shown; changed = true; }
            ImGui::EndDisabled();
            ImGui::PopID();
        };
        automatic("Metallic", look.metallic, 0.5f, 1.0f);
        automatic("Roughness", look.roughness, 0.4f, 1.0f);
        automatic("Reflectance", look.reflectance, 0.04f, 1.0f);
        const int kind = look.kind ? look.kind : RtActorKind(RtActorMaterialOf(name));
        if (kind == 2 || kind == 3) automatic("Glass opacity", look.opacity, 0.12f, 1.0f);
        automatic("Fabric sheen", look.sheen, 0.2f, 1.0f);
        changed |= ImGui::SliderFloat("Clear coat", &look.coat, 0.0f, 1.0f, "%.2f");
        changed |= ImGui::SliderFloat("Surface detail", &look.relief, 0.0f, 3.0f, "%.2f");
        changed |= ImGui::SliderFloat("Brightness", &look.brightness, 0.0f, 3.0f, "%.2f");
        changed |= ImGui::ColorEdit3("Tint", look.tint);
        if (changed) { rtActorLooks[name] = look; unsaved = true; rtActorPiecesChanged = true; }
        if (ImGui::Button("Reset this one")) { rtActorLooks.erase(name); unsaved = true; rtActorPiecesChanged = true; }
        ImGui::SameLine();
    }
    ImGui::BeginDisabled(rtActorLooks.empty());
    if (ImGui::Button("Reset all materials")) ImGui::OpenPopup("Reset all materials?");
    ImGui::EndDisabled();
    if (ImGui::BeginPopupModal("Reset all materials?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("Put every player and weapon material back to automatic?");
        if (ImGui::Button("Reset")) { rtActorLooks.clear(); unsaved = true; rtActorPiecesChanged = true; ImGui::CloseCurrentPopup(); }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::TextWrapped("Settings follow the model: every player wearing the same piece or material changes. Saved in iris\\rt-actor-materials.json.");
    if (unsaved && !ImGui::IsAnyItemActive()) { RtActorLooksSave(); unsaved = false; }
    ImGui::PopID();
}
