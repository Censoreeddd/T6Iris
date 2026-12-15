bool rtWorldPicking = false;
std::string rtWorldSelected, rtWorldMessage;
bool rtWorldSavePending = false;
std::weak_ptr<const LabGeometry> rtWorldPickedMesh;
std::size_t rtWorldPickedRange = 0;
int rtWorldScope = 0;
bool rtSurfacePicking = false;
std::string rtSurfaceMessage;
enum class RtSurfaceEditor { None, Map, Actor, Screen };
RtSurfaceEditor rtOpenEditor = RtSurfaceEditor::None;
ULONGLONG rtSurfaceMarkedUntil = 0, rtScreenPreviewUntil = 0;

std::string RtWorldSelectionKey(const LabGeometry& mesh, const LabGeometry::MaterialRange& range)
{
    if (rtWorldScope == 0) return RtWorldInstanceKey(range, mesh.world);
    if (rtWorldScope == 1 && !range.part.empty()) return range.material + "#" + range.part;
    return range.material;
}
void SetRtWorldMaterialHit(const RtMapMaterialHit& hit)
{
    rtWorldPickedMesh = hit.mesh;
    rtWorldPickedRange = hit.range;
    rtWorldSelected = RtWorldSelectionKey(*hit.mesh, hit.mesh->materialRanges[hit.range]);
    rtWorldMessage.clear();
    rtWorldPicking = false;
    rtSurfaceMarkedUntil = GetTickCount64() + 3000;
}
void SelectRtWorldMaterial(glm::vec2 uv)
{
    const auto hit = PickLabMaterialHit(uv, true);
    if (!hit.mesh) {
        rtWorldMessage = "No editable map surface here.";
        return;
    }
    SetRtWorldMaterialHit(hit);
}
void SelectRtSurface(glm::vec2 uv)
{
    const auto world = PickLabMaterialHit(uv, true);
    float screenDistance = FLT_MAX;
    auto screen = PickRtLedPanel(uv, &screenDistance);
    if (RtActorPickFromView(uv, std::min(world.distance, screenDistance))) {
        rtOpenEditor = RtSurfaceEditor::Actor;
        rtWorldPickedMesh.reset();
        rtActorPreviewUntil = GetTickCount64() + 3000;
    } else if (screen && screenDistance <= world.distance + 3.0f) {
        rtWorldPickedMesh.reset();
        rtLedSelected = std::move(screen);
        rtScreenPreviewUntil = GetTickCount64() + 3000;
        rtLedMessage.clear();
        rtOpenEditor = RtSurfaceEditor::Screen;
    } else if (world.mesh) {
        SetRtWorldMaterialHit(world);
        rtOpenEditor = RtSurfaceEditor::Map;
    } else {
        rtSurfaceMessage = "No editable surface at that point.";
        return;
    }
    rtSurfaceMessage.clear();
    rtSurfacePicking = false;
}

void RequestRtWorldLook(const nlohmann::json& args)
{
    LoadRtWorldLooks();
    if (args.contains("pick")) {
        const auto& uv = args.at("pick");
        SelectRtWorldMaterial({std::clamp(uv.at(0).get<float>(), 0.f, 1.f), std::clamp(uv.at(1).get<float>(), 0.f, 1.f)});
    }
    const std::string name = args.value("material", rtWorldSelected);
    if (name.empty()) return;
    if (args.value("reset", false)) {
        SetRtWorldLook(name, nullptr);
        return;
    }
    const auto* existing = FindRtWorldLook(name);
    RtWorldLook look = existing ? *existing : RtWorldLook{};
    look.metallic = std::clamp(args.value("metallic", look.metallic), -1.f, 1.f);
    look.roughness = std::clamp(args.value("roughness", look.roughness), -1.f, 1.f);
    look.ior = std::clamp(args.value("ior", look.ior), -1.f, 30.f);
    look.emission = std::clamp(args.value("emission", look.emission), -1.f, 32.f);
    look.cast = std::clamp(args.value("cast", look.cast), 0.f, 8.f);
    look.opacity = std::clamp(args.value("opacity", look.opacity), -1.f, 1.f);
    look.colour.r = std::clamp(args.value("red", look.colour.r), 0.f, 1.f);
    look.colour.g = std::clamp(args.value("green", look.colour.g), 0.f, 1.f);
    look.colour.b = std::clamp(args.value("blue", look.colour.b), 0.f, 1.f);
    if (SetRtWorldLook(name, &look))
        LOG_INFO("Map materials: preview '{}', metallic {:.2f}, roughness {:.2f}, IOR {:.2f}, emission {:.2f}, light cast {:.2f}",
                 name, look.metallic, look.roughness, look.ior, look.emission, look.cast);
}

