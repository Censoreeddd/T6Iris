// Plugin side of the external 64-bit DXR helper (rthelper.exe). Included from RtDenoise.inl.
// Why a separate program: the game is a 32-bit process and 32-bit processes get no DXR from the driver.
//   plugin -> helper: named shared memory "Local\BO2RT_Shared" (camera + lighting numbers, frame counter)
//   helper -> plugin: two shared RGBA16F textures "Local\BO2RT_Light0/1" (rgb = light, a = forward distance of the hit),
//                     written by the helper, read here. doneFrame / doneIndex / doneCam tell which one is complete and
//                     which camera it was traced from, so the light can be reprojected into the current frame.
// When the helper is not running (or sizes differ) rtHelperActive stays false and the in-game D3D11 tracer is used.
struct RtShared {
    std::uint32_t magic, version, frameId, doneFrame, doneIndex, width, height, heartbeat;
    std::uint32_t pluginPid, texHandle[2], pad;   // plugin: its process id; helper: the two texture handles duplicated into that process
    float cam[16];      // plugin: eye.xyz,width | fwd.xyz,tanX | left.xyz,tanY | up.xyz,height (same as LabConstants)
    float doneCam[16];  // helper: the cam[] its latest finished texture was traced from
    float sun[4];       // dir.xyz toward the sun, strength
    float sunColor[4];  // rgb, sun angular radius (degrees)
    float sky[4];       // rgb, intensity
    float misc[4];      // gi rays, sun rays, bounce, 0
    float envp[8];      // lighting environment: mode (0 none), rotation (rad), scale, tint r g b, version, 0
    std::uint16_t env[RT_ENV_LOW_W * RT_ENV_LOW_H * 4];   // 64 x 32 linear RGBA16F equirect copy of the environment (Sky Replace mapping)
    float fog[4];       // volumetric fog: density (0 off), brightness, anisotropy, farthest distance
    float fogMore[16];  // colour + sun share | lamp share, ambient share, base height, height falloff | noise amount, size, wind, seconds | change mark, lights per surface, the editor's lights in the air
    std::uint32_t pathMode; float pathExposure, pathGlow; std::uint32_t doneMode;   // plugin: draw the whole picture (path tracing); helper: what the finished texture holds
    std::uint32_t fxCount, fxPad[3]; float fxLights[16][8];   // effect lights of this frame: position, disk area | colour, range
    std::uint32_t sceneLightCount, sceneLightPad[3];
    float sceneLights[8][12];   // position/range, axis/outer cone, linear colour/inner cone
    float cloud[8];   // clouds: cover, altitude (world z), 1/size, opacity | wind offset x, y, on (1), probe light keep (0: the helper default 0.93)
    float skySh[16];  // the environment copy as L1 spherical harmonics (panorama frame): L0 rgb, valid | L1 x rgb | L1 y rgb | L1 z rgb (helper.hlsl SKY_ENTRY)
};
// This frame's effect lights (explosions, muzzle flashes, fire, sparks), filled by FxLights.inl before the helper is asked
// for the frame. range > 0: one of the game's own effect lights; else a glowing patch of the effect picture with its area.
constexpr int FX_MAX_LIGHTS = 16;
struct FxLamp { glm::vec3 at{0}; float area = 0; glm::vec3 colour{0}; float range = 0; };
std::vector<FxLamp> rtFxLamps;
bool rtHelperPath = false;   // the helper's newest texture is a finished path-traced picture
HANDLE rtShMap = nullptr; RtShared* rtSh = nullptr;
ID3D11Texture2D* rtHelperTex[2] = {}; ID3D11ShaderResourceView* rtHelperSRV[2] = {};
ID3D11Buffer* rtHelperCb = nullptr;
// The players' light, smoothed in time (v714; v713 faded between two copies of the last traces). The light on a player depends on which camera
// the helper traced from (v714 takes the worst of that out of the helper), and the traces come only about 8 times a second in a big scene: the
// light on them changed in a step every time one arrived, and while the camera moved it kept changing from trace to trace. The plugin keeps a
// smoothed copy of what the players' look-up reads (the light: rows 0..h, and the marker band: rows h..2h, written by the helper at 2h..3h) and
// every frame mixes a little of the newest trace into it. A new trace has its own camera: the smoothed light is carried over to it by world
// position (the hit distance in the light's alpha), so it stays on the same part of the player.
ID3D11Texture2D* rtActTex[2] = {}; ID3D11ShaderResourceView* rtActSRV[2] = {}; ID3D11RenderTargetView* rtActRTV[2] = {};
UINT rtActW = 0, rtActH = 0; ULONGLONG rtActRetryAt = 0;
int rtActNewest = -1;                                // which texture holds the smoothed light as the last frame left it (-1: none yet)
std::uint32_t rtActDone = 0;                         // the helper frame of the newest trace the smoothing has seen
float rtActCam[16] = {}, rtActPendingCam[16] = {};   // the camera the smoothed light is in, and the newest trace's (the pass of this frame moves it there)
bool rtActHistory = false;                           // the smoothed texture holds earlier light, not only the newest trace
float rtActBlend = 1.0f;                             // this frame: how much of the newest trace joins (1: none of the earlier light stays)
bool rtActSame = true;                               // this frame: the newest trace's camera is the one the smoothed light is in
bool rtActUse = false;                               // this frame: the final pass reads the smoothed light (the pass runs in RunRtDenoise)
ID3D11PixelShader* rtActPS = nullptr; bool rtActPSFailed = false;
std::uint32_t rtActArrivals = 0, rtActSmoothFrames = 0, rtActFrames = 0;   // for the log: traces that arrived, frames smoothed, frames in all
ID3D11PixelShader* rtHelperPS = nullptr; std::string rtHelperShaderFor;
bool rtHelperActive = false; ID3D11ShaderResourceView* rtHelperCurrent = nullptr;
std::uint32_t rtHelperLastBeat = 0; ULONGLONG rtHelperBeatTick = 0, rtHelperRetry = 0;
bool rtHelperLogged = false;
HANDLE rtHelperProcess = nullptr;   // the helper this plugin started, kept to notice when it quits (null: it was closed on purpose, or has been reported)
ULONGLONG rtHelperStartedAt = 0; bool rtHelperSlowLogged = false;   // when it was started; whether "not connected after a minute" has been logged
std::string rtHelperProblem;        // why it is not running: the end of its own log (helper.out.txt); shown in the panel
bool rtHelperRestart = false;       // the panel's "start again": launch it on the map that is already exported
float rtHelperGpuMs = 0, rtHelperRate = 0;   // what the helper last said of itself (its log, every 2 s): GPU ms for each trace, traces a second
ULONGLONG rtHelperStatsAt = 0, rtHelperStatsLoggedAt = 0;
// How even the game's frames were, and how old the helper's light was when they used it (v712): for the game's log, every 30 s (RtHelperReadStats).
LARGE_INTEGER rtPaceLast{}; double rtPaceSum = 0, rtPaceMax = 0, rtPaceJitter = 0, rtPaceLastMs = 0; std::uint32_t rtPaceCount = 0, rtPaceBins[64] = {};
std::uint64_t rtAgeSum = 0; std::uint32_t rtAgeMax = 0, rtAgeCount = 0;
// Frames of this plugin that read one of the helper's two light textures and that the GPU has not got past yet (RtHelperReadsClose / Poll).
struct RtReadFrame { ID3D11Query* query = nullptr; std::uint32_t slot = 0; std::uint16_t token = 0; ULONGLONG at = 0; };
constexpr int RT_READ_FRAMES = 8;
RtReadFrame rtReadFrames[RT_READ_FRAMES]; int rtReadFirst = 0, rtReadCount = 0;   // a ring, the oldest first
int rtReadOpen = -1; std::uint16_t rtReadOpenToken = 0;                           // the lab frame being drawn: the texture it reads (-1: none) and its count
std::uint16_t rtReadIssued[2] = {}, rtReadDone[2] = {};                           // per texture: frames that read it, frames the GPU has got past
double rtReadLagSum = 0; float rtReadLagMax = 0; std::uint32_t rtReadLagCount = 0, rtReadDeepest = 0;   // for the log

