// Drive the production panel. The OS picker, captured recipe and game services supply known states.
#include <imgui.h>
#include <imgui_internal.h>
#include <cassert>
#include <cfloat>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <iostream>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
    std::optional<std::filesystem::path> picked;
    std::vector<std::size_t> starts;
    bool refuse = false;
    bool sceneOriginal = true;
    int revisionsRead = 0;
    std::string errorLog;
    std::map<std::string, ImVec2> centers;
}

namespace IWXMVM::Types {
    struct DemoInfo { std::string name, path; uint32_t gameTick, endTick; };
}
namespace IWXMVM::Components {
#include "settings.inc"
    struct TakeRecipe {
        std::string filmName = "Cargo", sceneRevision = "original";
        int camera = 0;
        Resolution actualRender{3840,2160};
        CaptureSettings settings{};
        static TakeRecipe Read(const std::filesystem::path& path) {
            if (path == "broken") throw std::runtime_error("Invalid take");
            TakeRecipe take;
            take.settings.startTick=100; take.settings.endTick=3200;
            take.settings.framerate=30; take.settings.resolution={1920,1080};
            take.settings.passes={{PassType::Default,VisibleElements::Everything},
                                  {PassType::Depth,VisibleElements::Everything},
                                  {PassType::Depth,VisibleElements::Everything}};
            return take;
        }
        std::size_t StreamCount() const {return settings.passes.size();}
        std::string StreamName(std::size_t i) const {return GetPassName(settings.passes.at(i));}
        bool MatchesFilm(const std::filesystem::path& path,uint32_t end) const {return path=="cargo.demo" && end==4000;}
        static std::string CurrentSceneRevision() {++revisionsRead;return sceneOriginal?"original":"edited";}
    };
    struct CaptureManager {
        CaptureSettings settings{};
        std::filesystem::path GetLastTakeRecipe() const {return "latest";}
        std::optional<std::string> GetTakeStreamBlockReason(const TakeRecipe&,std::size_t) const {return {};}
        void StartTakeStream(const TakeRecipe&,std::size_t stream) {
            if (refuse) throw std::runtime_error("Clock changed");
            starts.push_back(stream);
        }
        CaptureSettings& GetCaptureSettings(){return settings;}
        Resolution GetGameResolution(){return {1920,1080};}
        std::string_view GetVideoCodecLabel(VideoCodec){return "ProRes";}
        std::string_view GetOutputFormatLabel(OutputFormat){return "Video";}
    };
    struct CameraManager {
        static CameraManager& Get(){static CameraManager manager; return manager;}
        std::string_view GetCameraModeLabel(int){return "Dolly";}
    };
}
namespace IWXMVM::UI {
    struct CaptureMenu {
        std::optional<int> preview=2;
        std::optional<int> GetDisplayPassIndex() const{return preview;}
        void ResetPassPreview(){preview.reset();}
    };
    struct PreferencesConfiguration {
        std::filesystem::path captureOutputDirectory;
        static PreferencesConfiguration& Get(){static PreferencesConfiguration prefs;return prefs;}
    };
    namespace PathUtils {
        std::optional<std::filesystem::path> OpenFileDialogWide(bool, unsigned, const wchar_t*, const wchar_t*,
                                                                const std::filesystem::path&) {return picked;}
    }
    namespace Toasts { std::string FormatTime(uint32_t tick){return std::to_string(tick);} }
    enum { OFN_EXPLORER=1, OFN_FILEMUSTEXIST=2, OFN_PATHMUSTEXIST=4, OFN_NOCHANGEDIR=8 };
#define LOG_ERROR(fmt, value) errorLog=value
#include "panel.inc"
}

void ImGuiTestEngineHook_ItemAdd(ImGuiContext* ctx, ImGuiID id, const ImRect& box, const ImGuiLastItemData*) {
    if (ctx->CurrentWindow && !ctx->CurrentWindow->IDStack.empty() && id == ctx->CurrentWindow->GetID("##savedTakeStream"))
        centers["##savedTakeStream"] = box.GetCenter();
}
void ImGuiTestEngineHook_ItemInfo(ImGuiContext* ctx, ImGuiID, const char* label, ImGuiItemStatusFlags) {
    if (label) centers[label] = ctx->LastItemData.Rect.GetCenter();
}
void ImGuiTestEngineHook_Log(ImGuiContext*, const char*, ...) {}
const char* ImGuiTestEngine_FindItemDebugLabel(ImGuiContext*, ImGuiID) {return "";}

int main() {
    using namespace IWXMVM;
    ImGui::CreateContext();
    auto& io=ImGui::GetIO();
    io.DisplaySize={980,720}; io.IniFilename=nullptr;
    unsigned char* pixels; int w,h;
    io.Fonts->GetTexDataAsRGBA32(&pixels,&w,&h);
    ImGui::GetCurrentContext()->TestEngineHookItems=true;
    UI::CaptureMenu menu;
    Components::CaptureManager manager;
    Types::DemoInfo demo{"Cargo","cargo.demo",120,4000};
    const auto draw=[&] {
        centers.clear();
        ImGui::NewFrame();
        ImGui::SetNextWindowSize({520,670});
        ImGui::Begin("Record");
        UI::DrawSavedTake(menu,manager,demo);
        ImGui::End();
        ImGui::Render();
    };
    const auto click=[&](const char* label) {
        if (!centers.contains(label)) {
            std::cerr << "Missing ImGui item " << label << ". Visible items:";
            for (const auto& [key, pos] : centers) std::cerr << " [" << key << "]";
            std::cerr << "\n";
        }
        const auto pos=centers.at(label);
        io.AddMousePosEvent(pos.x,pos.y); draw();
        io.AddMouseButtonEvent(0,true); draw();
        io.AddMouseButtonEvent(0,false); draw();
        draw();
    };
    draw(); draw();
    click("Last take");
    assert(revisionsRead==1);
    click("Compare Record settings");
    click("##savedTakeStream");
    click("3  Depth");
    click("Re-record selected stream");
    assert((starts==std::vector<std::size_t>{2}) && !menu.preview && revisionsRead==1);
    sceneOriginal=false;
    click("Check scene edits");
    assert(revisionsRead==2);
    picked.reset(); click("Open take...");
    click("Re-record selected stream");
    assert(starts.size()==2 && starts.back()==2);
    refuse=true; click("Re-record selected stream");
    assert(starts.size()==2 && errorLog=="Clock changed");
    refuse=false; demo.path="another.demo"; click("Check scene edits");
    click("Re-record selected stream");
    assert(starts.size()==2);
    demo.path="cargo.demo"; click("Check scene edits");
    click("Re-record selected stream");
    assert(starts.size()==3);
    picked="broken"; click("Open take...");
    assert(errorLog=="Invalid take" && !centers.contains("Re-record selected stream"));
    ImGui::DestroyContext();
    std::cout << "Passed real ImGui saved-take selection, duplicate stream identity, cancellation, invalid input, "
                 "scene-revision checks, wrong-film guard and launch failure recovery.\n";
}