void DrawRtWorldMaterialEditor(bool open = false)
{
    if (open) ImGui::SetNextItemOpen(true);
    if (!ImGui::CollapsingHeader("Map Materials")) return;
    LoadRtWorldLooks();
    if (!labSettings.enabled || !rtSettings.enabled || rtSettings.debugView != 8 || rtSettings.pathTrace) {
        if (ImGui::Button("Enable ray-traced preview")) {
            labSettings.enabled = rtSettings.enabled = true;
            rtSettings.debugView = 8;
            rtSettings.pathTrace = false;
        }
    }

    if (ImGui::Button(rtWorldPicking ? "Cancel picking" : "Pick material in view")) {
        rtWorldPicking = !rtWorldPicking;
        if (rtWorldPicking) {
            CancelRtLedPicking();
            rtActorPicking = false;
            rtSurfacePicking = false;
        }
        rtWorldMessage.clear();
    }
    if (rtWorldPicking) ImGui::TextWrapped("Click a map surface. Esc cancels.");
    if (!rtWorldLooks.empty() && ImGui::BeginCombo("Edited materials", rtWorldSelected.empty() ? "Select a material" : rtWorldSelected.c_str())) {
        for (const auto& [name, _] : rtWorldLooks)
            if (ImGui::Selectable(name.c_str(), name == rtWorldSelected)) { rtWorldSelected = name; rtWorldPickedMesh.reset(); }
        ImGui::EndCombo();
    }
    if (!rtWorldSelected.empty()) {
        const auto mesh = rtWorldPickedMesh.lock();
        const auto* range = mesh ? &mesh->materialRanges[rtWorldPickedRange] : nullptr;
        if (range && ImGui::BeginCombo("Apply to", rtWorldScope == 0 ? "This part" :
                                      rtWorldScope == 1 && !range->part.empty() ? "Same part on matching models" : "Shared material")) {
            constexpr const char* scopes[]{"This part", "Same part on matching models", "Shared material"};
            for (int i = 0; i < 3; ++i) {
                if (i == 1 && range->part.empty()) continue;
                if (ImGui::Selectable(scopes[i], rtWorldScope == i)) {
                    rtWorldScope = i;
                    rtWorldSelected = RtWorldSelectionKey(*mesh, *range);
                }
            }
            ImGui::EndCombo();
        }
        if (range && ImGui::Button("Highlight selection")) rtSurfaceMarkedUntil = GetTickCount64() + 3000;
        ImGui::PushID(rtWorldSelected.c_str());
        ImGui::TextWrapped("%.*s", static_cast<int>(rtWorldSelected.find('#') == std::string::npos ? rtWorldSelected.size() : rtWorldSelected.find('#')), rtWorldSelected.c_str());
        const auto part = rtWorldSelected.find('#');

        const auto* existing = FindRtWorldLook(rtWorldSelected);
        const auto* inherited = part == std::string::npos ? nullptr : FindRtWorldLook(rtWorldSelected.substr(0, part));
        if (range && rtWorldScope == 0 && !range->part.empty())
            if (const auto* matching = FindRtWorldLook(range->material + "#" + range->part)) inherited = matching;
        RtWorldLook look = existing ? *existing : inherited ? *inherited : RtWorldLook{};
        bool changed = false;
        auto automatic = [&](const char* label, float& value, float start, float lo, float hi) {
            ImGui::PushID(label);
            bool overrideValue = value >= 0;
            if (ImGui::Checkbox("##override", &overrideValue)) { value = overrideValue ? start : -1.f; changed = true; }
            ImGui::SetItemTooltip("Enable a manual value. Clear to use the map material.");
            ImGui::SameLine();
            ImGui::BeginDisabled(!overrideValue);
            float shown = overrideValue ? value : start;
            if (ImGui::SliderFloat(label, &shown, lo, hi, overrideValue ? "%.2f" : "Auto", ImGuiSliderFlags_AlwaysClamp) && overrideValue) {
                value = shown;
                changed = true;
            }
            ImGui::EndDisabled();
            ImGui::PopID();
        };
        automatic("Metallic", look.metallic, 0, 0, 1);
        automatic("Roughness", look.roughness, 0.3f, 0.03f, 1);
        automatic("IOR", look.ior, 1.5f, 1, 30);
        ImGui::SetItemTooltip("Index of refraction controls the strength of surface reflections.");
        if ((range && !RtIsDecal(*range)) || look.opacity >= 0 ||
            rtWorldSelected.substr(0, part).find("glass") != std::string::npos) {
            automatic("Transparent glass", look.opacity, 0.12f, 0, 1);
            ImGui::SetItemTooltip("Tick to make this surface real see-through glass: you see the room behind it, and light and reflections pass through.\n"
                                  "The slider is how much the glass covers (0 clear, 1 opaque). Use IOR for how strongly it reflects.\n"
                                  "Turning it on or off rebuilds the ray-traced scene: a few seconds.");
        }
        automatic("Glow", look.emission, 1, 0, 32);
        ImGui::BeginDisabled(look.emission < 0);
        changed |= ImGui::ColorEdit3("Emission color", &look.colour.x);
        ImGui::EndDisabled();
        changed |= ImGui::SliderFloat("Light cast", &look.cast, 0, 8, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SetItemTooltip("Controls the light the surface casts. Set to zero to keep the visible glow without lighting nearby surfaces.");
        if (existing && ImGui::Button("Reset override"))
            rtWorldSavePending |= SetRtWorldLook(rtWorldSelected, nullptr);
        else if (changed)
            rtWorldSavePending |= SetRtWorldLook(rtWorldSelected, &look);
        ImGui::PopID();
    }
    if (rtWorldSavePending && !ImGui::IsAnyItemActive()) {
        rtWorldSavePending = false;
        rtWorldMessage = SaveRtWorldLooks() ? "" : "Could not save map material overrides.";
    }
    if (!rtWorldMessage.empty()) ImGui::TextWrapped("%s", rtWorldMessage.c_str());
}