#include "RtActors.inl"
#include "RtEmitters.inl"
#include "RtTextureExport.inl"

// Posed actor triangles for the helper's dynamic acceleration structure, in shared memory "Local\BO2RT_Actors" (seqlock: seq odd = being written).
struct ActorShared { std::uint32_t seq, vertexCount, frame, actors; float verts[1]; };
constexpr std::size_t RT_ACTOR_MAX_VERTS = 1200000;   // 400k triangles, about 30 actors; the helper's MAXV is the same
HANDLE rtActMap = nullptr; ActorShared* rtAct = nullptr;
HANDLE rtActNormalMap = nullptr; std::uint32_t* rtActNormals = nullptr;   // one smooth normal per vertex ("Local\BO2RT_ActorNormals")
void RtActorsPublish()
{
    if (!rtSettings.actors) return;
    if (!rtAct) {
        rtActMap = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, static_cast<DWORD>(16 + RT_ACTOR_MAX_VERTS * 12), L"Local\\BO2RT_Actors");
        if (!rtActMap) return;
        rtAct = static_cast<ActorShared*>(MapViewOfFile(rtActMap, FILE_MAP_ALL_ACCESS, 0, 0, 16 + RT_ACTOR_MAX_VERTS * 12));
        if (!rtAct) { CloseHandle(rtActMap); rtActMap = nullptr; return; }
        rtAct->seq = 0; rtAct->vertexCount = 0; rtAct->frame = 0; rtAct->actors = 0;
    }
    if (!rtActNormals) {
        if (!rtActNormalMap) rtActNormalMap = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, static_cast<DWORD>(RT_ACTOR_MAX_VERTS * 8), L"Local\\BO2RT_ActorNormals");   // normals, then colours
        if (rtActNormalMap) rtActNormals = static_cast<std::uint32_t*>(MapViewOfFile(rtActNormalMap, FILE_MAP_ALL_ACCESS, 0, 0, RT_ACTOR_MAX_VERTS * 8));
    }
    // The actors are captured every frame the renderer was given some, playing or paused, from those very objects:
    // measured on the nightclub, that pose is the one in the picture. (An earlier rule kept the held pose while the camera
    // moved over a paused demo; actors coming into view then had stale poses and flipped between two ways of shading.)
    LARGE_INTEGER t0, t1, freq; QueryPerformanceFrequency(&freq); QueryPerformanceCounter(&t0);
    static RtActorFrame captured, next;
    if (!RtActors::captureAll(captured, RT_ACTOR_MAX_VERTS * 3)) return;
    if (rtSettings.actorDelay) {   // for comparison only: the capture before
        std::swap(rtActorFrame, next); std::swap(next, captured);
        if (rtActorFrame.positions.empty()) rtActorFrame = next;
    } else std::swap(rtActorFrame, captured);
    ++rtActorStamp;
    std::size_t vertices = 0;
    rtAct->seq = rtAct->seq + 1; MemoryBarrier();
    for (const auto& d : rtActorFrame.draws) {
        const auto* look = RtActorLookOf(d.slot);
        // Thin glass belongs to the transmission layer. Opaque DXR triangles would block what it transmits.
        if (d.nativePane || d.overlay || RtActorPaneOverride(d, look) || d.count > RT_ACTOR_MAX_VERTS - vertices) continue;
        std::memcpy(rtAct->verts + vertices * 3, rtActorFrame.positions.data() + d.first * 3, d.count * 12);
        if (rtActNormals) {
            float factor[3]{1.0f, 1.0f, 1.0f};
            if (look)
                for (int k = 0; k < 3; ++k) factor[k] = std::pow(std::max(look->tint[k] * look->brightness, 0.0f), 1.0f / 2.2f);
            for (std::size_t i = 0; i < d.count; ++i) {
                const auto source = d.first + i;
                const auto colour = rtActorFrame.colours[source];
                std::uint32_t tinted = 0;
                for (int k = 0; k < 3; ++k) tinted |= static_cast<std::uint32_t>(std::min(((colour >> (8 * k)) & 255u) * factor[k], 255.0f)) << (8 * k);
                rtActNormals[vertices + i] = rtActorFrame.vertices[source].normal;
                rtActNormals[RT_ACTOR_MAX_VERTS + vertices + i] = tinted;
            }
        }
        vertices += d.count;
    }
    rtAct->vertexCount = static_cast<std::uint32_t>(vertices); rtAct->actors = rtActorFrame.actors;
    // (v712) the number the frame will have when RtHelperUpdate publishes its camera a few ms from now, bit 31 set: the helper takes the camera of the frame the players belong to
    rtAct->frame = 0x80000000u | ((rtSh ? rtSh->frameId : 0u) + 1u);
    MemoryBarrier(); rtAct->seq = rtAct->seq + 1;
    QueryPerformanceCounter(&t1);
    static double sumMs = 0; static unsigned frames = 0;
    sumMs += double(t1.QuadPart - t0.QuadPart) * 1000.0 / double(freq.QuadPart);
    if (++frames >= 120) { LOG_INFO("Actor capture: {} actors, {} triangles, {} draws, {:.2f} ms per frame (average of {})", rtActorFrame.actors, rtActorFrame.positions.size() / 9, rtActorFrame.draws.size(), sumMs / frames, frames); sumMs = 0; frames = 0; }
}

// The helper is started by the plugin: when a map's ray-tracing scene exists, the map is exported for it (the export is
// tied to this run of the game) and rthelper.exe is launched on it, hidden. The folder is the Ray Tracing addon's
// (Plugins\T6iris\addons\rt), which the Addons tab installed and checked. A helper left over from an earlier run holds an older map
// and is closed first.
void RtHelperCloseOld()
{
    if (rtHelperProcess) { CloseHandle(rtHelperProcess); rtHelperProcess = nullptr; }   // closed on purpose: not a helper that quit by itself
    rtHelperProblem.clear(); rtHelperGpuMs = rtHelperRate = 0;
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W entry{}; entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry))
        if (_wcsicmp(entry.szExeFile, L"rthelper.exe") == 0)
            if (const HANDLE process = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, entry.th32ProcessID)) {
                TerminateProcess(process, 0); WaitForSingleObject(process, 3000); CloseHandle(process);
            }
    CloseHandle(snapshot);
}
void RtHelperAutoStart(UINT width, UINT height)
{
    static const void* exported = nullptr; static bool waiting = false; static std::uint64_t exportedGeneration = 0;
    if (!rtSettings.helper || !rtSettings.helperAutoStart || !rtBuiltFrom) return;
    if (rtHelperFolder.empty()) return;   // (the addon's folder, set once it is switched on: without the addon there is no helper)
    const std::filesystem::path folder(rtHelperFolder), soup = folder / "soup-nightclub", done = soup / "soup-matcolor.bin";
    std::error_code ec;
    if (std::exchange(rtHelperRestart, false) && exported == rtBuiltFrom.get() && exportedGeneration == rtSceneGeneration) { waiting = true; rtHelperProblem.clear(); }
    if (exported != rtBuiltFrom.get() || exportedGeneration != rtSceneGeneration) {   // a new map, or surfaces made glass or solid again
        if (!std::filesystem::exists(folder / "rthelper.exe", ec)) { LOG_ERROR("RT helper: no rthelper.exe in {}", rtHelperFolder); rtHelperFolder.clear(); return; }
        RtHelperCloseOld();
        std::filesystem::remove(done, ec);
        rtExportSoupPath = soup.string(); exported = rtBuiltFrom.get(); exportedGeneration = rtSceneGeneration; waiting = true; rtHelperPhase = 1;
        LOG_INFO("RT helper: exporting the map for it");
        return;
    }
    if (!waiting || !std::filesystem::exists(done, ec) || !rtExportMaterialPath.empty()) return;
    waiting = false;
    SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
    const HANDLE out = CreateFileW((folder / "helper.out.txt").c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                                   &inherit, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    const HANDLE input = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                     &inherit, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    STARTUPINFOEXW start{};
    start.StartupInfo.cb = sizeof(STARTUPINFOW);
    DWORD flags = CREATE_NO_WINDOW;
    BOOL inheritLogs = FALSE;
    HANDLE handles[] = {input, out};
    SIZE_T attributeBytes = 0;
    std::vector<std::max_align_t> storage;
    if (out != INVALID_HANDLE_VALUE && input != INVALID_HANDLE_VALUE) {
        InitializeProcThreadAttributeList(nullptr, 1, 0, &attributeBytes);
        storage.resize((attributeBytes + sizeof(std::max_align_t) - 1) / sizeof(std::max_align_t));
        auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        if (attributeBytes && InitializeProcThreadAttributeList(attributes, 1, 0, &attributeBytes)) {
            start.lpAttributeList = attributes;
            // Redacted's sockets are inheritable. Limit inheritance to the redirected standard streams.
            if (UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                          handles, sizeof(handles), nullptr, nullptr)) {
                start.StartupInfo.cb = sizeof(start);
                start.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
                start.StartupInfo.hStdInput = input;
                start.StartupInfo.hStdOutput = start.StartupInfo.hStdError = out;
                flags |= EXTENDED_STARTUPINFO_PRESENT;
                inheritLogs = TRUE;
            }
        }
    }
    if (!inheritLogs)
        LOG_WARN("RT helper: could not redirect its log, launching without inherited handles");
    const auto executable = folder / "rthelper.exe";
    std::wstring command = L"\"" + executable.wstring() + L"\" \"" + soup.wstring() + L"\" " +
                           std::to_wstring(width) + L" " + std::to_wstring(height);
    PROCESS_INFORMATION info{};
    if (CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, inheritLogs, flags,
                       nullptr, folder.c_str(), &start.StartupInfo, &info)) {
        CloseHandle(info.hThread);
        if (rtHelperProcess) CloseHandle(rtHelperProcess);
        rtHelperProcess = info.hProcess; rtHelperProblem.clear();
        rtHelperStartedAt = GetTickCount64(); rtHelperSlowLogged = false;
        LOG_INFO("RT helper: started"); rtHelperPhase = 2;
    } else {
        LOG_ERROR("RT helper: could not start it ({})", GetLastError());
    }
    if (start.lpAttributeList) DeleteProcThreadAttributeList(start.lpAttributeList);
    if (input != INVALID_HANDLE_VALUE) CloseHandle(input);
    if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
}

// The last lines the helper wrote to its own log (helper.out.txt), joined with " | ".
std::string RtHelperLogTail(std::size_t count)
{
    std::vector<std::string> tail;
    std::ifstream log(std::filesystem::path(rtHelperFolder) / "helper.out.txt");
    for (std::string line; std::getline(log, line);) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.empty()) continue;
        tail.push_back(line);
        if (tail.size() > count) tail.erase(tail.begin());
    }
    std::string joined;
    for (const auto& line : tail) joined += (joined.empty() ? "" : " | ") + line;
    return joined;
}

// The helper writes "28.00 frames/s, GPU 30.29 ms, wall 34.30 ms per frame, ..." to its log every 2 seconds: the Performance
// panel shows the numbers, and the game's log keeps them (so a log alone tells what the helper cost).
void RtHelperReadStats(ULONGLONG now)
{
    if (now - rtHelperStatsAt < 2000) return;
    rtHelperStatsAt = now;
    std::ifstream log(std::filesystem::path(rtHelperFolder) / "helper.out.txt", std::ios::binary | std::ios::ate);
    if (!log) return;
    const auto size = static_cast<std::streamoff>(log.tellg());
    const auto from = std::max<std::streamoff>(0, size - 1200);
    log.seekg(from);
    std::string tail(static_cast<std::size_t>(size - from), '\0');
    if (!log.read(tail.data(), static_cast<std::streamsize>(tail.size()))) return;
    const auto at = tail.rfind(" frames/s, GPU ");
    if (at == std::string::npos) return;
    const auto lineStart = tail.rfind('\n', at);
    const char* line = tail.c_str() + (lineStart == std::string::npos ? 0 : lineStart + 1);
    char* end = nullptr;
    const float rate = std::strtof(line, &end);
    if (end == line) return;
    const char* gpu = std::strstr(end, "GPU ");
    if (!gpu) return;
    const float ms = std::strtof(gpu + 4, &end);
    if (end == gpu + 4) return;
    rtHelperRate = rate; rtHelperGpuMs = ms;
    if (now - rtHelperStatsLoggedAt >= 30000) {
        rtHelperStatsLoggedAt = now;
        LOG_INFO("RT helper: {:.1f} traces a second, {:.2f} ms of the GPU for each (limit {}, share {})", rate, ms,
                 rtSettings.frameLock || rtSettings.pathTrace || rtSettings.helperRate <= 0 ? std::string("none") : std::format("{} a second", rtSettings.helperRate),
                 rtSettings.frameLock || rtSettings.pathTrace || rtSettings.helperShare >= 100 ? std::string("none") : std::format("{} %", rtSettings.helperShare));
        if (rtPaceCount > 10) {   // how even the game's frames were (the shimmer of the players' light followed the video card's load), and how old the light was
            std::uint32_t seen = 0, p95 = 0; const std::uint32_t want = rtPaceCount * 95 / 100;
            for (std::uint32_t b = 0; b < 64; ++b) { seen += rtPaceBins[b]; if (seen >= want) { p95 = b + 1; break; } }
            LOG_INFO("RT helper: the game's frames took {:.1f} ms on average ({:.0f} a second), 95% of them under {} ms, the slowest {:.0f} ms, {:.1f} ms more or less than the frame before; the helper's light was {:.1f} frames old when they used it (oldest {})",
                     rtPaceSum / rtPaceCount, 1000.0 * rtPaceCount / std::max(rtPaceSum, 1.0), p95, rtPaceMax, rtPaceJitter / rtPaceCount,
                     rtAgeCount ? static_cast<double>(rtAgeSum) / rtAgeCount : 0.0, rtAgeMax);
        }
        rtPaceSum = 0; rtPaceMax = 0; rtPaceJitter = 0; rtPaceCount = 0; std::fill(std::begin(rtPaceBins), std::end(rtPaceBins), 0u); rtAgeSum = 0; rtAgeMax = 0; rtAgeCount = 0;
        if (rtActFrames > 10)   // the smoothing of the players' light over time (v714): how often it ran, how often a new trace came
            LOG_INFO("RT helper: the players' light was smoothed over time on {} of {} frames ({} traces arrived, one every {:.1f} frames; time constant {:.2f} s{})",
                     rtActSmoothFrames, rtActFrames, rtActArrivals, rtActArrivals ? static_cast<double>(rtActFrames) / rtActArrivals : 0.0, rtSettings.actorSmooth,
                     rtActPSFailed ? "; the pass did not compile, the helper's newest texture alone" : (rtSettings.actorBlend && rtSettings.actorSmooth > 0.001f ? "" : "; off"));
        rtActSmoothFrames = 0; rtActFrames = 0; rtActArrivals = 0;
        // how long this GPU took to get past a frame's reads of the light textures, and what the helper did about waiting for it (its own line)
        const auto waited = tail.find("reads waited", at);
        LOG_INFO("RT helper: the GPU finished a frame's reads of the light textures {:.1f} ms after it queued them on average (worst {:.0f} ms, up to {} frames queued); helper {}",
                 rtReadLagCount ? rtReadLagSum / rtReadLagCount : 0.0, rtReadLagMax, rtReadDeepest,
                 waited == std::string::npos ? std::string("(no wait numbers: an older helper)") : tail.substr(waited, tail.find('\n', waited) - waited));
        rtReadLagSum = 0; rtReadLagMax = 0; rtReadLagCount = 0; rtReadDeepest = 0;
    }
}

// The helper rewrites a light texture two traces after it published it, and the two textures have no lock. This plugin's frames wait
// in the GPU's queue for a while before they run, so such a frame could read a texture that holds a newer trace than the camera it
// reprojects with. So both sides count: every lab frame that reads texture N adds one to the low half of sceneLightPad[N]; the high half
// holds the frames this GPU has got past (an event query closes each frame). The helper waits for the halves to meet before it writes
// the texture again (helper.cpp), for 45 ms at most. Only this thread writes these words.
void RtHelperReadsPublish(std::uint32_t slot)
{
    if (!rtSh || slot > 1) return;
    InterlockedExchange(reinterpret_cast<volatile LONG*>(&rtSh->sceneLightPad[slot]),
                        static_cast<LONG>(static_cast<std::uint32_t>(rtReadIssued[slot]) |
                                          (static_cast<std::uint32_t>(rtSettings.helperSync ? rtReadDone[slot] : rtReadIssued[slot]) << 16)));   // (off: never behind)
}

// The lab frame has queued everything that reads the light texture: from here the GPU tells when it is through with them.
void RtHelperReadsClose()
{
    if (rtReadOpen < 0) return;
    const std::uint32_t slot = static_cast<std::uint32_t>(rtReadOpen);
    rtReadOpen = -1;
    RtReadFrame* f = nullptr;
    if (rtReadCount < RT_READ_FRAMES) {
        f = &rtReadFrames[(rtReadFirst + rtReadCount) % RT_READ_FRAMES];
        if (!f->query) { const D3D11_QUERY_DESC qd{D3D11_QUERY_EVENT, 0}; if (FAILED(device->CreateQuery(&qd, &f->query))) f->query = nullptr; }
    }
    if (!f || !f->query) {   // cannot follow this frame: count it as finished, the helper must not wait for something that never reports
        rtReadDone[slot] = rtReadOpenToken; RtHelperReadsPublish(slot);
        return;
    }
    context->End(f->query);
    f->slot = slot; f->token = rtReadOpenToken; f->at = GetTickCount64();
    ++rtReadCount;
    rtReadDeepest = std::max<std::uint32_t>(rtReadDeepest, static_cast<std::uint32_t>(rtReadCount));
}

// Every frame: tells the helper which of the frames queued so far the GPU has finished (they finish in the order they were queued).
void RtHelperReadsPoll()
{
    const ULONGLONG now = GetTickCount64();
    while (rtReadCount > 0) {
        RtReadFrame& f = rtReadFrames[rtReadFirst];
        BOOL finished = FALSE;
        const HRESULT hr = context->GetData(f.query, &finished, sizeof(finished), D3D11_ASYNC_GETDATA_DONOTFLUSH);
        if (hr == S_FALSE || (hr == S_OK && !finished)) break;   // not yet (any other answer is a lost device: nothing reads the texture any more)
        const float lag = static_cast<float>(now - f.at);
        rtReadLagSum += lag; rtReadLagMax = std::max(rtReadLagMax, lag); ++rtReadLagCount;
        if (static_cast<std::int16_t>(static_cast<std::uint16_t>(f.token - rtReadDone[f.slot])) > 0) { rtReadDone[f.slot] = f.token; RtHelperReadsPublish(f.slot); }
        rtReadFirst = (rtReadFirst + 1) % RT_READ_FRAMES; --rtReadCount;
    }
}

// The helper this plugin started has quit by itself (it was not closed on purpose): its own log ends with the reason.
// Without this the panel kept saying "Starting the DXR helper" for as long as the game ran.
void RtHelperQuit()
{
    DWORD code = 0; GetExitCodeProcess(rtHelperProcess, &code);
    CloseHandle(rtHelperProcess); rtHelperProcess = nullptr; rtHelperGpuMs = rtHelperRate = 0;
    const auto last = RtHelperLogTail(2);
    rtHelperProblem = std::format("exit code 0x{:X}: {}", code, last.empty() ? std::string("it wrote no message") : last);
    LOG_ERROR("RT helper: it quit ({}). Plugins\\T6iris\\addons\\rt\\helper.out.txt has all of what it said", rtHelperProblem);
    rtHelperPhase = 0;
}

// The smoothing of the players' light (v714): one full-screen pass a frame that writes the next smoothed texture (rows 0..h: light rgb and the hit
// distance, rows h..2h: the marker band) from the one the frame before left and the helper's newest trace. Where a trace hit a player the two are
// mixed (`hFade.x` of the trace, the rest of the earlier light, found again at the same world position); everywhere else the trace is copied. The
// layout of `Helper` is the final pass's (b4); the old camera sits where the final pass keeps the camera of the trace before.
constexpr char RT_ACTOR_SMOOTH_SHADER[] = R"HLSL(
cbuffer Helper : register(b4) {
    float4 hEye; float4 hFwd; float4 hLeft; float4 hUp; float4 hFlags;   // the newest trace's camera (eye.w = width, fwd.w = tanX, left.w = tanY, up.w = height)
    float4 hOldEye; float4 hOldFwd; float4 hOldLeft; float4 hOldUp;     // the camera the smoothed light is in
    float4 hFade;   // x: how much of the newest trace joins, y: 1 when the smoothed light holds earlier frames, w: 1 when both cameras are the same
};
Texture2D<float4> smoothedBefore : register(t0);   // the smoothed light the frame before left
Texture2D<float4> helperTrace : register(t1);      // the helper's newest texture: light rows 0..h, marker band rows 2h..3h
float4 actorSmoothPS(float4 position : SV_Position) : SV_Target {
    int2 px=int2(position.xy);
    int2 size=int2(hEye.w+0.5,hUp.w+0.5);
    bool markerRow=px.y>=size.y;
    int2 at=int2(px.x,markerRow ? px.y-size.y : px.y);
    float4 light=helperTrace.Load(int3(at,0));
    float4 mark=helperTrace.Load(int3(at.x,at.y+2*size.y,0));
    float4 own=markerRow ? mark : light;
    // not a player, nothing hit, nothing earlier to keep: the trace as it is
    [branch] if(mark.w<1.5 || light.a<=0 || hFade.y<0.5 || hFade.x>=0.999) return own;
    float4 oldLight=float4(0,0,0,0), oldMark=float4(0,0,0,0); float weight=0;
    [branch] if(hFade.w>0.5) {   // the same camera: the same texel
        float4 l=smoothedBefore.Load(int3(at,0)), m=smoothedBefore.Load(int3(at.x,at.y+size.y,0));
        if(l.a>0 && m.w>=1.5 && abs(l.a-light.a)<max(2.0,light.a*0.02)) { oldLight=l; oldMark=m; weight=1; }
    } else {   // a new trace, from another camera: where was this surface point in the earlier one?
        float2 uv=(float2(at)+0.5)/float2(size);
        float3 ray=hFwd.xyz-hLeft.xyz*((uv.x*2-1)*hFwd.w)+hUp.xyz*((1-uv.y*2)*hLeft.w);   // forward component 1: the hit distance is the forward distance
        float3 v=hEye.xyz+ray*light.a-hOldEye.xyz; float z=dot(v,hOldFwd.xyz);
        if(z>1) {
            float2 huv=float2(0.5-0.5*dot(v,hOldLeft.xyz)/(z*hOldFwd.w), 0.5-0.5*dot(v,hOldUp.xyz)/(z*hOldLeft.w));
            float2 spot=huv*float2(size)-0.5; int2 base=int2(floor(spot)); float2 f=spot-float2(base);
            float limit=max(2.0,z*0.02);
            [unroll] for(int k=0;k<4;k++) {
                int2 q=base+int2(k&1,k>>1);
                if(q.x<0 || q.y<0 || q.x>=size.x || q.y>=size.y) continue;
                float4 l=smoothedBefore.Load(int3(q,0)), m=smoothedBefore.Load(int3(q.x,q.y+size.y,0));
                float err=abs(l.a-z);
                if(l.a<=0 || m.w<1.5 || err>=limit) continue;
                float w=((k&1)!=0 ? f.x : 1-f.x)*((k>>1)!=0 ? f.y : 1-f.y)*(1-smoothstep(0.4*limit,limit,err));
                oldLight+=l*w; oldMark+=m*w; weight+=w;
            }
            if(weight>1e-4) { oldLight/=weight; oldMark/=weight; }
        }
    }
    if(weight<=1e-4) return own;
    float keep=(1-hFade.x)*saturate(weight);   // what is only partly found again counts for less
    // (the light is clamped on the way in: a NaN or an infinity in it would stay in the smoothed copy for good, as each frame keeps most of the last)
    float3 fresh=min(max(light.rgb,float3(0,0,0)),float3(64,64,64)), kept=min(max(oldLight.rgb,float3(0,0,0)),float3(64,64,64));
    return markerRow ? float4(lerp(mark.xyz,oldMark.xyz,keep),lerp(mark.w,oldMark.w,keep))
                     : float4(lerp(fresh,kept,keep),light.a);
}
)HLSL";

// Two textures w x 2h (the smoothed light, one being written while the other is read) and the pass's shader. Made when the first trace arrives and again
// if the picture size changes. If there is no room, or the shader does not compile, the players are lit from the helper's own newest texture, as before v713.
bool RtActMakeSmooth(UINT w, UINT h)
{
    if (rtActPSFailed) return false;
    if (!rtActPS && !CompileRtPixel(RT_ACTOR_SMOOTH_SHADER, sizeof(RT_ACTOR_SMOOTH_SHADER) - 1, "ActorSmooth", "actorSmoothPS", &rtActPS)) {
        rtActPSFailed = true;
        LOG_WARN("RT helper: the pass that smooths the players' light did not compile; the players are lit from the helper's newest texture alone");
        return false;
    }
    if (rtActTex[0] && rtActTex[1] && rtActW == w && rtActH == h) return true;
    const ULONGLONG now = GetTickCount64();
    if (now < rtActRetryAt) return false;
    for (int i = 0; i < 2; ++i) { SafeRelease(rtActRTV[i]); SafeRelease(rtActSRV[i]); SafeRelease(rtActTex[i]); }
    rtActNewest = -1; rtActHistory = false; rtActUse = false; rtActW = rtActH = 0;
    D3D11_TEXTURE2D_DESC td{};
    td.Width = w; td.Height = h * 2; td.MipLevels = 1; td.ArraySize = 1; td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    for (int i = 0; i < 2; ++i) {
        if (FAILED(device->CreateTexture2D(&td, nullptr, &rtActTex[i])) || FAILED(device->CreateShaderResourceView(rtActTex[i], nullptr, &rtActSRV[i])) ||
            FAILED(device->CreateRenderTargetView(rtActTex[i], nullptr, &rtActRTV[i]))) {
            for (int j = 0; j < 2; ++j) { SafeRelease(rtActRTV[j]); SafeRelease(rtActSRV[j]); SafeRelease(rtActTex[j]); }
            rtActRetryAt = now + 10000;
            LOG_WARN("RT helper: no room for the smoothed light of the players ({}x{}); the players are lit from the helper's newest texture alone", w, h * 2);
            return false;
        }
    }
    rtActW = w; rtActH = h;
    LOG_INFO("RT helper: smoothed light of the players, 2 x {}x{} (one pass a frame mixes the newest trace into it)", w, h * 2);
    return true;
}

// The smoothing pass itself (step 2; RtHelperUpdate has written this frame's numbers into the constant buffer). Runs in RunRtDenoise's saved state,
// full-screen triangle vertex shader bound, before the raw light pass: reads last frame's smoothed texture and the helper's newest, writes the other one.
void RtActorSmoothPass(UINT w, UINT h)
{
    if (!rtActUse) return;
    if (!rtActPS || !rtHelperCb || !rtHelperCurrent || !rtActRTV[0] || !rtActRTV[1]) { rtActUse = false; return; }
    const int to = rtActNewest < 0 ? 0 : 1 - rtActNewest;
    ID3D11ShaderResourceView* inputs[2] = {rtActNewest >= 0 && rtActHistory ? rtActSRV[rtActNewest] : nullptr, rtHelperCurrent};
    const D3D11_VIEWPORT both{0, 0, static_cast<float>(w), static_cast<float>(h) * 2.0f, 0, 1}, one{0, 0, static_cast<float>(w), static_cast<float>(h), 0, 1};
    context->RSSetViewports(1, &both);
    context->PSSetShaderResources(0, 2, inputs);
    context->PSSetConstantBuffers(4, 1, &rtHelperCb);
    context->OMSetRenderTargets(1, &rtActRTV[to], nullptr);
    context->PSSetShader(rtActPS, nullptr, 0);
    context->Draw(3, 0);
    context->OMSetRenderTargets(0, nullptr, nullptr);
    ID3D11ShaderResourceView* none[2] = {};
    context->PSSetShaderResources(0, 2, none);
    context->RSSetViewports(1, &one);
    std::memcpy(rtActCam, rtActPendingCam, sizeof(rtActCam));   // the smoothed light is now in the newest trace's camera
    rtActNewest = to; rtActHistory = true;
}

// Called once per frame before RunRtDenoise.
// Publishes this frame's camera and numbers; picks the newest finished texture.
bool RtHelperUpdate(const LabConstants& c, UINT w, UINT h)
{
    rtHelperActive = false; rtHelperCurrent = nullptr; rtHelperPath = false; rtActUse = false;
    rtSettings.pathTrace = false;   // the helper has no path tracer in this version (helper.cpp, kPathTracing)
    RtHelperReadsClose(); RtHelperReadsPoll();   // last frame's reads: closed if its lab frame did not get to it, and those the GPU has got past
    if (!rtSettings.helper) return false;
    {   // the pace of the game's frames: the time from the last call to this one
        LARGE_INTEGER nowQ, freqQ; QueryPerformanceCounter(&nowQ); QueryPerformanceFrequency(&freqQ);
        if (rtPaceLast.QuadPart) {
            const double ms = static_cast<double>(nowQ.QuadPart - rtPaceLast.QuadPart) * 1000.0 / static_cast<double>(freqQ.QuadPart);
            if (ms < 1000.0) {   // (a pause or a loading screen is not a frame)
                rtPaceSum += ms; rtPaceMax = std::max(rtPaceMax, ms); ++rtPaceCount;
                if (rtPaceLastMs > 0) rtPaceJitter += std::fabs(ms - rtPaceLastMs);
                rtPaceLastMs = ms;
                ++rtPaceBins[std::min<std::size_t>(static_cast<std::size_t>(ms), 63)];
            } else rtPaceLastMs = 0;
        }
        rtPaceLast = nowQ;
    }
    if (rtHelperProcess && WaitForSingleObject(rtHelperProcess, 0) == WAIT_OBJECT_0) RtHelperQuit();
    else if (rtHelperProcess && rtHelperPhase == 2 && !rtHelperSlowLogged && GetTickCount64() - rtHelperStartedAt > 60000) {   // running, but silent: say so once, with its last words
        rtHelperSlowLogged = true;
        LOG_WARN("RT helper: not connected a minute after it started. Its last words: {}", RtHelperLogTail(3));
    }
    if (!rtHelperPS || rtHelperShaderFor != labShaderSource) {
        SafeRelease(rtHelperPS);
        if (!CompileRtPixel(labShaderSource.data(), labShaderSource.size(), "LabHelperLight", "psHelperLight", &rtHelperPS)) { rtSettings.helper = false; return false; }
        rtHelperShaderFor = labShaderSource;
    }
    if (!rtSh) {
        rtShMap = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(RtShared), L"Local\\BO2RT_Shared_v2");
        if (!rtShMap) return false;
        rtSh = static_cast<RtShared*>(MapViewOfFile(rtShMap, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(RtShared)));
        if (!rtSh) { CloseHandle(rtShMap); rtShMap = nullptr; return false; }
        rtSh->magic = 0x42325254; rtSh->version = 2;
        rtSh->texHandle[0] = rtSh->texHandle[1] = 0;   // a helper started earlier may still hold an old game's handles here
        rtSh->fxPad[0] = 0;
        rtSh->sceneLightPad[0] = rtSh->sceneLightPad[1] = 0;   // no frame of ours reads either texture yet (RtHelperReadsPublish)
        rtReadIssued[0] = rtReadIssued[1] = rtReadDone[0] = rtReadDone[1] = 0;
        MemoryBarrier();
        rtSh->pluginPid = GetCurrentProcessId();
    }
    rtSh->width = w; rtSh->height = h;
    const ULONGLONG now = GetTickCount64();
    if (rtSh->heartbeat != rtHelperLastBeat) { rtHelperLastBeat = rtSh->heartbeat; rtHelperBeatTick = now; }
    const bool alive = rtHelperBeatTick && now - rtHelperBeatTick < 2000;
    {   // The helper's result arrives a few frames late. Aim its camera where this one is heading and widen its view while
        // turning, so a pan does not reach surfaces it never traced. Everything reprojects with the camera it reports back.
        float cam[16]; std::memcpy(cam, &c.eye, sizeof(cam));
        static glm::vec3 lastEye(0), lastForward(1, 0, 0); static float turning = 0;
        const glm::vec3 eye(cam[0], cam[1], cam[2]), forward(cam[4], cam[5], cam[6]);
        const float turn = std::acos(std::clamp(glm::dot(forward, lastForward), -1.0f, 1.0f)), travel = glm::length(eye - lastEye);
        if (!rtSettings.frameLock && !rtSettings.pathTrace && turn < 0.6f && travel < 300.0f) {   // larger jumps are cuts: nothing to predict
            const float lead = static_cast<float>(std::clamp<std::uint32_t>(rtSh->frameId - rtSh->doneFrame, 1u, 4u));
            turning = std::max(turn, turning * 0.85f);
            const glm::vec3 aimed = eye + (eye - lastEye) * (lead * 0.7f);
            const glm::vec3 f = glm::normalize(forward + (forward - lastForward) * (lead * 0.7f));
            glm::vec3 left(cam[8], cam[9], cam[10]), up(cam[12], cam[13], cam[14]);
            left = glm::normalize(left - f * glm::dot(left, f)); up = glm::normalize(up - f * glm::dot(up, f) - left * glm::dot(up, left));
            const float widen = 1.04f + std::clamp(turning * lead * 1.2f, 0.0f, 0.34f);
            cam[0] = aimed.x; cam[1] = aimed.y; cam[2] = aimed.z; cam[4] = f.x; cam[5] = f.y; cam[6] = f.z;
            cam[8] = left.x; cam[9] = left.y; cam[10] = left.z; cam[12] = up.x; cam[13] = up.y; cam[14] = up.z;
            cam[7] *= widen; cam[11] *= widen;
        } else {
            turning=0;
            // The exact-frame wait can time out. Leave a fixed margin to reproject
            // the most recent result when a fast pan exposes the edge of the view.
            if (rtSettings.frameLock && !rtSettings.pathTrace) {
                cam[7]*=1.06f;
                cam[11]*=1.06f;
            }
        }
        lastEye = eye; lastForward = forward;
        std::memcpy(rtSh->cam, cam, sizeof(cam));
    }
    const auto& p = rtLastParams;
    rtSh->sun[0] = p.sun.x; rtSh->sun[1] = p.sun.y; rtSh->sun[2] = p.sun.z; rtSh->sun[3] = p.sun.w;
    rtSh->sunColor[0] = p.counts.y; rtSh->sunColor[1] = p.counts.z; rtSh->sunColor[2] = p.counts.w; rtSh->sunColor[3] = p.control.w;
    rtSh->sky[0] = p.sky.x; rtSh->sky[1] = p.sky.y; rtSh->sky[2] = p.sky.z; rtSh->sky[3] = p.sky.w;
    rtSh->misc[0] = p.fogp.y; rtSh->misc[1] = p.fogp.z; rtSh->misc[2] = p.fogp.w; rtSh->misc[3] = rtSettings.autoReflect > 0.001f ? 1.0f : 0.0f;   // 1: also trace the mirror reflections
    // particles are lit from the fog's volume: with the fog off it still has to be filled, with next to no density
    rtSh->fog[0] = std::max(rtSettings.fogEnabled ? rtSettings.fogDensity : 0.0f, rtSettings.keepEffects && rtSettings.particleLight > 0 ? 1e-7f : 0.0f); rtSh->fog[1] = rtSettings.fogBrightness; rtSh->fog[2] = rtSettings.fogAnisotropy; rtSh->fog[3] = rtSettings.fogDistance;
    {   // the rest of the fog controls; entry 12 changes whenever one of them does, so the smoothed history catches up at once
        const float lightsGlow = std::clamp(rtSettings.fogLights, 0.0f, RT_FOG_LIGHTS_MAX);   // (v727: whatever sets it, a request included, stays within the slider)
        // (v731) [3]: the sun's share of the light in the air is "Sun light" (Volumetric fog) plus "Sun shafts in fog" (Atmosphere), which only fed the old in-game fog before
        float more[16] = {rtSettings.fogColor[0], rtSettings.fogColor[1], rtSettings.fogColor[2], std::max(rtSettings.fogSunAmount, 0.0f) + std::max(rtSettings.fogSun, 0.0f),
            rtSettings.fogLamps, rtSettings.fogAmbient, rtSettings.fogHeight, rtSettings.fogFalloff,
            rtSettings.fogNoise, rtSettings.fogNoiseSize, rtSettings.fogWind, static_cast<float>(std::fmod(GetTickCount64() * 0.001, 3600.0)),
            0, rtSettings.localLights ? 1.0f : 0.0f, lightsGlow, 0};   // [13]: lights chosen per surface (helper.hlsl, lightsAt); [14]: the editor's own lights in the air (helper.hlsl, fogLightShare)
        float mark = rtSh->fog[0] * 7919.0f + rtSettings.fogDistance * 0.013f + rtSettings.fogBrightness + rtSettings.fogAnisotropy * 3.1f;
        for (int i = 0; i < 11; ++i) mark = std::fmod(mark * 1.618f + more[i], 1000.0f);
        mark = std::fmod(mark * 1.618f + lightsGlow, 1000.0f);
        more[12] = 1.0f + std::fabs(mark);
        std::memcpy(rtSh->fogMore, more, sizeof(more));
    }
    {   // the lighting environment (HDRI / Sky Replace image / learned sky): parameters every frame, the 64x32 pixels when they changed
        static std::uint32_t sentVersion = 0xffffffffu;
        rtSh->envp[0] = rtEnvironmentView ? static_cast<float>(rtEnvMode) : 0.0f; rtSh->envp[1] = rtEnvRotation; rtSh->envp[2] = rtEnvScale;
        rtSh->envp[3] = p.environment2.x; rtSh->envp[4] = p.environment2.y; rtSh->envp[5] = p.environment2.z; rtSh->envp[6] = static_cast<float>(rtEnvVersion); rtSh->envp[7] = 0;   // (v731: the sky picture's tint times the Sky colour sliders')
        if (!rtEnvironmentView) rtSh->skySh[3] = 0.0f;
        if (rtEnvironmentView && sentVersion != rtEnvVersion) {
            for (std::size_t i = 0; i < rtEnvLow.size(); ++i) rtSh->env[i] = HdrImage::ToHalf(i % 4 == 3 ? 1.0f : rtEnvLow[i]);
            // The whole sky as L1 spherical harmonics, radiance(d) ~ L0 + L1.d (least squares; Ramamoorthi & Hanrahan 2001):
            // the fog's ambient light and the sky light where the probes end take the whole sky from it, not one texel.
            double sh[4][3]{}; constexpr double PI = 3.14159265358979;
            for (int y = 0; y < RT_ENV_LOW_H; ++y) {
                const double pitch = (0.5 - (y + 0.5) / RT_ENV_LOW_H) * PI, solid = std::cos(pitch) * (2 * PI / RT_ENV_LOW_W) * (PI / RT_ENV_LOW_H);
                for (int x = 0; x < RT_ENV_LOW_W; ++x) {
                    const double yaw = (0.5 - (x + 0.5) / RT_ENV_LOW_W) * 2 * PI;
                    const double d[3] = {std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), std::sin(pitch)};
                    const float* c = &rtEnvLow[(static_cast<std::size_t>(y) * RT_ENV_LOW_W + x) * 4];
                    for (int k = 0; k < 3; ++k) { sh[0][k] += c[k] * solid; for (int a = 0; a < 3; ++a) sh[1 + a][k] += c[k] * d[a] * solid; }
                }
            }
            for (int k = 0; k < 3; ++k) { rtSh->skySh[k] = static_cast<float>(sh[0][k] / (4 * PI)); for (int a = 0; a < 3; ++a) rtSh->skySh[4 + a * 4 + k] = static_cast<float>(3 * sh[1 + a][k] / (4 * PI)); }
            rtSh->skySh[3] = 1.0f; rtSh->skySh[7] = rtSh->skySh[11] = rtSh->skySh[15] = 0.0f;
            sentVersion = rtEnvVersion;
        }
    }
    rtSh->pathMode = rtSettings.pathTrace ? 1u : 0u; rtSh->pathExposure = rtSettings.pathExposure; rtSh->pathGlow = rtSettings.pathGlow;
    static_assert(sizeof(FxLamp) == sizeof(rtSh->fxLights[0]));
    rtSh->fxCount = static_cast<std::uint32_t>(std::min<std::size_t>(rtFxLamps.size(), FX_MAX_LIGHTS));
    for (std::uint32_t i = 0; i < rtSh->fxCount; ++i) std::memcpy(rtSh->fxLights[i], &rtFxLamps[i], sizeof(FxLamp));
    {   const auto& cp = rtLastParams; const float cl[8] = {cp.cloudA.x, cp.cloudA.y, cp.cloudA.z, cp.cloudA.w, cp.cloudB.x, cp.cloudB.y, cp.cloudB.z, rtProbeLightKeep};
        std::memcpy(rtSh->cloud, cl, sizeof(cl)); }
    rtSh->sceneLightCount = c.lights[0].shadow.w > 0.5f ? static_cast<std::uint32_t>(c.options.x) : 0;
    for (std::uint32_t i = 0; i < rtSh->sceneLightCount; ++i) {
        float* dst = rtSh->sceneLights[i];
        std::memcpy(dst, &c.lights[i].positionRadius, sizeof(glm::vec4));
        std::memcpy(dst + 4, &c.lights[i].directionOuter, sizeof(glm::vec4));
        std::memcpy(dst + 8, &c.lights[i].colorInner, sizeof(glm::vec4));
    }
    rtSh->sceneLightPad[2] = rtSettings.frameLock || rtSettings.pathTrace || rtSettings.helperShare >= 100 ? 0u : static_cast<std::uint32_t>(std::clamp(rtSettings.helperShare, 5, 99));   // (v712) the most of the video card it may keep busy, percent (0: no limit; helper.cpp)
    rtSh->fxPad[2] = rtSettings.frameLock || rtSettings.pathTrace ? 0u : static_cast<std::uint32_t>(std::clamp(rtSettings.helperRate, 0, 240));   // at most so many traces a second (0: every frame); the frame lock and the path tracer need every one
    MemoryBarrier();
    rtSh->frameId = rtSh->frameId + 1;
    if (!alive) return false;
    if ((rtSettings.frameLock || rtSettings.pathTrace) && rtHelperTex[0]) {   // wait for the light of exactly this frame: nothing trails, at a lower frame rate
        context->Flush();
        const ULONGLONG until = GetTickCount64() + 400;
        while (rtSh->doneFrame != rtSh->frameId && GetTickCount64() < until) { RtHelperReadsPoll(); SwitchToThread(); }   // (the helper waits for our reads of its older texture: report them as they finish)
    }
    static std::uint32_t openedHandle[2] = {};
    if (rtHelperTex[0] && (openedHandle[0] != rtSh->texHandle[0] || openedHandle[1] != rtSh->texHandle[1])) {   // the helper was restarted: reopen its textures
        for (int i = 0; i < 2; ++i) { SafeRelease(rtHelperSRV[i]); SafeRelease(rtHelperTex[i]); }
        rtActNewest = -1; rtActHistory = false; rtActDone = 0;   // (its traces start over: the smoothed light of the old one's does not fit)
    }
    if (!rtHelperTex[0]) {
        if (now < rtHelperRetry || !rtSh->texHandle[0] || !rtSh->texHandle[1]) return false;   // the helper duplicates its handles into this process
        rtHelperRetry = now + 1000;
        ID3D11Device1* d1 = nullptr;
        if (FAILED(device->QueryInterface(IID_PPV_ARGS(&d1))) || !d1) return false;
        bool ok = true;
        for (int i = 0; i < 2 && ok; ++i) {
            HRESULT hr = d1->OpenSharedResource1(reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(rtSh->texHandle[i])), IID_PPV_ARGS(&rtHelperTex[i]));
            if (FAILED(hr)) { LOG_ERROR("RT helper: OpenSharedResource1({}) failed 0x{:08x}", i, static_cast<unsigned>(hr)); ok = false; break; }
            D3D11_TEXTURE2D_DESC td{}; rtHelperTex[i]->GetDesc(&td);
            if (td.Width != w || td.Height != h * 4 || td.Format != DXGI_FORMAT_R16G16B16A16_FLOAT) { LOG_ERROR("RT helper: texture {} is {}x{} fmt {}, need {}x{} RGBA16F", i, td.Width, td.Height, static_cast<int>(td.Format), w, h); ok = false; break; }
            if (FAILED(device->CreateShaderResourceView(rtHelperTex[i], nullptr, &rtHelperSRV[i]))) { ok = false; break; }
        }
        d1->Release();
        if (!ok) { for (int i = 0; i < 2; ++i) { SafeRelease(rtHelperSRV[i]); SafeRelease(rtHelperTex[i]); } return false; }
        openedHandle[0] = rtSh->texHandle[0]; openedHandle[1] = rtSh->texHandle[1];
        LOG_INFO("RT helper: connected, shared light textures {}x{}", w, h); rtHelperPhase = 3;
    }
    std::uint32_t done=0, idx=0, mode=0;
    float hc[16];
    bool coherent=false;
    auto* sequence=reinterpret_cast<volatile LONG*>(&rtSh->fxPad[1]);
    for (int attempt=0; attempt<3; ++attempt) {
        const auto before=InterlockedCompareExchange(sequence,0,0);
        if ((before&1)==0) {
            done=rtSh->doneFrame;
            idx=rtSh->doneIndex&1;
            mode=rtSh->doneMode;
            std::memcpy(hc,rtSh->doneCam,sizeof(hc));
            MemoryBarrier();
            if (before==InterlockedCompareExchange(sequence,0,0) && done==rtSh->doneFrame) {
                coherent=true;
                break;
            }
        }
        SwitchToThread();
    }
    if (!coherent || done==0 || !rtHelperSRV[idx]) return false;
    { const std::uint32_t age = std::min(rtSh->frameId - done, 32u); rtAgeSum += age; rtAgeMax = std::max(rtAgeMax, age); ++rtAgeCount; }   // frames between the camera the light was traced from and this one
    rtHelperPath=rtSettings.pathTrace && mode==1;
    // (v714) the smoothing of the players' light, step 1: what this frame's pass (RtActorSmoothPass, in RunRtDenoise) will do, and so what the final pass
    // reads. Each frame it mixes a share of the newest trace into the smoothed light, a share that grows with the time since the last frame: after
    // `actorSmooth` seconds about two thirds of a change has come through. Not with the frame lock (the light is of exactly this frame) or the path tracer.
    if (done != rtActDone) { rtActDone = done; ++rtActArrivals; }
    rtActBlend = 1.0f; rtActSame = false;
    {
        static std::chrono::steady_clock::time_point smoothLast{};
        const auto smoothNow = std::chrono::steady_clock::now();
        const double seconds = smoothLast.time_since_epoch().count() != 0 ? std::chrono::duration<double>(smoothNow - smoothLast).count() : 1.0e9;
        smoothLast = smoothNow;
        const bool smoothing = rtSettings.actorBlend && rtSettings.actorSmooth > 0.001f && !rtSettings.frameLock && !rtHelperPath;
        const bool ready = smoothing && rtHelperTex[idx] && RtActMakeSmooth(w, h);
        if (ready) {
            rtActUse = true;
            if (seconds > 0.5) rtActHistory = false;   // a pause, a loading screen, a jump in the timeline: what the smoothed light holds is old
            if (rtActHistory) {
                rtActBlend = static_cast<float>(1.0 - std::exp(-std::clamp(seconds, 0.001, 0.25) / static_cast<double>(rtSettings.actorSmooth)));
                rtActSame = std::memcmp(hc, rtActCam, sizeof(rtActCam)) == 0;
            }
            std::memcpy(rtActPendingCam, hc, sizeof(rtActPendingCam));
        } else { rtActHistory = false; rtActNewest = -1; }   // (off, or no room: what it held goes stale)
    }
    ++rtActFrames; if (rtActUse) ++rtActSmoothFrames;
    if (!rtHelperCb) {
        D3D11_BUFFER_DESC bd{}; bd.ByteWidth = 160; bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(device->CreateBuffer(&bd, nullptr, &rtHelperCb))) return false;
    }
    D3D11_MAPPED_SUBRESOURCE m{}; if (FAILED(context->Map(rtHelperCb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return false;
    {
        float data[40]{}; std::memcpy(data, hc, 64); data[16] = rtHelperPath ? 2.0f : (rtSh->fxPad[0] == 1 ? 1.25f : 1.0f); /* 1.25: it also traces the effect lights */ data[17] = static_cast<float>(std::min(rtSh->frameId - done, 32u)); /* validity and frame age */ data[18] = rtSettings.fogDistance; data[19] = rtSettings.fogSky;
        std::memcpy(data + 20, rtActCam, 64);   // the camera the smoothed light is in (this frame's pass moves it to the newest trace's)
        data[36] = rtActBlend; data[37] = rtActUse && rtActHistory ? 1.0f : 0.0f; data[38] = rtActUse ? 1.0f : 0.0f; data[39] = rtActSame ? 1.0f : 0.0f;   // hFade: how much of the newest trace joins, 1 when there is earlier light to keep, 1 when the final pass reads the smoothed light, 1 when both cameras are the same
        std::memcpy(m.pData, data, 160);
    }
    context->Unmap(rtHelperCb, 0);
    rtHelperCurrent = rtHelperSRV[idx];
    rtReadOpen = static_cast<int>(idx); rtReadOpenToken = ++rtReadIssued[idx]; RtHelperReadsPublish(idx);   // this lab frame reads it: RtHelperReadsClose at its end
    if (!rtHelperLogged) { rtHelperLogged = true; LOG_INFO("RT helper: first finished frame {} used (index {}); the helper waits for this plugin's reads of a texture before it writes it again", done, idx); }
    rtHelperActive = rtHelperPS != nullptr;
    RtHelperReadStats(now);
    return rtHelperActive;
}

// Writes the material colour table next to an exported soup once the G-buffer pass has built it (one float4 per material).
void RtHelperExportMaterials()
{
    if (rtExportMaterialPath.empty() || !rtMatTex) return;
    D3D11_TEXTURE2D_DESC td{}; rtMatTex->GetDesc(&td);
    td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ; td.MiscFlags = 0;
    ID3D11Texture2D* staging = nullptr;
    if (FAILED(device->CreateTexture2D(&td, nullptr, &staging))) { rtExportMaterialPath.clear(); return; }
    context->CopyResource(staging, rtMatTex);
    D3D11_MAPPED_SUBRESOURCE m{};
    if (SUCCEEDED(context->Map(staging, 0, D3D11_MAP_READ, 0, &m))) {
        std::vector<float> colors(static_cast<std::size_t>(td.Width) * 4);
        const auto* h = static_cast<const std::uint16_t*>(m.pData);
        for (std::size_t i = 0; i < colors.size(); ++i) colors[i] = RtHalf(h[i]);
        for (std::size_t i = 0; i < td.Width; ++i) colors[i * 4 + 3] = i < rtMatEmit.size() ? rtMatEmit[i] : 0.0f;   // alpha = emission gain (the helper lights the map from glowing materials)
        {   // the specular map averages beside it, for checking the reflectivity rules against the game's data
            std::ofstream spec(std::filesystem::path(rtExportMaterialPath) / "material-spec.csv");
            spec << "name,spec_r,spec_g,spec_b,gloss,rule_floor,rule_cap\n";
            const auto* row = reinterpret_cast<const std::uint16_t*>(static_cast<const char*>(m.pData) + m.RowPitch);
            for (std::size_t i = 0; i < td.Width && i < rtMatNames.size(); ++i) {
                const glm::vec4 rule = RtMaterialRule(rtMatNames[i]);
                spec << rtMatNames[i] << ',' << RtHalf(row[i * 4]) << ',' << RtHalf(row[i * 4 + 1]) << ',' << RtHalf(row[i * 4 + 2]) << ',' << RtHalf(row[i * 4 + 3])
                     << ',' << rule.x << ',' << rule.y << '\n';
            }
        }
        context->Unmap(staging, 0);
        RtExportHitTextures(std::filesystem::path(rtExportMaterialPath));   // before the colour table: its file marks the export as done
        std::ofstream f(std::filesystem::path(rtExportMaterialPath) / "soup-matcolor.bin", std::ios::binary);
        f.write(reinterpret_cast<const char*>(colors.data()), static_cast<std::streamsize>(colors.size() * 4));
        LOG_INFO("RT soup: wrote {} material colours", td.Width);
    }
    staging->Release(); rtExportMaterialPath.clear();
}
