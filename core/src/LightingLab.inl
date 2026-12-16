// Included inside D3D11.cpp's private namespace to reuse its state backup and frame copy.
// ---- the ray tracing's shader compiler and its shader cache files ----
// Its shaders were written and tried with the Windows SDK's compiler (d3dcompiler_47.dll, which Windows 10 and 11 carry).
// This project's headers and import library are the DirectX SDK (June 2010)'s, whose compiler is the old d3dcompiler_43.dll
// (and whose d3dcompiler.h has no D3DReadFileToBlob or D3DWriteBlobToFile). So the ray tracing asks for the newer compiler
// itself and, if the machine hasn't it, goes on with the old one through GuardedCompile. Same arguments, same results.
using RtCompileFunction = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR,
                                           UINT, UINT, ID3DBlob**, ID3DBlob**);

// (a function with __try has no C++ objects to unwind)
HRESULT RtCompileCatching(RtCompileFunction compile, LPCVOID source, SIZE_T size, LPCSTR name,
                          const D3D_SHADER_MACRO* defines, ID3DInclude* include, LPCSTR entry, LPCSTR target,
                          UINT flags1, UINT flags2, ID3DBlob** code, ID3DBlob** errors, Fault* fault)
{
    __try
    {
        return compile(source, size, name, defines, include, entry, target, flags1, flags2, code, errors);
    }
    __except (NoteFault(GetExceptionInformation(), fault))
    {
        *code = nullptr;
        *errors = nullptr;
        return E_FAIL;
    }
}

RtCompileFunction RtNewerCompiler()
{
    static const RtCompileFunction function = []() -> RtCompileFunction {
        const HMODULE module = LoadLibraryW(L"d3dcompiler_47.dll");
        const auto found = module ? reinterpret_cast<RtCompileFunction>(GetProcAddress(module, "D3DCompile")) : nullptr;
        if (found)
            LOG_INFO("Ray tracing: its shaders are compiled by d3dcompiler_47.dll");
        else
            LOG_WARN("Ray tracing: d3dcompiler_47.dll isn't here, its shaders are compiled by the old d3dcompiler_43.dll");
        return found;
    }();
    return function;
}

HRESULT RtCompile(LPCVOID source, SIZE_T size, LPCSTR name, const D3D_SHADER_MACRO* defines, ID3DInclude* include,
                  LPCSTR entry, LPCSTR target, UINT flags1, UINT flags2, ID3DBlob** code, ID3DBlob** errors)
{
    const auto newer = RtNewerCompiler();
    if (!newer || !code || !errors)
        return GuardedCompile(source, size, name, defines, include, entry, target, flags1, flags2, code, errors);
    *code = nullptr;
    *errors = nullptr;
    const char* const shader = name ? name : "a shader";
    const auto started = GetTickCount64();
    Fault fault;
    const auto result =
        RtCompileCatching(newer, source, size, name, defines, include, entry, target, flags1, flags2, code, errors, &fault);
    const auto took = GetTickCount64() - started;
    if (fault.happened) {
        LOG_ERROR("The shader compiler faulted compiling the {}'s {} after {} ms ({})", shader, entry, took, DescribeFault(fault));
        return E_FAIL;
    }
    if (took >= 1000 || FAILED(result))
        LOG_INFO("Compiled the {}'s {} in {} ms{}", shader, entry, took, FAILED(result) ? ": it failed" : "");
    return result;
}

// A shader's bytecode read back from a cache file: the blob the compiler would have made (D3DCreateBlob's and
// D3DReadFileToBlob's work, with no call into the compiler's library)
class RtFileBlob final : public ID3DBlob
{
public:
    explicit RtFileBlob(std::vector<char> bytes) : bytes(std::move(bytes)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override
    {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        if (id == __uuidof(IUnknown) || id == __uuidof(ID3DBlob)) {
            *out = static_cast<ID3DBlob*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references; }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG left = --references;
        if (!left)
            delete this;
        return left;
    }
    LPVOID STDMETHODCALLTYPE GetBufferPointer() override { return bytes.data(); }
    SIZE_T STDMETHODCALLTYPE GetBufferSize() override { return bytes.size(); }

private:
    ~RtFileBlob() = default;
    std::vector<char> bytes;
    std::atomic<ULONG> references{1};
};

struct LabSettings
{
    bool enabled = false /* (off until Enable ray tracing is ticked in the Ray Tracing panel) */, fixtures = false, diagnostic = false, shadows = true, shadowDiagnostic = false, materialDiagnostic=false, depthProbe=false;
    float density = 0.0008f, gain = 3.0f, distance = 2500.0f;
    float ambient = 0.08f, surface = 0.0f, anisotropy = 0.25f;
    float noise=0.65f, noiseScale=0.008f, heightFalloff=0.0f, fogHeight=350.0f;
    float reflectionStrength=0.0f, roughness=0.2f, reflectionDistance=1600.0f, floorHeight=300.0f;
    int steps = 48, depthSource = 2;
};
LabSettings labSettings;
// (v727) How far Glow of your lights goes. The helper puts a placed light into the air as its light x this, and caps that at 12 a colour
// (helper.hlsl, fogScatter). With a light as bright as the editor's own (intensity 8) the cap is reached across most of a room at 6, the old
// top: the glow was then one flat veil of the light's colour over the whole picture, no brighter near the light (the "chalky" look, the
// players without their colours). At 2 only the air close to the light reaches it. Scattering gain multiplies the same light for a shot
// that wants more.
constexpr float RT_FOG_LIGHTS_MAX = 2.0f;
// (v731) Where the sun and sky sliders start. A loaded HDRI, the map's own sun or a sky picture lights the scene with a sun and sky of its own,
// so the sliders are measured from these: the starting values change nothing, anything else turns, dims or tints what is lighting the picture.
// (With no HDRI and no map sun the sun is the sliders' own, which is the same thing: the start plus the difference is the slider.)
constexpr float RT_SUN_AZIMUTH = 135.0f, RT_SUN_ELEVATION = 50.0f, RT_SUN_STRENGTH = 1.0f, RT_SUN_SOFTNESS = 0.6f;
constexpr float RT_SUN_COLOUR[3]{1.0f, 0.93f, 0.82f}, RT_SKY_COLOUR[3]{0.45f, 0.50f, 0.58f};
constexpr float RT_SKY_INTENSITY = 1.0f;
// How much glossier than shipped the players' and weapons' materials start (the slider "Shine on players and weapons", 0 to 2; v731: always 2).
constexpr float RT_ACTOR_SHINE = 2.0f;
struct RtSettings
{
    bool enabled = false;       // (off until Enable ray tracing is ticked in the Ray Tracing panel)
    int debugView = 8;          // 0 off, 1 camera-ray alignment vs depth, 2 sun visibility over the scene
    float sunAzimuth = RT_SUN_AZIMUTH;  // degrees, around the up axis
    float sunElevation = RT_SUN_ELEVATION; // degrees above the horizon
    float sunStrength = RT_SUN_STRENGTH;
    float skyColor[3]{RT_SKY_COLOUR[0], RT_SKY_COLOUR[1], RT_SKY_COLOUR[2]};
    float skyIntensity = RT_SKY_INTENSITY;
    float normalStrength = 3.0f; bool normalFlip = false;   // normal-map detail in reflections (requests "rt_normal_strength", "rt_normal_flip"); (v733) starts at 3, as the user has it
    bool frameLock = false;    // wait for the helper every frame: steady in motion, slower (request "rt_frame_lock")
    bool pathTrace = false;    // the helper draws the whole picture (path tracing); needs frame lock (request "rt_path")
    float pathExposure = 0.0f, pathGlow = 1.0f;   // exposure in stops over the automatic one, strength of glowing surfaces ("rt_path_exposure", "rt_path_glow")
    bool keepEffects = true;   // game particles, bullet marks and blood over the traced surfaces (request "rt_keep_effects")
    bool hideParticles = false; // particles are not drawn while ray tracing (request "rt_hide_particles")
    float particleLight = 0.8f; // how much of a particle's body is lit by the ray tracer instead of the game (request "rt_particle_light")
    bool smokeOcclusion = true;   // game smoke, dust and steam shade the light passing through them (RtSmoke.inl; "rt_smoke_occlusion")
    float smokeDensity = 1.0f, smokeThickness = 160.0f;   // how strongly it blocks, and how deep a cloud is taken to be ("rt_smoke_density", "rt_smoke_thickness")
    bool stableReflections = true;
    bool specularAA = true;
    bool gtao = true, gtso = true;
    bool occlusionPreview = false;
    bool reflectHistory = false; float reflectFrames = 4.0f, reflectClamp = 1.25f;   // helper reflections kept over frames (requests "rt_reflect_history", "rt_reflect_frames", "rt_reflect_clamp")
    bool ledVideo = true;
    int ledFrame = -1;
    bool ledAudioStatus = false;
    bool reflectScreen = true;   // helper reflections copy what is also on screen (request "rt_reflect_screen")
    bool reflectPlane = false;   // a surface takes mirror data only from its own plane (request "rt_reflect_plane"); no visible effect measured yet
    bool looseContact = false;   // screen-space contact shade around what the ray tracer does not know (request "rt_loose_contact")
    bool localLights = true;     // the helper picks glowing surfaces per place from the whole map, not one list around the camera ("rt_local_lights")
    bool unseenLights = true;    // lamps never on screen take their texture's colour instead of a dim placeholder ("rt_unseen_lights")
    float fogDensity = 0.00025f, fogBrightness = 1.0f;   // volumetric fog of the ray-traced view, lit by the probes (requests "rt_fog_density", "rt_fog_brightness")
    // The other fog controls (requests "rt_fog_..."), saved with the two above in iris\rt-look.json.
    bool fogEnabled = true;
    float fogColor[3]{1.0f, 1.0f, 1.0f};
    float fogDistance = 2500.0f;   // how far the fog reaches
    float fogAnisotropy = 0.35f;   // above 0: glows towards the lights (haze), below: lit from behind the camera
    float fogSunAmount = 1.0f, fogLamps = 1.0f, fogAmbient = 1.0f;   // share of each kind of light in the air
    float fogLights = 0.5f;   // the editor's own lights (Add > Light) seen in the air, apart from the map's lamps and screens above: a point light's glow, a spot's beam ("rt_fog_lights"; its own default, not the lamps'; 0 to RT_FOG_LIGHTS_MAX)
    float fogHeight = -100.0f, fogFalloff = 0.0f;   // above this height the fog thins by exp(-falloff x units)
    float fogNoise = 0.0f, fogNoiseSize = 220.0f, fogWind = 0.0f;   // drifting patches
    float fogSky = 0.35f;          // how much of the fog lies over the sky
    bool flashLights = true;       // explosions, muzzle flashes and fire light the scene (FxLights.inl)
    float flashStrength = 25.0f, flashThreshold = 0.6f;
    float flashSoftness = 0.7f; // how widely effect light spreads: gentler near the source, soft shadows (request "rt_flash_softness")
    float matteSheen = 0.25f;  // reflected light on very rough surfaces (request "rt_matte_sheen"): 1 greyed the dark walls of the nightclub
    float autoReflect = 2.0f;// strength of the automatic reflections (reflectivity from each material's specular map + name rules); 0 = only manually flagged materials (request "rt_auto_reflect"); (v733) starts at 2, as the user has it
    bool actors = true;        // send posed players, weapons and the map's moving props to the DXR helper (request "rt_actors")
    bool viewmodel = true;
    // time of day (RtTimeOfDay.inl): the sun or moon and a physical sky from the hour, latitude and day of the year
    // clouds (RtScene.inl UploadRtParams, shader cloudDensityAt, helper cloudShadow): a drifting layer at a world height, with the time of day
    bool cloudsEnabled = false; float cloudCover = 0.45f, cloudAltitude = 60000.0f, cloudSize = 40000.0f, cloudWindSpeed = 400.0f, cloudWindDir = 45.0f, cloudOpacity = 1.0f;
    bool todEnabled = false; float todHour = 14.0f, todRate = 0.0f, todLatitude = 34.0f, todDay = 172.0f, todNorth = 0.0f, todHaze = 1.0f;
    float todSunIntensity = 3.5f, todSkyStrength = 1.0f, todNightExposure = 6.0f, todMoon = 1.0f / 300.0f; bool todAutoExposure = true;
    bool playerViewGuns = false;  // players hold the first-person gun models ("rt_player_view_guns"; T6 Props.cpp). Off: those models are built only for the side the first-person eye sees, so from the left they are hollow (user, 2026-12-01)
    bool actorMaterials = true;   // players and weapons shaded by what they are made of: skin, cloth, leather, metal, glass ("rt_actor_materials")
    float actorShine = RT_ACTOR_SHINE;   // how much players' clothes, gear, skin and guns shine under a bright light: 0 matte, 1 as shipped, 2 glossiest ("rt_actor_shine", v723). v731: starts at 2 every time, it is not saved
    bool actorGBuffer = true;   // players and weapons drawn into the G-buffer with their textures, lit by the ray tracer ("rt_actor_gbuffer")
    bool camoFromGame = true;   // a weapon's camo: the surfaces the game draws with a swapped image or material take their colour from the game's picture ("rt_camo_from_game")
    bool cleanPicture = true;   // game HUD, sun flare and glare off while the lighting lab runs ("rt_clean_picture")
    bool gameFlares = false;    // with the clean picture: the game's own sun flare and the map's lens flare effects stay on ("rt_game_flares"). The editor's Lens Flare and Lens Dirt (Camera tab) are not touched by the clean picture
    bool actorEveryFrame = true, actorDelay = false;   // while playing: capture every frame, and publish the pose the picture shows ("rt_actor_every_frame", "rt_actor_delay")
    bool sunFromMap = true;    // (v732, on by default) the sun and Global Lighting follow the editor's Sun section (the game's own sun, the map's until it is changed); key "rt_sun_follows_editor", request "rt_match_map"
    bool skyAuto = true;       // learn the lighting environment from the sky pixels of the game's own frame (when no HDRI / Sky Replace image is active)
    float sunMapScale = 0.1f;  // multiplier on the map sun's brightness (request "rt_sun_map_scale"): at 1 the nightclub's night sun (brightness 7) burned the outdoors white
    bool sunMapFlip = false;   // flip the direction convention if the shadows fall the wrong way (request "rt_sun_map_flip")
    std::filesystem::path environmentPath;   // lighting HDRI (.hdr / .exr, 2:1 panorama); empty = plain sky colour
    std::string hdriFolder;                  // a folder of the user's own that the HDRI browser lists too (UTF-8; "rt_hdri_folder"); empty: none
    std::vector<std::string> hdriRecent;     // the panoramas loaded lately, newest first, wherever they are (UTF-8 paths; "rt_hdri_recent"; HdrLibrary.hpp)
    float environmentRotation = 0.0f;   // degrees about the up axis (Z)
    float environmentTiltX = 0.0f, environmentTiltY = 0.0f;   // (v733) degrees about X and about Y: the panorama can be turned any way ("rt_hdri_rotation_x", "rt_hdri_rotation_y")
    float environmentExposure = 0.0f;
    float environmentFog = 0.0f;
    bool mapShadows = true;
    float emitterGain = 16.0f;   // brightness of the light that glowing surfaces (screens, lamps, strips) cast through the DXR helper
    bool useNativeLights = false; // optional BO2 light sources for compatibility with older shots
    bool mapVisibleOnly = true;
    float mapGain = 1.0f, mapSoftness = 1.0f;
    int mapSamples = 1;
    std::map<unsigned,float> mapSourceOverrides;
    float fogSun = 0.0f;        // sun shafts in the volumetric fog, 0 = off
    int gbSkip = 0;             // debug: 1 = skip G-buffer clears, 2 = skip G-buffer draws, 4 = skip G-buffer pass entirely
    int giRays = 2;             // hemisphere (sky + bounce) rays per pixel (the "60 FPS preview" counts: the lightest that looks right)
    int sunRays = 1;            // soft-sun shadow rays per pixel
    float bounce = 1.35f;       // strength of the one-bounce indirect light
    float exposureEV = 0.0f;    // stops
    bool adaptiveExposure = false;
    bool exposureLock = false;
    bool cinematicGrade = false;
    bool blenderFilmic = true;
    bool gradeGameColor = true;
    bool replaceNativeFilmGrade = true;
    float gradeWarmth = 0.0f, gradeTint = 0.0f;
    float gradeContrast = 1.0f, gradeSaturation = 1.0f;
    float gradeClarity = 0.0f, gradeSeparation = 0.0f;
    float sunSoftness = RT_SUN_SOFTNESS;   // sun angular radius, degrees
    float sunColor[3]{RT_SUN_COLOUR[0], RT_SUN_COLOUR[1], RT_SUN_COLOUR[2]};
    bool hdriAddSun = false;   // (v731) an HDRI with no sun in it casts no sun shadows: this adds the sun of the sliders to it
    float shadowDarkness = 0.75f;
    bool helper = true;         // use the external 64-bit DXR helper for the raw lighting (request key "rt_helper")
    bool helperAutoStart = true; // the plugin exports the map and starts the helper itself ("rt_helper_autostart")
    int helperRate = 30;        // the helper traces at most this many frames a second; 0: every frame the game draws ("rt_helper_rate"). 30 since v711: with no limit it took most of the video card, the game's frames came out uneven and the players' light shimmered
    int helperShare = 25;       // the helper keeps the video card busy for at most this many percent of the time; 100: no limit ("rt_helper_share", v712). A trace of a big scene costs a lot, and at 30 a second the helper took half the card: the game's frames came out uneven and the players' light shimmered again
    bool helperSync = true;     // the helper waits until the game's frames are through reading a light texture before it writes it again ("rt_helper_sync", RtHelper.inl)
    bool actorBlend = true;     // the players' light is smoothed over time ("rt_actor_blend"; v713 faded it from one trace to the next, v714 smooths it every frame, RtHelper.inl)
    float actorSmooth = 0.25f;  // ... how many seconds it takes for about two thirds of a change in it to come through; 0: not smoothed ("rt_actor_smooth", v714)
    bool outlineClean = true;   // water beside an edge (a palm in it, a boat, a beach umbrella) that is far brighter than the water around it is brought back ("rt_outline_clean", RtOutlineRepair.inl)
    bool waterProbe = true;     // v706 diagnostics: every few seconds the log gets the numbers of the strongest glow beside an object in water ("rt_water_probe", RtWaterProbe.inl)
};
RtSettings rtSettings;
float rtAdaptedEV = 0.0f;
float rtLightChangeBoost = 0.0f;   // 0..1: how fast the sun and sky change now (a time-lapse): shorter light history in the helper probes and the denoiser
std::string rtLastWorldName;   // the map the ray-traced scene was last built for (F9 bug views)
float rtProbeLightKeep = 0.0f;     // the helper probes' share of old light per update now (0: their default)
bool rtWeaponReportWanted = false;   // request "weapon_report": log first- and third-person weapon models (RtActors::WeaponReport)
// Fog and effect-light controls survive restarts.
template <class Each> void RtLookValues(Each each)
{
    auto& r = rtSettings;
    each("rt_fog_enabled", r.fogEnabled); each("rt_fog_density", r.fogDensity); each("rt_fog_brightness", r.fogBrightness);
    each("rt_fog_distance", r.fogDistance); each("rt_fog_anisotropy", r.fogAnisotropy);
    each("rt_fog_red", r.fogColor[0]); each("rt_fog_green", r.fogColor[1]); each("rt_fog_blue", r.fogColor[2]);
    // "rt_fog_sun_amount": was "rt_fog_sun", the sun-shaft request key too, so a saved 0 took the sun out of the air
    each("rt_fog_sun_amount", r.fogSunAmount); each("rt_fog_lamps", r.fogLamps); each("rt_fog_lights", r.fogLights); each("rt_fog_ambient", r.fogAmbient);
    each("rt_fog_height", r.fogHeight); each("rt_fog_falloff", r.fogFalloff);
    each("rt_fog_noise", r.fogNoise); each("rt_fog_noise_size", r.fogNoiseSize); each("rt_fog_wind", r.fogWind); each("rt_fog_sky", r.fogSky);
    each("rt_frame_lock", r.frameLock);
    each("rt_hdri_folder", r.hdriFolder); each("rt_hdri_recent", r.hdriRecent);
    each("rt_helper_rate", r.helperRate);
    each("rt_helper_share", r.helperShare);
    each("rt_helper_sync", r.helperSync);
    each("rt_actor_blend", r.actorBlend);
    each("rt_actor_smooth", r.actorSmooth);
    each("rt_outline_clean", r.outlineClean);
    each("rt_water_probe", r.waterProbe);
    each("rt_adaptive_exposure", r.adaptiveExposure);
    each("rt_use_native_lights", r.useNativeLights);
    // "rt_sun_follows_editor": was "rt_sun_from_map", which every saved file holds as the old default, off
    each("rt_sun_follows_editor", r.sunFromMap);
    each("rt_map_visible_only", r.mapVisibleOnly);
    each("rt_stable_reflections", r.stableReflections);
    each("rt_specular_aa", r.specularAA);
    each("rt_gtao", r.gtao);
    each("rt_gtso", r.gtso);
    each("rt_blender_filmic", r.blenderFilmic);
    each("rt_particle_light", r.particleLight);
    each("rt_smoke_occlusion", r.smokeOcclusion);
    each("rt_player_view_guns", r.playerViewGuns);
    each("rt_smoke_density", r.smokeDensity);
    each("rt_smoke_thickness", r.smokeThickness);
    each("rt_flash_softness", r.flashSoftness);
    each("rt_clean_picture", r.cleanPicture); each("rt_game_flares", r.gameFlares); each("rt_actor_gbuffer", r.actorGBuffer); each("rt_camo_from_game", r.camoFromGame); each("rt_actor_materials", r.actorMaterials); each("rt_viewmodel", r.viewmodel); each("rt_local_lights", r.localLights); each("rt_unseen_lights", r.unseenLights); each("rt_loose_contact", r.looseContact); each("rt_reflect_history", r.reflectHistory); each("rt_reflect_frames", r.reflectFrames); each("rt_hide_particles", r.hideParticles); each("rt_flash_lights", r.flashLights); each("rt_flash_strength", r.flashStrength); each("rt_flash_threshold", r.flashThreshold);
    // (v732) The rest of what the Ray Tracing panel sets, which was lost at every start: the keys are the requests' own where there is one
    each("rt_exposure", r.exposureEV);
    each("rt_grade", r.cinematicGrade); each("rt_grade_game_color", r.gradeGameColor); each("rt_grade_replace_native", r.replaceNativeFilmGrade);
    each("rt_grade_warmth", r.gradeWarmth); each("rt_grade_tint", r.gradeTint); each("rt_grade_contrast", r.gradeContrast);
    each("rt_grade_saturation", r.gradeSaturation); each("rt_grade_separation", r.gradeSeparation); each("rt_grade_clarity", r.gradeClarity);
    each("rt_hdri_rotation", r.environmentRotation); each("rt_hdri_rotation_x", r.environmentTiltX); each("rt_hdri_rotation_y", r.environmentTiltY);
    each("rt_hdri_exposure", r.environmentExposure); each("rt_hdri_add_sun", r.hdriAddSun);
    each("rt_sun_azimuth", r.sunAzimuth); each("rt_sun_elevation", r.sunElevation); each("rt_sun_strength", r.sunStrength); each("rt_sun_softness", r.sunSoftness);
    each("rt_sun_red", r.sunColor[0]); each("rt_sun_green", r.sunColor[1]); each("rt_sun_blue", r.sunColor[2]);
    each("rt_sky_red", r.skyColor[0]); each("rt_sky_green", r.skyColor[1]); each("rt_sky_blue", r.skyColor[2]);
    each("rt_sky_intensity", r.skyIntensity); each("rt_sky_auto", r.skyAuto);
    each("rt_emitter_gain", r.emitterGain); each("rt_bounce", r.bounce);
    each("rt_auto_reflect", r.autoReflect); each("rt_matte_sheen", r.matteSheen); each("rt_normal_strength", r.normalStrength);
    each("rt_reflect_screen", r.reflectScreen); each("rt_reflect_plane", r.reflectPlane);
    each("rt_sun_shafts", r.fogSun);   // (not "rt_fog_sun": that was Sun light's key in the files saved before v725)
    each("rt_keep_effects", r.keepEffects); each("rt_actors", r.actors);
    each("rt_map_gain", r.mapGain); each("rt_map_shadows", r.mapShadows); each("rt_map_softness", r.mapSoftness);
    each("rt_gi_rays", r.giRays); each("rt_sun_rays", r.sunRays); each("rt_map_samples", r.mapSamples);
}
// Which version of the panel's settings a rt-look.json was written for (a file with none is older than v733). v733: the sun sliders and the fog's sun light
// measure from where they start and work on the editor's sun, which the traced picture now follows; what an older file holds there was set against a sun
// that did nothing (an HDRI's own, which is faint: strength 4, shafts 10 and so on to get any light), and would now turn, brighten and blow out the editor's.
constexpr int RT_LOOK_VERSION = 733;
// What is remembered between sessions, as it is now: the values above and the panorama in use (a path, kept as UTF-8)
nlohmann::json RtLookJson()
{
    nlohmann::json out = nlohmann::json::object();
    RtLookValues([&](const char* key, auto& value) { out[key] = value; });
    out["rt_hdri_file"] = HdrLibrary::Utf8(rtSettings.environmentPath);
    out["rt_look_version"] = RT_LOOK_VERSION;
    return out;
}
std::string rtLookWritten;     // what rt-look.json holds now, or was read from it: a change is whatever differs
bool rtLookLoaded = false;     // the file has been read (what the panel shows is not written over it before that)
void SaveRtLookSettings()
{
    const auto out = RtLookJson();
    std::ofstream file(PathUtils::GetModPath() / "rt-look.json", std::ios::trunc); file << out.dump(2);
    rtLookWritten = out.dump();
}
void ReadRtLookValues(const nlohmann::json& from)
{
    RtLookValues([&](const char* key, auto& value) { try { value = from.value(key, value); } catch (const std::exception&) {} });
    rtSettings.fogDensity = std::clamp(rtSettings.fogDensity, 0.0f, 0.004f); rtSettings.fogDistance = std::clamp(rtSettings.fogDistance, 200.0f, 12000.0f);
    rtSettings.fogAnisotropy = std::clamp(rtSettings.fogAnisotropy, -0.8f, 0.8f);
    rtSettings.fogLights = std::clamp(rtSettings.fogLights, 0.0f, RT_FOG_LIGHTS_MAX);   // (v727: a file saved with the old 0 to 6 range comes back at the new top)
    rtSettings.helperRate = std::clamp(rtSettings.helperRate, 0, 240);
    rtSettings.helperShare = std::clamp(rtSettings.helperShare, 5, 100);
    rtSettings.actorSmooth = std::clamp(rtSettings.actorSmooth, 0.0f, 1.0f);
    // (v732) the ranges of the panel's own sliders
    auto& r = rtSettings;
    r.exposureEV = std::clamp(r.exposureEV, -6.0f, 6.0f);
    r.gradeWarmth = std::clamp(r.gradeWarmth, -1.0f, 1.0f); r.gradeTint = std::clamp(r.gradeTint, -1.0f, 1.0f);
    r.gradeContrast = std::clamp(r.gradeContrast, 0.8f, 1.4f); r.gradeSaturation = std::clamp(r.gradeSaturation, 0.0f, 1.4f);
    r.gradeSeparation = std::clamp(r.gradeSeparation, 0.0f, 1.0f); r.gradeClarity = std::clamp(r.gradeClarity, 0.0f, 1.0f);
    r.environmentRotation = std::isfinite(r.environmentRotation) ? std::remainder(r.environmentRotation, 360.0f) : 0.0f;
    r.environmentTiltX = std::isfinite(r.environmentTiltX) ? std::remainder(r.environmentTiltX, 360.0f) : 0.0f;
    r.environmentTiltY = std::isfinite(r.environmentTiltY) ? std::remainder(r.environmentTiltY, 360.0f) : 0.0f;
    r.environmentExposure = std::clamp(r.environmentExposure, -10.0f, 10.0f);
    r.sunAzimuth = std::clamp(r.sunAzimuth, 0.0f, 360.0f); r.sunElevation = std::clamp(r.sunElevation, 1.0f, 90.0f);
    r.sunStrength = std::clamp(r.sunStrength, 0.0f, 4.0f); r.sunSoftness = std::clamp(r.sunSoftness, 0.05f, 6.0f);
    for (float* colour : {&r.sunColor[0], &r.sunColor[1], &r.sunColor[2], &r.skyColor[0], &r.skyColor[1], &r.skyColor[2]}) *colour = std::clamp(*colour, 0.0f, 4.0f);
    r.skyIntensity = std::clamp(r.skyIntensity, 0.0f, 4.0f); r.emitterGain = std::clamp(r.emitterGain, 0.0f, 64.0f); r.bounce = std::clamp(r.bounce, 0.0f, 4.0f);
    r.autoReflect = std::clamp(r.autoReflect, 0.0f, 2.0f); r.matteSheen = std::clamp(r.matteSheen, 0.0f, 1.0f); r.normalStrength = std::clamp(r.normalStrength, 0.0f, 3.0f);
    r.reflectFrames = std::clamp(r.reflectFrames, 1.0f, 32.0f); r.fogSun = std::clamp(r.fogSun, 0.0f, 10.0f);
    r.mapGain = std::clamp(r.mapGain, 0.0f, 8.0f); r.mapSoftness = std::clamp(r.mapSoftness, 0.0f, 4.0f);
    r.giRays = std::clamp(r.giRays, 1, 16); r.sunRays = std::clamp(r.sunRays, 1, 8); r.mapSamples = std::clamp(r.mapSamples, 1, 8);
}
void LoadRtLookSettings()
{
    bool migrated = false;
    try {
        std::ifstream file(PathUtils::GetModPath() / "rt-look.json");
        if (file) {
            const auto saved = nlohmann::json::parse(file);
            ReadRtLookValues(saved);
            if (saved.value("rt_look_version", 0) < RT_LOOK_VERSION) {   // written before v733: the sun's sliders and the fog's sun light start again (see RT_LOOK_VERSION)
                rtSettings.sunAzimuth = RT_SUN_AZIMUTH; rtSettings.sunElevation = RT_SUN_ELEVATION; rtSettings.sunStrength = RT_SUN_STRENGTH;
                rtSettings.fogSun = 0.0f; rtSettings.fogSunAmount = 1.0f;
                migrated = true;
            }
            // the panorama that was in use comes back with the rest (the lab loads it when the picture is drawn). Not read by ReadRtLookValues, which the requests
            // also go through: they name their own with "rt_hdri", and one named already is kept
            if (rtSettings.environmentPath.empty() && saved.contains("rt_hdri_file") && saved["rt_hdri_file"].is_string())
                if (const auto text = saved["rt_hdri_file"].get<std::string>(); !text.empty()) rtSettings.environmentPath = HdrLibrary::FromUtf8(text);
        }
    } catch (const std::exception& e) { LOG_ERROR("rt-look.json: {}", e.what()); }
    rtLookLoaded = true;
    rtLookWritten = RtLookJson().dump();
    if (migrated) SaveRtLookSettings();   // (so the file says which version it is, and the starting values are not put back at every start)
}
// (v732) What the Ray Tracing panel remembers is written when it changes, once no control is being dragged: only the controls that asked for it were
// written before, so most of the panel (the sun and sky, the exposure and grade, the HDRI, the reflections) was back at its start in every session.
// Looked at every few frames (a hundred values to compare); what was just read from the file does not count as a change.
void RtLookAutosave()
{
    static int calls = 0;
    if (!rtLookLoaded || ImGui::IsAnyItemActive() || ++calls < 4) return;
    calls = 0;
    try { if (RtLookJson().dump() != rtLookWritten) SaveRtLookSettings(); } catch (const std::exception& e) { LOG_ERROR("rt-look.json: {}", e.what()); }
}
std::atomic<bool> labOwnsFilmGrade{false};
// The editor's Filmtweaks over the traced picture. The game's own grade is put aside for it (above), so the Filmtweaks, which the game's
// grade carries, would never reach the picture: D3D11::SetLabFilmtweaks (the game thread, each frame it puts its grade aside) hands the
// matrices over, and DrawLabFilmtweaks applies them to the finished frame. A pass and shader of its own, so a fault in it can't touch the picture.
std::mutex labFilmtweaksMutex;
bool labFilmtweaksOn = false;
float labFilmtweaksRows[40] = {};   // shadows', midtones', highlights' matrices (each the red, green and blue rows of (weights, offset)), then where the ranges meet
ULONGLONG labFilmtweaksAt = 0;
ID3D11VertexShader* labGradeVS = nullptr;
ID3D11PixelShader* labGradePS = nullptr;
ID3D11Buffer* labGradeConstants = nullptr;
ID3D11RasterizerState* labGradeRasterizer = nullptr;
ID3D11DepthStencilState* labGradeDepth = nullptr;
bool labGradeTried = false;
void ReleaseLabFilmtweaks()
{
    SafeRelease(labGradeVS);
    SafeRelease(labGradePS);
    SafeRelease(labGradeConstants);
    SafeRelease(labGradeRasterizer);
    SafeRelease(labGradeDepth);
    labGradeTried = false;
}
std::atomic<bool> labOwnsCustomLights{false};
std::atomic<bool> labSuppressesNativeLights{false};
// The Ray Tracing addon (the Addons tab). D3D11::SetRayTracingAddon says where it is once it is installed, checked and switched on, and
// none when it isn't; the render thread takes that up at the top of DrawLightingLab (RtApplyAddon). While rtAddonOn is true the helper's
// folder is the addon's and the ray tracing may run. Without it RtNoting() is false, the lab pass returns at once and the game's hooks
// for it pass straight through: the game goes on as it does without any of this code.
std::mutex rtAddonMutex;
std::optional<std::filesystem::path> rtAddonWanted;   // what SetRayTracingAddon last said (under rtAddonMutex)
std::atomic<bool> rtAddonChanged{false};
std::atomic<bool> rtAddonOn{false};
std::atomic<bool> rtAddonClosing{false};   // (switching it off is being carried out: the helper program may still be running)
#include "RtEnvironment.inl"
#include "RtTimeOfDay.inl"
std::string rtExportMaterialPath; // set after export_soup; the material colour table is written next to it when ready
std::string rtHelperFolder;   // where rthelper.exe lives: the Ray Tracing addon's folder (rtAddonOn), where the plugin starts it from itself
std::optional<glm::vec2> rtActorPickRequest; nlohmann::json rtActorLookRequest;   // test requests "pick_actor": [u,v] and "actor_look": {...}
std::string rtExportSoupPath; // request key "export_soup": folder to write the map's triangles to (positions + indices), then cleared
std::string labShaderSource=std::string(LIGHTING_LAB_SHADER)+LIGHTING_LAB_SHADER_MIDDLE+LIGHTING_LAB_SHADER_B;
void ReleaseLightingLab();
// Explicit material overrides. Empty means no custom reflection receivers.
std::map<std::string,glm::vec3> labReflectiveMaterials;
ID3D11Texture2D* labReceiverTexture=nullptr;
ID3D11RenderTargetView* labReceiverRTV=nullptr;
ID3D11ShaderResourceView* labReceiverSRV=nullptr;
ID3D11VertexShader* labReceiverVS=nullptr;
ID3D11PixelShader* labReceiverPS=nullptr;
ID3D11Buffer* labReceiverBuffer=nullptr;
UINT labReceiverWidth=0,labReceiverHeight=0;
std::mutex labMutex;
std::vector<LabLight> labLights;
std::vector<LabLight> rtExtraLights;   // custom lights past the first 8 (the traced scene-light path holds 8): published with the map lights (RtEmitters.inl)
std::vector<LabLight> labTestLights;
std::shared_ptr<const LabGeometry> labGeometry;
std::shared_ptr<const LabGeometry> uploadedLabGeometry;
ID3D11Buffer* labWorldVB=nullptr;
ID3D11Texture2D* labShadowTexture=nullptr;
ID3D11DepthStencilView* labShadowDSV[4]{};
ID3D11ShaderResourceView* labShadowSRV=nullptr;
ID3D11VertexShader* labShadowVS=nullptr;
ID3D11InputLayout* labShadowLayout=nullptr;
ID3D11Buffer* labShadowBuffer=nullptr;
ID3D11DepthStencilState* labShadowDepth=nullptr;
ID3D11RasterizerState* labShadowRaster=nullptr;
ID3D11SamplerState* labShadowSampler=nullptr;
constexpr UINT LAB_SHADOW_SIZE=1024;
bool labShadowValid[4]{};
glm::mat4 labShadowMatrices[4]{};
ID3D11VertexShader* labVS = nullptr;
ID3D11PixelShader* labPS = nullptr;
ID3D11Buffer* labBuffer = nullptr;
bool labTried = false;
std::string labStatus = "Disabled";
std::filesystem::path labCapturePath;
std::filesystem::path labCaptureAtPath; std::uint32_t labCaptureAtTick = 0;   // test request "capture_at": the first frame at or after a demo tick
float LabTriangleDistance(glm::vec3 origin, glm::vec3 ray, glm::vec3 a, glm::vec3 b, glm::vec3 c)
{
    const auto e1 = b - a, e2 = c - a, h = glm::cross(ray, e2);
    const float det = glm::dot(e1, h);
    if (std::abs(det) < 0.000001f) return FLT_MAX;
    const auto delta = origin - a;
    const float u = glm::dot(delta, h) / det;
    if (u < 0 || u > 1) return FLT_MAX;
    const auto q = glm::cross(delta, e1);
    const float v = glm::dot(ray, q) / det, t = glm::dot(e2, q) / det;
    return v >= 0 && u + v <= 1 && t > 0.01f ? t : FLT_MAX;
}

inline bool RtIsDecal(const LabGeometry::MaterialRange& range);
inline bool RtIsInvisible(const LabGeometry::MaterialRange& range);
struct RtMapMaterialHit {
    std::shared_ptr<const LabGeometry> mesh;
    std::size_t range = 0;
    float distance = FLT_MAX;
};

RtMapMaterialHit PickLabMaterialHit(glm::vec2 uv, bool editable)
{
    const auto view = Components::Tracking::GetView();
    RtMapMaterialHit hit;
    if (!view) return hit;
    std::shared_ptr<const LabGeometry> mesh;
    { std::lock_guard lock(labMutex); mesh = labGeometry; }
    if (!mesh) return hit;
    const auto ray = glm::normalize(view->axis[0] - view->axis[1] * ((uv.x * 2 - 1) * view->tanHalfFovX) +
                                    view->axis[2] * ((1 - uv.y * 2) * view->tanHalfFovY));
    for (std::size_t r = 0; r < mesh->materialRanges.size(); ++r) {
        const auto& range = mesh->materialRanges[r];
        if (editable && (range.material.empty() || RtIsDecal(range) || RtIsInvisible(range))) continue;
        const auto end = std::min(mesh->triangles.size(), std::size_t(range.first) + range.count);
        for (std::size_t i = range.first; i + 2 < end; i += 3) {
            const auto t = LabTriangleDistance(view->position, ray, mesh->triangles[i], mesh->triangles[i+1], mesh->triangles[i+2]);
            if (t < hit.distance) { hit.range = r; hit.distance = t; }
        }
    }
    if (hit.distance != FLT_MAX) hit.mesh = std::move(mesh);
    return hit;
}

std::string PickLabMaterial(glm::vec2 uv)
{
    const auto hit = PickLabMaterialHit(uv, false);
    return hit.mesh ? hit.mesh->materialRanges[hit.range].material : std::string{};
}
#include "RtPanTest.inl"
void SelectRtLedFromView(glm::vec2 uv);
void RequestRtWorldLook(const nlohmann::json& args);
// File-based diagnostic controls let render tests run without relying on mouse coordinates.
// This intentionally accepts only renderer settings, demo loading and a frame export.
void PollLightingLabRequest()
{
    if (!rtAddonOn.load(std::memory_order_relaxed)) return;   // (no addon, no ray tracing to set)
    RtPanStep();
    static ULONGLONG lastPoll=GetTickCount64();
    if (GetTickCount64()-lastPoll<1000) return;
    lastPoll=GetTickCount64();
    // The first pass reads iris\rt-startup.json (kept): how ray tracing comes up without anyone setting it up.
    static bool started=false;
    const auto startup=PathUtils::GetModPath()/"rt-startup.json";
    const bool starting=!std::exchange(started,true) && std::filesystem::exists(startup);
    const auto path=starting ? startup : PathUtils::GetModPath()/"lighting-lab-request.json";
    if (!std::filesystem::exists(path)) return;
    try {
        std::ifstream input(path);
        const auto request=nlohmann::json::parse(input); input.close();
        if(!starting) std::filesystem::remove(path);
        // (the helper is the addon's: a request can't point the plugin at another program)
        if(request.contains("helper_folder")) LOG_WARN("Ray tracing: \"helper_folder\" is no longer read, the helper comes with the Ray Tracing addon");
        if(request.contains("reload_shader")) {
            const std::filesystem::path shaderPath=request["reload_shader"].get<std::string>();
            if(std::filesystem::file_size(shaderPath)>1024*1024)throw std::runtime_error("Shader source exceeds 1 MB");
            std::ifstream shaderFile(shaderPath,std::ios::binary);
            std::string source((std::istreambuf_iterator<char>(shaderFile)),std::istreambuf_iterator<char>());
            if(source.empty())throw std::runtime_error("Empty shader source");
            ReleaseLightingLab();labShaderSource=std::move(source);
        }
        if(request.contains("export_soup"))rtExportSoupPath=request["export_soup"].get<std::string>();
        if(request.contains("dvars") && request["dvars"].is_object()) {   // test helper: {"r_fullbright":1}. Integers set int32, other numbers set a float.
            for(const auto& [name,value]:request["dvars"].items()) {
                auto dvar=Mod::GetGameInterface()->GetDvar(name);
                if(!dvar || !dvar->value){LOG_WARN("Lighting lab: dvar {} not found",name);continue;}
                if(value.is_number_integer())dvar->value->int32=value.get<int>(); else if(value.is_number())dvar->value->floating_point=value.get<float>();
                LOG_INFO("Lighting lab: dvar {} set to {}",name,value.dump());
            }
        }
        labSettings.enabled=request.value("enabled",labSettings.enabled);
        labSettings.fixtures=request.value("fixtures",labSettings.fixtures);
        labSettings.diagnostic=request.value("diagnostic",labSettings.diagnostic);
        labSettings.shadows=request.value("shadows",labSettings.shadows);
        labSettings.shadowDiagnostic=request.value("shadow_view",labSettings.shadowDiagnostic);
        labSettings.materialDiagnostic=request.value("material_view",labSettings.materialDiagnostic);
        labSettings.depthProbe=request.value("depth_probe",labSettings.depthProbe);
        if(request.contains("reflective_materials")) {
            labReflectiveMaterials.clear();
            for(const auto& [name,value]:request["reflective_materials"].items()) {
                if(name.empty() || name.size()>128)continue;
                labReflectiveMaterials[name]={std::clamp(value.value("reflectivity",0.0f),0.0f,1.0f),std::clamp(value.value("roughness",0.4f),0.0f,1.0f),std::clamp(value.value("wetness",0.0f),0.0f,1.0f)};
            }
        }
        if (request.contains("rt_world_look")) RequestRtWorldLook(request["rt_world_look"]);
        if(request.contains("pick_material")) {
            const auto& uv=request["pick_material"];
            const auto name=PickLabMaterial({std::clamp(uv.at(0).get<float>(),0.0f,1.0f),std::clamp(uv.at(1).get<float>(),0.0f,1.0f)});
            if(!name.empty())labReflectiveMaterials[name]={0.5f,0.4f,0.0f};
        }
        if(request.contains("export_materials")) {
            std::shared_ptr<const LabGeometry> mesh;{std::lock_guard lock(labMutex);mesh=labGeometry;}
            nlohmann::json list=nlohmann::json::object();
            if(mesh)for(const auto& range:mesh->materialRanges)list[range.material]=list.value(range.material,0u)+range.count/3;
            std::ofstream out(request["export_materials"].get<std::string>());out<<list.dump(2);
        }
        rtSettings.enabled=request.value("rt_enabled",rtSettings.enabled);
        rtSettings.debugView=std::clamp(request.value("rt_view",rtSettings.debugView),0,11);
        rtSettings.sunAzimuth=std::clamp(request.value("rt_sun_azimuth",rtSettings.sunAzimuth),0.0f,360.0f);
        rtSettings.sunElevation=std::clamp(request.value("rt_sun_elevation",rtSettings.sunElevation),1.0f,90.0f);
        rtSettings.shadowDarkness=std::clamp(request.value("rt_shadow_darkness",rtSettings.shadowDarkness),0.0f,1.0f);
        rtSettings.skyIntensity=std::clamp(request.value("rt_sky_intensity",rtSettings.skyIntensity),0.0f,4.0f);
        rtSettings.actors = request.value("rt_actors", rtSettings.actors);
        rtSettings.autoReflect = std::clamp(request.value("rt_auto_reflect", rtSettings.autoReflect), 0.0f, 2.0f);
        rtSettings.matteSheen = std::clamp(request.value("rt_matte_sheen", rtSettings.matteSheen), 0.0f, 1.0f);
        rtSettings.keepEffects = request.value("rt_keep_effects", rtSettings.keepEffects);
        rtSettings.hideParticles = request.value("rt_hide_particles", rtSettings.hideParticles);
        rtSettings.particleLight = std::clamp(request.value("rt_particle_light", rtSettings.particleLight), 0.0f, 1.0f);
        rtSettings.smokeOcclusion = request.value("rt_smoke_occlusion", rtSettings.smokeOcclusion);
        rtSettings.smokeDensity = std::clamp(request.value("rt_smoke_density", rtSettings.smokeDensity), 0.0f, 8.0f);
        rtSettings.smokeThickness = std::clamp(request.value("rt_smoke_thickness", rtSettings.smokeThickness), 20.0f, 1000.0f);
        rtSettings.flashSoftness = std::clamp(request.value("rt_flash_softness", rtSettings.flashSoftness), 0.0f, 1.0f);
        rtSettings.stableReflections = request.value("rt_stable_reflections", rtSettings.stableReflections);
        rtSettings.specularAA = request.value("rt_specular_aa",rtSettings.specularAA);
        rtSettings.gtao=request.value("rt_gtao",rtSettings.gtao);
        rtSettings.gtso=request.value("rt_gtso",rtSettings.gtso);
        rtSettings.occlusionPreview=request.value("rt_occlusion_preview",rtSettings.occlusionPreview);
        rtSettings.reflectHistory = request.value("rt_reflect_history", rtSettings.reflectHistory);
        rtSettings.reflectFrames = std::clamp(request.value("rt_reflect_frames", rtSettings.reflectFrames), 1.0f, 32.0f);
        rtSettings.reflectClamp = std::clamp(request.value("rt_reflect_clamp", rtSettings.reflectClamp), 0.0f, 8.0f);
        rtSettings.reflectScreen = request.value("rt_reflect_screen", rtSettings.reflectScreen);
        rtSettings.ledVideo = request.value("rt_led_video", rtSettings.ledVideo);
        rtSettings.ledFrame = std::max(-1, request.value("rt_led_frame", rtSettings.ledFrame));
        rtSettings.ledAudioStatus |= request.value("rt_led_audio_status", false);
        if (request.contains("rt_led_pick")) {
            const auto& uv = request["rt_led_pick"];
            SelectRtLedFromView({uv.at(0).get<float>(), uv.at(1).get<float>()});
        }
        rtSettings.reflectPlane = request.value("rt_reflect_plane", rtSettings.reflectPlane);
        rtSettings.looseContact = request.value("rt_loose_contact", rtSettings.looseContact);
        rtSettings.localLights = request.value("rt_local_lights", rtSettings.localLights);
        rtSettings.actorEveryFrame = request.value("rt_actor_every_frame", rtSettings.actorEveryFrame);
        rtSettings.actorDelay = request.value("rt_actor_delay", rtSettings.actorDelay);
        rtSettings.cleanPicture = request.value("rt_clean_picture", rtSettings.cleanPicture);
        rtSettings.gameFlares = request.value("rt_game_flares", rtSettings.gameFlares);
        rtSettings.helperAutoStart = request.value("rt_helper_autostart", rtSettings.helperAutoStart);
        rtSettings.helperRate = std::clamp(request.value("rt_helper_rate", rtSettings.helperRate), 0, 240);
        rtSettings.helperShare = std::clamp(request.value("rt_helper_share", rtSettings.helperShare), 5, 100);
        rtSettings.helperSync = request.value("rt_helper_sync", rtSettings.helperSync);
        rtSettings.actorBlend = request.value("rt_actor_blend", rtSettings.actorBlend);
        rtSettings.actorSmooth = std::clamp(request.value("rt_actor_smooth", rtSettings.actorSmooth), 0.0f, 1.0f);
        rtSettings.actorShine = std::clamp(request.value("rt_actor_shine", rtSettings.actorShine), 0.0f, 2.0f);
        rtSettings.outlineClean = request.value("rt_outline_clean", rtSettings.outlineClean);
        rtSettings.waterProbe = request.value("rt_water_probe", rtSettings.waterProbe);
        rtSettings.actorGBuffer = request.value("rt_actor_gbuffer", rtSettings.actorGBuffer);
        rtSettings.camoFromGame = request.value("rt_camo_from_game", rtSettings.camoFromGame);
        rtSettings.actorMaterials = request.value("rt_actor_materials", rtSettings.actorMaterials);
        rtSettings.viewmodel = request.value("rt_viewmodel", rtSettings.viewmodel);
        rtSettings.playerViewGuns = request.value("rt_player_view_guns", rtSettings.playerViewGuns);
        rtSettings.unseenLights = request.value("rt_unseen_lights", rtSettings.unseenLights);
        rtSettings.frameLock = request.value("rt_frame_lock", rtSettings.frameLock);
        rtSettings.pathTrace = false;   // the helper has no path tracer in this version
        rtSettings.pathExposure = std::clamp(request.value("rt_path_exposure", rtSettings.pathExposure), -6.0f, 6.0f);
        rtSettings.pathGlow = std::clamp(request.value("rt_path_glow", rtSettings.pathGlow), 0.0f, 16.0f);
        ReadRtLookValues(request);
        rtSettings.normalStrength = std::clamp(request.value("rt_normal_strength", rtSettings.normalStrength), 0.0f, 3.0f);
        rtSettings.normalFlip = request.value("rt_normal_flip", rtSettings.normalFlip);
        if (request.contains("rt_match_map")) { rtSettings.sunFromMap = rtSettings.skyAuto = request["rt_match_map"].get<bool>(); }
        rtSettings.sunMapScale = std::clamp(request.value("rt_sun_map_scale", rtSettings.sunMapScale), 0.0f, 50.0f);
        rtSettings.sunMapFlip = request.value("rt_sun_map_flip", rtSettings.sunMapFlip);
        if (request.contains("rt_sky_auto")) rtSettings.skyAuto = request["rt_sky_auto"].get<bool>();
        if (request.contains("rt_sun_from_map")) rtSettings.sunFromMap = request["rt_sun_from_map"].get<bool>();
        if (request.contains("rt_hdri")) {
            auto path = std::filesystem::path(request["rt_hdri"].get<std::string>());
            if (!path.empty() && path.is_relative()) path = PathUtils::GetModPath() / path;
            if (SetRtEnvironment(path)) rtSettings.environmentPath = std::move(path);
        }
        const float yaw = std::remainder(request.value("rt_hdri_rotation", rtSettings.environmentRotation), 360.0f);
        const float ev = std::clamp(request.value("rt_hdri_exposure", rtSettings.environmentExposure), -16.0f, 16.0f);
        const float fogGain = std::clamp(request.value("rt_hdri_fog", rtSettings.environmentFog), 0.0f, 4.0f);
        rtEnvironmentHistoryReset = rtEnvironmentHistoryReset || request.contains("rt_hdri") ||
            yaw != rtSettings.environmentRotation || ev != rtSettings.environmentExposure;
        rtSettings.environmentRotation = yaw;
        rtSettings.environmentExposure = ev;
        rtSettings.environmentFog = fogGain;
        rtSettings.mapGain=std::clamp(request.value("rt_map_gain",rtSettings.mapGain),0.0f,8.0f);
        rtSettings.mapSoftness=std::clamp(request.value("rt_map_softness",rtSettings.mapSoftness),0.0f,4.0f);
        rtSettings.mapSamples=std::clamp(request.value("rt_map_samples",rtSettings.mapSamples),1,8);
        rtSettings.mapShadows=request.value("rt_map_shadows",rtSettings.mapShadows);
        rtSettings.useNativeLights=request.value("rt_use_native_lights",rtSettings.useNativeLights);
        rtSettings.mapVisibleOnly=request.value("rt_map_visible_only",rtSettings.mapVisibleOnly);
        rtSettings.emitterGain=std::clamp(request.value("rt_emitter_gain",rtSettings.emitterGain),0.0f,64.0f);
        if(request.contains("rt_map_source_radii")) {
            std::map<unsigned,float> radii;
            for(const auto& [key,value]:request.at("rt_map_source_radii").items()) {
                std::size_t parsed=0;
                const auto index=std::stoul(key,&parsed);
                if(parsed==key.size() && index<4096 && value.is_number())
                    radii[static_cast<unsigned>(index)]=std::clamp(value.get<float>(),0.0f,100.0f);
            }
            rtSettings.mapSourceOverrides=std::move(radii);
        }
        if(request.contains("export_map_lights")) {
            nlohmann::json output=nlohmann::json::array();
            std::shared_ptr<const LabGeometry> mesh;{std::lock_guard lock(labMutex);mesh=labGeometry;}
            if(mesh) for(const auto& light:mesh->staticLights) {
                const auto& p=light.positionRadius;const auto& d=light.directionOuter;const auto& c=light.colorInner;
                output.push_back({{"index",light.assetIndex},{"position",{p.x,p.y,p.z}},{"range",p.w},
                    {"direction",{d.x,d.y,d.z}},{"outer_cosine",d.w},{"color",{c.x,c.y,c.z}},
                    {"source_radius_estimate",light.sourceRadius}});
            }
            std::ofstream out(request["export_map_lights"].get<std::string>());out<<output.dump(2);
        }
        rtSettings.fogSun=std::clamp(request.value("rt_fog_sun",rtSettings.fogSun),0.0f,10.0f);
        rtSettings.gbSkip=request.value("rt_gb_skip",rtSettings.gbSkip);
        rtSettings.helper=request.value("rt_helper",rtSettings.helper);
        rtSettings.giRays=std::clamp(request.value("rt_gi_rays",rtSettings.giRays),1,16);
        rtSettings.sunRays=std::clamp(request.value("rt_sun_rays",rtSettings.sunRays),1,8);
        rtSettings.bounce=std::clamp(request.value("rt_bounce",rtSettings.bounce),0.0f,4.0f);
        rtSettings.exposureEV=std::clamp(request.value("rt_exposure",rtSettings.exposureEV),-6.0f,6.0f);
        rtSettings.adaptiveExposure=request.value("rt_adaptive_exposure",rtSettings.adaptiveExposure);
        rtSettings.exposureLock=request.value("rt_exposure_lock",rtSettings.exposureLock);
        if (request.value("rt_report_exposure",false))
            LOG_INFO("RT exposure: adaptive {}, locked {}, meter {:.2f} EV, manual {:.2f} EV",
                     rtSettings.adaptiveExposure, rtSettings.exposureLock, rtAdaptedEV, rtSettings.exposureEV);
        rtSettings.cinematicGrade=request.value("rt_grade",rtSettings.cinematicGrade);
        rtSettings.blenderFilmic=request.value("rt_blender_filmic",rtSettings.blenderFilmic);
        rtSettings.gradeGameColor=request.value("rt_grade_game_color",rtSettings.gradeGameColor);
        rtSettings.replaceNativeFilmGrade=request.value("rt_grade_replace_native",rtSettings.replaceNativeFilmGrade);
        rtSettings.gradeWarmth=std::clamp(request.value("rt_grade_warmth",rtSettings.gradeWarmth),-1.0f,1.0f);
        rtSettings.gradeTint=std::clamp(request.value("rt_grade_tint",rtSettings.gradeTint),-1.0f,1.0f);
        rtSettings.gradeContrast=std::clamp(request.value("rt_grade_contrast",rtSettings.gradeContrast),0.8f,1.4f);
        rtSettings.gradeSaturation=std::clamp(request.value("rt_grade_saturation",rtSettings.gradeSaturation),0.0f,1.4f);
        rtSettings.gradeClarity=std::clamp(request.value("rt_grade_clarity",rtSettings.gradeClarity),0.0f,1.0f);
        rtSettings.gradeSeparation=std::clamp(request.value("rt_grade_separation",rtSettings.gradeSeparation),0.0f,1.0f);
        rtSettings.sunSoftness=std::clamp(request.value("rt_sun_softness",rtSettings.sunSoftness),0.05f,6.0f);
        rtSettings.sunStrength=std::clamp(request.value("rt_sun_strength",rtSettings.sunStrength),0.0f,4.0f);
        labSettings.depthSource=std::clamp(request.value("depth_mode",labSettings.depthSource),0,2);
        labSettings.density=std::clamp(request.value("density",labSettings.density),0.0f,0.004f);
        labSettings.gain=std::clamp(request.value("gain",labSettings.gain),0.0f,10.0f);
        labSettings.surface=std::clamp(request.value("surface",labSettings.surface),0.0f,1.0f);
        labSettings.ambient=std::clamp(request.value("ambient",labSettings.ambient),0.0f,0.5f);
        labSettings.anisotropy=std::clamp(request.value("anisotropy",labSettings.anisotropy),-0.75f,0.75f);
        labSettings.steps=std::clamp(request.value("steps",labSettings.steps),16,128);
        labSettings.noise=std::clamp(request.value("noise",labSettings.noise),0.0f,1.0f);
        labSettings.noiseScale=std::clamp(request.value("noise_scale",labSettings.noiseScale),0.001f,0.05f);
        labSettings.heightFalloff=std::clamp(request.value("height_falloff",labSettings.heightFalloff),0.0f,0.02f);
        labSettings.fogHeight=std::clamp(request.value("fog_height",labSettings.fogHeight),-10000.0f,10000.0f);
        labSettings.reflectionStrength=std::clamp(request.value("reflections",labSettings.reflectionStrength),0.0f,1.0f);
        labSettings.roughness=std::clamp(request.value("roughness",labSettings.roughness),0.0f,1.0f);
        labSettings.floorHeight=std::clamp(request.value("floor_height",labSettings.floorHeight),-10000.0f,10000.0f);
        if(request.contains("camera")) {
            const auto& item=request["camera"];
            auto& manager=Components::CameraManager::Get();manager.SetActiveCamera(Components::Camera::Mode::Free);
            auto& camera=manager.GetActiveCamera();
            auto vector3=[](const nlohmann::json& a) {return glm::vec3(a.at(0).get<float>(),a.at(1).get<float>(),a.at(2).get<float>());};
            camera->GetPosition()=vector3(item.at("position"));
            camera->SetForwardVector(glm::normalize(vector3(item.at("direction"))));
            camera->GetFov()=std::clamp(item.value("fov",90.0f),20.0f,120.0f);
        }
        if(request.contains("camera_mode")) {   // "first_person", "third_person" or "free" (after "camera", which picks free)
            const auto mode=request["camera_mode"].get<std::string>();
            auto& manager=Components::CameraManager::Get();
            if(mode=="first_person") manager.SetActiveCamera(Components::Camera::Mode::FirstPerson);
            else if(mode=="third_person") manager.SetActiveCamera(Components::Camera::Mode::ThirdPerson);
            else if(mode=="free") manager.SetActiveCamera(Components::Camera::Mode::Free);
        }
        if(request.contains("pan")) RtPanStart(request["pan"]);
        if(request.contains("seek_ms") && Mod::GetGameInterface()->GetGameState()==Types::GameState::InDemo)
            Components::Playback::SeekTimeline(std::clamp<std::int64_t>(request["seek_ms"].get<std::int64_t>(),0,Components::Playback::GetTimelineEnd()));
        if(request.contains("play") && Mod::GetGameInterface()->GetGameState()==Types::GameState::InDemo) {
            const bool play=request["play"].get<bool>();
            if(play==Components::Playback::IsPaused()) Components::Playback::TogglePaused();
            Mod::GetGameInterface()->RunConfig(play?"demo_pause 0":"demo_pause 1");
        }
        if(request.contains("pick_actor")) rtActorPickRequest=glm::vec2(request["pick_actor"].at(0).get<float>(),request["pick_actor"].at(1).get<float>());
        if(request.contains("actor_look")) rtActorLookRequest=request["actor_look"];
        if(request.contains("weapon_report")) rtWeaponReportWanted=true;
        if(request.contains("report")) LOG_INFO("Report: timeline tick {}, paused {}",Components::Playback::GetTimelineTick(),Components::Playback::IsPaused());
        if(request.contains("lights")) {
            labTestLights.clear();
            for(const auto& item:request["lights"]) {
                if(labTestLights.size()==8)break;
                auto vector3=[](const nlohmann::json& a) {return glm::vec3(a.at(0).get<float>(),a.at(1).get<float>(),a.at(2).get<float>());};
                LabLight light;light.position=vector3(item.at("position"));light.direction=glm::normalize(vector3(item.at("direction")));
                light.color=glm::clamp(vector3(item.at("color")),glm::vec3(0),glm::vec3(20));
                light.radius=std::clamp(item.value("radius",1400.0f),16.0f,10000.0f);
                const float half=glm::radians(std::clamp(item.value("cone",56.0f),2.0f,170.0f)*0.5f);
                light.outerCos=std::cos(half);light.innerCos=std::cos(half*0.7f);
                if(!std::isfinite(light.position.x) || !std::isfinite(light.position.y) || !std::isfinite(light.position.z) || !std::isfinite(light.direction.x))continue;
                labTestLights.push_back(light);
            }
        }
        if (request.contains("demo"))
            UI::UIManager::Get().GetUIComponent<UI::DemoLoader>(UI::Component::DemoLoader)->Play(request["demo"].get<std::string>());
        if (request.contains("test_map")) {
            const auto map=request["test_map"].get<std::string>();
            if (map.starts_with("mp_") && map.size()<64 && map.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_")==std::string::npos)
                Mod::GetGameInterface()->RunConfig("devmap "+map);
        }
        if (request.contains("pause") && Mod::GetGameInterface()->GetGameState() == Types::GameState::InDemo) {
            const bool paused = request["pause"].get<bool>();
            if (Components::Playback::IsPaused() != paused) Components::Playback::TogglePaused();
            Mod::GetGameInterface()->RunConfig(paused ? "demo_pause 1" : "demo_pause 0");
        }
        fxLegacyDepth = request.value("rt_fx_legacy_depth", fxLegacyDepth);
        fxDebugLayer = std::clamp(request.value("rt_fx_inspect", fxDebugLayer), 0, 1);
        if (request.contains("capture")) labCapturePath=request["capture"].get<std::string>();
        if (request.contains("capture_at")) { labCaptureAtTick=request["capture_at"].at("tick").get<std::uint32_t>(); labCaptureAtPath=request["capture_at"].at("path").get<std::string>(); }
        LOG_INFO("Lighting lab request: {}",request.dump());
        if(starting) LoadRtLookSettings();   // what was saved from the menu goes over the startup values
    } catch(const std::exception& e) { LOG_ERROR("Lighting lab request failed: {}",e.what()); }
}
void CaptureLightingLabFrame()
{
    RtPanCapture();
    if (labCapturePath.empty()) return;
    const auto path=std::exchange(labCapturePath,{});
    const bool ok=ReadFrame([&](const std::uint8_t* pixels,std::uint32_t pitch,std::uint32_t width,std::uint32_t height) {
        BITMAPFILEHEADER header{}; BITMAPINFOHEADER info{};
        header.bfType=0x4d42; header.bfOffBits=sizeof(header)+sizeof(info);
        header.bfSize=header.bfOffBits+width*height*4;
        info.biSize=sizeof(info); info.biWidth=width; info.biHeight=-static_cast<LONG>(height);
        info.biPlanes=1; info.biBitCount=32; info.biCompression=BI_RGB;
        std::ofstream out(path,std::ios::binary);
        out.write(reinterpret_cast<const char*>(&header),sizeof(header));
        out.write(reinterpret_cast<const char*>(&info),sizeof(info));
        const bool rgba=GetFramePixelFormat()=="rgba";
        std::vector<std::uint8_t> row(width*4);
        for (std::uint32_t y=0;y<height;++y) {
            std::memcpy(row.data(),pixels+y*pitch,row.size());
            if(rgba) for(std::uint32_t x=0;x<width;++x) std::swap(row[x*4],row[x*4+2]);
            out.write(reinterpret_cast<const char*>(row.data()),row.size());
        }
        if(!out) throw std::runtime_error("Frame export failed");
    });
    LOG_INFO("Lighting lab frame export {}: {} ({})",ok?"OK":"FAILED",path.string(),labStatus);
    if(const auto view=Components::Tracking::GetView())
        LOG_INFO("Lighting lab camera: eye {} {} {}, forward {} {} {}, FOV tangents {} {}",
            view->position.x,view->position.y,view->position.z,view->axis[0].x,view->axis[0].y,view->axis[0].z,view->tanHalfFovX,view->tanHalfFovY);
}
struct LabConstants
{
    glm::vec4 eye, forward, left, up, fog, options, look, medium, reflection;
    struct Light { glm::vec4 positionRadius, directionOuter, colorInner; glm::mat4 worldToShadow; glm::vec4 shadow; } lights[8];
};
static_assert(sizeof(LabConstants) == 1168);
ID3D11PixelShader* labClarityPS = nullptr;
bool labClarityTried = false;
ID3D11PixelShader* labEdgePS = nullptr;   // psEdges: resolves silhouettes of the composite with the multisampled depth
bool labEdgeTried = false;
// RtOutlineRepair.inl: each in two builds, [0] for the game's depth multisampled (its anti-aliasing on), [1] for a plain depth texture
ID3D11PixelShader* labRepairPS[2] = {};   // rims where captured shapes differ from the drawn ones
bool labRepairTried[2] = {};
ID3D11PixelShader* labRimPS[2] = {};      // water beside an edge that came out far brighter than the water around it
bool labRimTried[2] = {};
ID3D11Query* labRimQuery[4] = {}; bool labRimQueryOpen[4] = {}; unsigned labRimQueryNext = 0, labRimFrames = 0; unsigned long long labRimPixels = 0;   // pixels the pass changed (an occlusion count, for the log)
ID3D11Texture2D* labGameCopy = nullptr; ID3D11ShaderResourceView* labGameCopyView = nullptr;
Microsoft::WRL::ComPtr<ID3D11PixelShader> rtViewmodelPS;
Microsoft::WRL::ComPtr<ID3D11Buffer> rtViewmodelCB;
Microsoft::WRL::ComPtr<ID3D11RenderTargetView> rtViewmodelLitTarget;
Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> rtViewmodelLit;
UINT rtViewmodelWidth=0, rtViewmodelHeight=0;
bool rtViewmodelCompileFailed=false;
void ReleaseRtScene();
void ReleaseRtWaterProbe();   // RtWaterProbe.inl
void ReleaseRtCapture();      // RtCapture.inl
void RtCaptureRequest();
long long RtCaptureMsLeft();
void ReleaseLightingLab()
{
    labOwnsFilmGrade.store(false);
    ReleaseLabFilmtweaks();
    labOwnsCustomLights.store(false);
    labSuppressesNativeLights.store(false);
    ReleaseRtScene();
    ReleaseRtWaterProbe();
    ReleaseRtCapture();
    rtViewmodelWanted=false;
    rtViewmodel={};
    rtViewmodelPS.Reset(); rtViewmodelCB.Reset(); rtViewmodelLitTarget.Reset(); rtViewmodelLit.Reset();
    rtViewmodelCompileFailed=false;
    SafeRelease(labClarityPS);
    labClarityTried = false;
    SafeRelease(labEdgePS);
    labEdgeTried = false;
    SafeRelease(labGameCopyView); SafeRelease(labGameCopy);
    for (auto& shader : labRepairPS) SafeRelease(shader);
    for (auto& tried : labRepairTried) tried = false;
    for (auto& shader : labRimPS) SafeRelease(shader);
    for (auto& tried : labRimTried) tried = false;
    for (auto& query : labRimQuery) SafeRelease(query);
    for (auto& open : labRimQueryOpen) open = false;
    labRimQueryNext = 0; labRimFrames = 0; labRimPixels = 0;
    SafeRelease(labReceiverTexture);SafeRelease(labReceiverRTV);SafeRelease(labReceiverSRV);
    SafeRelease(labReceiverVS);SafeRelease(labReceiverPS);SafeRelease(labReceiverBuffer);
    labReceiverWidth=labReceiverHeight=0;
    SafeRelease(labVS); SafeRelease(labPS); SafeRelease(labBuffer);
    SafeRelease(labWorldVB); uploadedLabGeometry.reset();
    for(auto& dsv:labShadowDSV)SafeRelease(dsv);
    SafeRelease(labShadowSRV);SafeRelease(labShadowTexture);SafeRelease(labShadowVS);
    SafeRelease(labShadowLayout);SafeRelease(labShadowBuffer);SafeRelease(labShadowDepth);
    SafeRelease(labShadowRaster);SafeRelease(labShadowSampler);
    labTried = false;
    for(auto& valid:labShadowValid)valid=false;
}
struct LabCompiledShaders {
    Microsoft::WRL::ComPtr<ID3DBlob> vertex, pixel;
    std::string error;
    bool cached=false;
};
std::future<LabCompiledShaders> labShaderJob;
std::string labShaderJobSource;
std::string labRejectedShaderCache;

std::filesystem::path LabShaderCachePath(std::string_view source)
{
    std::uint64_t hash=14695981039346656037ull;
    for (unsigned char c : source) {
        if (c=='\r') continue;   // source can also come from an extracted Windows text file
        hash=(hash^c)*1099511628211ull;
    }
    return PathUtils::GetModPath()/"rt-shader-cache"/std::format("o3-sm41-v1-{:016x}",hash);
}

bool ReadLabShaderCache(const std::filesystem::path& path, ID3DBlob** out)
{
    std::error_code error;
    const auto size=std::filesystem::file_size(path,error);
    if(error || size<32 || size>4*1024*1024) return false;
    std::ifstream file(path,std::ios::binary);
    if(!file) return false;
    std::vector<char> bytes(static_cast<size_t>(size));
    if(!file.read(bytes.data(),static_cast<std::streamsize>(bytes.size()))) return false;
    *out=new RtFileBlob(std::move(bytes));
    return true;
}

void SaveLabShaderCache(const std::filesystem::path& path, ID3DBlob* code)
{
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(),error);
    if(error) return;
    auto pending=path;
    pending+=std::format(".{}.tmp",GetCurrentProcessId());
    {
        std::ofstream file(pending,std::ios::binary | std::ios::trunc);
        file.write(static_cast<const char*>(code->GetBufferPointer()),static_cast<std::streamsize>(code->GetBufferSize()));
        file.close();
        if(!file) {
            std::filesystem::remove(pending,error);
            return;
        }
    }
    if(!MoveFileExW(pending.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING))
        std::filesystem::remove(pending,error);
}

bool MakeLightingLab()
{
    if (labTried) return labPS && labVS && labBuffer;
    if (labShaderJob.valid() && labShaderJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return false;

    LabCompiledShaders shaders;
    if (labShaderJob.valid()) shaders=labShaderJob.get();
    if (!shaders.vertex || !shaders.pixel || labShaderJobSource!=labShaderSource) {
        if (!shaders.error.empty() && labShaderJobSource==labShaderSource) {
            labTried=true;
            labStatus=shaders.error;
            LOG_ERROR("Lighting lab: {}",labStatus);
            return false;
        }
        labShaderJobSource=labShaderSource;
        labStatus="Preparing ray-traced shaders. A first compile can take a few minutes.";
        const bool readCache=labRejectedShaderCache!=labShaderJobSource;
        labShaderJob=std::async(std::launch::async,[source=labShaderJobSource,readCache] {
            LabCompiledShaders result;
            auto vsPath=LabShaderCachePath(source);
            auto psPath=vsPath;
            vsPath+=L".vs";
            psPath+=L".ps";
            if (readCache && ReadLabShaderCache(vsPath,result.vertex.GetAddressOf()) &&
                ReadLabShaderCache(psPath,result.pixel.GetAddressOf())) {
                result.cached=true;
                return result;
            }
            result.vertex.Reset();
            result.pixel.Reset();
            LOG_INFO("Lighting lab: compiling scene shaders in the background");
            auto compile = [&](const char* entry,const char* target,ID3DBlob** out) {
                Microsoft::WRL::ComPtr<ID3DBlob> errors;
                const auto hr=RtCompile(source.data(),source.size(),"LightingLab",nullptr,nullptr,entry,
                    target,D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3,0,out,errors.GetAddressOf());
                if(FAILED(hr))
                    result.error=errors ? static_cast<const char*>(errors->GetBufferPointer()) : "Shader compilation failed";
                return SUCCEEDED(hr);
            };
            if(compile("vs","vs_4_0",result.vertex.GetAddressOf()) &&
               compile("ps","ps_4_1",result.pixel.GetAddressOf())) {
                SaveLabShaderCache(vsPath,result.vertex.Get());
                SaveLabShaderCache(psPath,result.pixel.Get());
            }
            {   // The compile leaves address space reserved (130 MB of the 32-bit game's on the nightclub, and none of it handed back): the
                // heap is asked to give back what it can, and the log says how much that was, so the next compile shows whether it helps.
                const auto before=Faults::ReadMemory();
                HeapCompact(GetProcessHeap(),0);
                const auto after=Faults::ReadMemory();
                LOG_INFO("Lighting lab: after the compile {} MB of address space were free (largest block {} MB), {} MB (largest block {} MB) once the heap gave back what it could",
                    before.freeAddressSpace>>20,before.largestFreeBlock>>20,after.freeAddressSpace>>20,after.largestFreeBlock>>20);
            }
            return result;
        });
        return false;
    }

    const bool madeShaders=SUCCEEDED(device->CreateVertexShader(shaders.vertex->GetBufferPointer(),shaders.vertex->GetBufferSize(),nullptr,&labVS))
        && SUCCEEDED(device->CreatePixelShader(shaders.pixel->GetBufferPointer(),shaders.pixel->GetBufferSize(),nullptr,&labPS));
    if(!madeShaders && shaders.cached) {
        SafeRelease(labVS); SafeRelease(labPS);
        labRejectedShaderCache=labShaderSource;
        LOG_WARN("Lighting lab: cached bytecode rejected; recompiling from source");
        return false;
    }
    labTried=true;
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth=sizeof(LabConstants); desc.Usage=D3D11_USAGE_DYNAMIC;
    desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER; desc.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
    const bool ok=madeShaders && SUCCEEDED(device->CreateBuffer(&desc,nullptr,&labBuffer));
    if(!ok) {
        SafeRelease(labVS); SafeRelease(labPS); SafeRelease(labBuffer);
        labStatus="Could not create the ray-tracing shaders or constants.";
        LOG_ERROR("Lighting lab: {}",labStatus);
    } else {
        labStatus="Scene shaders ready. Preparing the ray-traced scene.";
        LOG_INFO("Lighting lab: scene shaders ready{}",shaders.cached ? " (disk cache)" : "");
    }
    return ok;
}
bool MakeLabShadows()
{
    if(labShadowTexture)return labShadowVS && labShadowBuffer && labShadowSRV;
    D3D11_TEXTURE2D_DESC td{};
    td.Width=td.Height=LAB_SHADOW_SIZE;td.MipLevels=1;td.ArraySize=4;
    td.Format=DXGI_FORMAT_R32_TYPELESS;td.SampleDesc.Count=1;
    td.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;
    if(FAILED(device->CreateTexture2D(&td,nullptr,&labShadowTexture)))return false;
    for(UINT i=0;i<4;++i) {
        D3D11_DEPTH_STENCIL_VIEW_DESC d{};d.Format=DXGI_FORMAT_D32_FLOAT;
        d.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2DARRAY;d.Texture2DArray.FirstArraySlice=i;d.Texture2DArray.ArraySize=1;
        if(FAILED(device->CreateDepthStencilView(labShadowTexture,&d,&labShadowDSV[i])))return false;
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC sr{};sr.Format=DXGI_FORMAT_R32_FLOAT;
    sr.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2DARRAY;sr.Texture2DArray.MipLevels=1;sr.Texture2DArray.ArraySize=4;
    if(FAILED(device->CreateShaderResourceView(labShadowTexture,&sr,&labShadowSRV)))return false;
    ID3DBlob *code=nullptr,*errors=nullptr;
    auto hr=RtCompile(labShaderSource.data(),labShaderSource.size(),"LabShadow",nullptr,nullptr,"shadowVS","vs_4_0",D3DCOMPILE_ENABLE_STRICTNESS,0,&code,&errors);
    if(FAILED(hr)) {LOG_ERROR("Custom shadow VS: {}",errors?static_cast<const char*>(errors->GetBufferPointer()):"failed");SafeRelease(errors);return false;}
    SafeRelease(errors);
    const D3D11_INPUT_ELEMENT_DESC element{"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0};
    bool ok=SUCCEEDED(device->CreateVertexShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&labShadowVS))
        && SUCCEEDED(device->CreateInputLayout(&element,1,code->GetBufferPointer(),code->GetBufferSize(),&labShadowLayout));
    SafeRelease(code);
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=64;bd.Usage=D3D11_USAGE_DYNAMIC;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;bd.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
    ok=ok && SUCCEEDED(device->CreateBuffer(&bd,nullptr,&labShadowBuffer));
    D3D11_DEPTH_STENCIL_DESC ds{};ds.DepthEnable=TRUE;ds.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;ds.DepthFunc=D3D11_COMPARISON_LESS;
    ok=ok && SUCCEEDED(device->CreateDepthStencilState(&ds,&labShadowDepth));
    D3D11_RASTERIZER_DESC rs{};rs.FillMode=D3D11_FILL_SOLID;rs.CullMode=D3D11_CULL_NONE;rs.DepthClipEnable=TRUE;rs.DepthBias=100;rs.SlopeScaledDepthBias=1;
    ok=ok && SUCCEEDED(device->CreateRasterizerState(&rs,&labShadowRaster));
    D3D11_SAMPLER_DESC sm{};sm.Filter=D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
    sm.AddressU=sm.AddressV=sm.AddressW=D3D11_TEXTURE_ADDRESS_BORDER;
    sm.BorderColor[0]=sm.BorderColor[1]=sm.BorderColor[2]=sm.BorderColor[3]=1;
    sm.ComparisonFunc=D3D11_COMPARISON_LESS_EQUAL;sm.MaxLOD=D3D11_FLOAT32_MAX;
    return ok && SUCCEEDED(device->CreateSamplerState(&sm,&labShadowSampler));
}
bool UploadLabGeometry(const std::shared_ptr<const LabGeometry>& mesh)
{
    if(!mesh || mesh->triangles.empty())return false;
    if(uploadedLabGeometry!=mesh) {
        SafeRelease(labWorldVB);uploadedLabGeometry.reset();
        D3D11_BUFFER_DESC bd{};bd.ByteWidth=static_cast<UINT>(mesh->triangles.size()*sizeof(glm::vec3));
        bd.Usage=D3D11_USAGE_IMMUTABLE;bd.BindFlags=D3D11_BIND_VERTEX_BUFFER;
        D3D11_SUBRESOURCE_DATA initial{mesh->triangles.data(),0,0};
        if(FAILED(device->CreateBuffer(&bd,&initial,&labWorldVB)))return 0;
        uploadedLabGeometry=mesh;
        for(auto& valid:labShadowValid)valid=false;
    }
    return labWorldVB!=nullptr;
}
unsigned DrawLabShadowMaps(const std::vector<LabLight>& lights,LabConstants& constants)
{
    for(auto& l:constants.lights)l.shadow.x=-1;
    if(!labSettings.shadows)return 0;
    std::shared_ptr<const LabGeometry> mesh;
    {std::lock_guard lock(labMutex);mesh=labGeometry;}
    if(!MakeLabShadows() || !UploadLabGeometry(mesh))return 0;
    ContextState state;state.Save();
    ID3D11Buffer *oldVB=nullptr,*oldCB=nullptr;UINT oldStride=0,oldOffset=0;
    context->IAGetVertexBuffers(0,1,&oldVB,&oldStride,&oldOffset);context->VSGetConstantBuffers(13,1,&oldCB);
    ID3D11ShaderResourceView* noResource=nullptr;context->PSSetShaderResources(2,1,&noResource);
    const UINT stride=sizeof(glm::vec3),offset=0;
    context->IASetVertexBuffers(0,1,&labWorldVB,&stride,&offset);context->IASetInputLayout(labShadowLayout);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(labShadowVS,nullptr,0);context->VSSetConstantBuffers(13,1,&labShadowBuffer);
    context->PSSetShader(nullptr,nullptr,0);context->GSSetShader(nullptr,nullptr,0);context->HSSetShader(nullptr,nullptr,0);context->DSSetShader(nullptr,nullptr,0);
    context->RSSetState(labShadowRaster);context->OMSetDepthStencilState(labShadowDepth,0);
    D3D11_VIEWPORT vp{0,0,static_cast<float>(LAB_SHADOW_SIZE),static_cast<float>(LAB_SHADOW_SIZE),0,1};context->RSSetViewports(1,&vp);
    unsigned slot=0;
    for(std::size_t i=0;i<std::min<std::size_t>(lights.size(),8)&&slot<4;++i) {
        const auto& light=lights[i];if(light.outerCos<=-0.999f || light.radius<=4)continue;
        const auto dir=glm::normalize(light.direction);
        const auto up=std::abs(dir.z)>0.95f?glm::vec3(0,1,0):glm::vec3(0,0,1);
        const auto matrix=glm::perspectiveRH_ZO(std::clamp(2.0f*std::acos(light.outerCos),0.05f,3.0f),1.0f,1.0f,light.radius)
            *glm::lookAtRH(light.position,light.position+dir,up);
        constants.lights[i].worldToShadow=matrix;
        constants.lights[i].shadow={static_cast<float>(slot),1.0f/LAB_SHADOW_SIZE,0.0002f,0};
        // Static casters and an unchanged light projection need no redraw. Moving lights
        // invalidate their slice; newly uploaded geometry invalidates all slices.
        if(labShadowValid[slot] && labShadowMatrices[slot]==matrix) {++slot;continue;}
        D3D11_MAPPED_SUBRESOURCE mapped{};if(FAILED(context->Map(labShadowBuffer,0,D3D11_MAP_WRITE_DISCARD,0,&mapped)))continue;
        std::memcpy(mapped.pData,&matrix,64);context->Unmap(labShadowBuffer,0);
        context->ClearDepthStencilView(labShadowDSV[slot],D3D11_CLEAR_DEPTH,1,0);
        context->OMSetRenderTargets(0,nullptr,labShadowDSV[slot]);
        context->Draw(static_cast<UINT>(mesh->triangles.size()),0);
        labShadowMatrices[slot]=matrix;labShadowValid[slot]=true;
        constants.lights[i].worldToShadow=matrix;
        constants.lights[i].shadow={static_cast<float>(slot),1.0f/LAB_SHADOW_SIZE,0.0002f,0};
        ++slot;
    }
    context->OMSetRenderTargets(0,nullptr,nullptr);
    context->IASetVertexBuffers(0,1,&oldVB,&oldStride,&oldOffset);context->VSSetConstantBuffers(13,1,&oldCB);
    SafeRelease(oldVB);SafeRelease(oldCB);state.Restore();return slot;
}
bool MakeLabReceivers(UINT width,UINT height)
{
    if(!labReceiverVS || !labReceiverPS || !labReceiverBuffer) {
        auto compile=[&](const char* entry,const char* target,ID3DBlob** code) {
            ID3DBlob* errors=nullptr;
            const auto hr=RtCompile(labShaderSource.data(),labShaderSource.size(),"LabReceivers",nullptr,nullptr,entry,target,D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,code,&errors);
            if(FAILED(hr))LOG_ERROR("Material receiver shader: {}",errors?static_cast<const char*>(errors->GetBufferPointer()):"compile failed");
            SafeRelease(errors);return SUCCEEDED(hr);
        };
        SafeRelease(labReceiverVS);SafeRelease(labReceiverPS);SafeRelease(labReceiverBuffer);
        ID3DBlob *vs=nullptr,*ps=nullptr;
        bool ok=compile("receiverVS","vs_4_0",&vs)&&compile("receiverPS","ps_4_1",&ps);
        if(ok)ok=SUCCEEDED(device->CreateVertexShader(vs->GetBufferPointer(),vs->GetBufferSize(),nullptr,&labReceiverVS))
            && SUCCEEDED(device->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),nullptr,&labReceiverPS));
        SafeRelease(vs);SafeRelease(ps);
        D3D11_BUFFER_DESC bd{};bd.ByteWidth=16;bd.Usage=D3D11_USAGE_DYNAMIC;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;bd.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
        if(!ok || FAILED(device->CreateBuffer(&bd,nullptr,&labReceiverBuffer)))return false;
    }
    if(labReceiverWidth!=width || labReceiverHeight!=height || !labReceiverSRV) {
        SafeRelease(labReceiverTexture);SafeRelease(labReceiverRTV);SafeRelease(labReceiverSRV);
        labReceiverWidth=labReceiverHeight=0;
        D3D11_TEXTURE2D_DESC td{};td.Width=width;td.Height=height;td.MipLevels=td.ArraySize=1;
        td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.SampleDesc.Count=1;td.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
        if(FAILED(device->CreateTexture2D(&td,nullptr,&labReceiverTexture)) || FAILED(device->CreateRenderTargetView(labReceiverTexture,nullptr,&labReceiverRTV))
            || FAILED(device->CreateShaderResourceView(labReceiverTexture,nullptr,&labReceiverSRV)))return false;
        labReceiverWidth=width;labReceiverHeight=height;
    }
    return true;
}
unsigned DrawLabReceivers(ID3D11ShaderResourceView* depth,bool multisampled)
{
    if(!MakeLabReceivers(blurFrameDesc.Width,blurFrameDesc.Height))return 0;
    // Clear every frame, including when the allowlist is empty or geometry is unavailable.
    const float clear[4]{};context->ClearRenderTargetView(labReceiverRTV,clear);
    if(labReflectiveMaterials.empty() || (labSettings.reflectionStrength<=0 && !labSettings.materialDiagnostic))return 0;
    std::shared_ptr<const LabGeometry> mesh;{std::lock_guard lock(labMutex);mesh=labGeometry;}
    if(!MakeLabShadows() || !UploadLabGeometry(mesh))return 0;
    ContextState state;state.Save();
    ID3D11Buffer *oldVB=nullptr,*oldVS0=nullptr,*oldPS12=nullptr;UINT oldStride=0,oldOffset=0;
    context->IAGetVertexBuffers(0,1,&oldVB,&oldStride,&oldOffset);
    context->VSGetConstantBuffers(0,1,&oldVS0);context->PSGetConstantBuffers(12,1,&oldPS12);
    ID3D11ShaderResourceView* none=nullptr;context->PSSetShaderResources(4,1,&none);
    context->OMSetRenderTargets(1,&labReceiverRTV,nullptr);
    SetOpaqueBlending(nullptr,nullptr);context->OMSetBlendState(opaqueBlendState,nullptr,0xffffffff);context->OMSetDepthStencilState(blurDepthState,0);
    context->RSSetState(blurRasterizer);
    D3D11_VIEWPORT vp{0,0,static_cast<float>(blurFrameDesc.Width),static_cast<float>(blurFrameDesc.Height),0,1};context->RSSetViewports(1,&vp);
    const UINT stride=12,offset=0;context->IASetVertexBuffers(0,1,&labWorldVB,&stride,&offset);context->IASetInputLayout(labShadowLayout);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(labReceiverVS,nullptr,0);context->PSSetShader(labReceiverPS,nullptr,0);
    context->GSSetShader(nullptr,nullptr,0);context->HSSetShader(nullptr,nullptr,0);context->DSSetShader(nullptr,nullptr,0);
    context->VSSetConstantBuffers(0,1,&labBuffer);context->PSSetConstantBuffers(0,1,&labBuffer);context->PSSetConstantBuffers(12,1,&labReceiverBuffer);
    context->PSSetSamplers(0,1,&pointSampler);
    ID3D11ShaderResourceView* views[3]={multisampled?nullptr:depth,nullptr,multisampled?depth:nullptr};context->PSSetShaderResources(1,3,views);
    unsigned triangles=0;
    for(const auto& range:mesh->materialRanges) {
        const auto it=labReflectiveMaterials.find(range.material);
        if(it==labReflectiveMaterials.end() || it->second.x<=0)continue;
        D3D11_MAPPED_SUBRESOURCE mapped{};if(FAILED(context->Map(labReceiverBuffer,0,D3D11_MAP_WRITE_DISCARD,0,&mapped)))continue;
        const glm::vec4 properties(it->second,0);std::memcpy(mapped.pData,&properties,16);context->Unmap(labReceiverBuffer,0);
        context->Draw(range.count,range.first);triangles+=range.count/3;
    }
    context->OMSetRenderTargets(0,nullptr,nullptr);
    context->IASetVertexBuffers(0,1,&oldVB,&oldStride,&oldOffset);context->VSSetConstantBuffers(0,1,&oldVS0);context->PSSetConstantBuffers(12,1,&oldPS12);
    SafeRelease(oldVB);SafeRelease(oldVS0);SafeRelease(oldPS12);state.Restore();return triangles;
}
// GPU time of the whole lab pass (ring of timestamp queries, read back 3 frames late), logged as an average every 120 frames.
struct LabGpuTimer {
    ID3D11Query* disjoint[4]{}; ID3D11Query* begin[4]{}; ID3D11Query* end[4]{};
    unsigned frame=0; double sum=0, averageMs=0; unsigned count=0; const char* name="Lab GPU pass";
    void Start() {
        if(!device) return;
        const unsigned s=frame%4;
        if(!disjoint[s]) {
            D3D11_QUERY_DESC d{D3D11_QUERY_TIMESTAMP_DISJOINT,0}; device->CreateQuery(&d,&disjoint[s]);
            d.Query=D3D11_QUERY_TIMESTAMP; device->CreateQuery(&d,&begin[s]); device->CreateQuery(&d,&end[s]);
        }
        if(!disjoint[s]||!begin[s]||!end[s]) return;
        context->Begin(disjoint[s]); context->End(begin[s]);
    }
    void Stop() {
        const unsigned s=frame%4;
        if(!disjoint[s]||!begin[s]||!end[s]) { ++frame; return; }
        context->End(end[s]); context->End(disjoint[s]);
        const unsigned r=(frame+1)%4; // oldest slot
        if(frame>=3 && disjoint[r]) {
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{}; UINT64 t0=0,t1=0;
            if(context->GetData(disjoint[r],&dj,sizeof(dj),D3D11_ASYNC_GETDATA_DONOTFLUSH)==S_OK && !dj.Disjoint &&
               context->GetData(begin[r],&t0,8,D3D11_ASYNC_GETDATA_DONOTFLUSH)==S_OK && context->GetData(end[r],&t1,8,D3D11_ASYNC_GETDATA_DONOTFLUSH)==S_OK && dj.Frequency) {
                const double ms=double(t1-t0)*1000.0/double(dj.Frequency);
                averageMs=averageMs>0 ? 0.9*averageMs+0.1*ms : ms;
                sum+=ms; ++count;
                if(count>=120) { LOG_INFO("{}: {:.2f} ms average over {} frames",name,sum/count,count); sum=0; count=0; }
            }
        }
        ++frame;
    }
};
static LabGpuTimer labGpuTimer=[]{LabGpuTimer t;t.name="  final composite";return t;}();
static LabGpuTimer labGbufferTimer=[]{LabGpuTimer t;t.name="  G-buffer pass";return t;}();
static LabGpuTimer labDenoiseTimer=[]{LabGpuTimer t;t.name="  light+denoise";return t;}();

static LabGpuTimer labReflectionTimer=[]{LabGpuTimer t;t.name="  reflections";return t;}();

bool rtFrameShown = false;
int rtCompareFrame = -1;
bool rtCompareActive = false;
// The Debug view entries that show the ray-traced lit picture: 7 the static map's light, 8 the denoised one, 10 the game's own materials
// under the traced light. The editor's lights are the ray tracer's in each of them (traceCustom in DrawLightingLab).
inline bool RtLitView(int view) { return view == 7 || view == 8 || view == 10; }
// What the last drawn frame did with the editor's lights, for the Ray Tracing panel's line about them (RtScene.inl)
int rtLabLightCount = 0;
bool rtLabLightsTraced = false;
// Where the traced picture's own sky (an HDRI's, the time of day's) puts its sun, for the editor's lens flare (D3D11::GetRtSkySun,
// read by T6's Camera.cpp): UploadRtParams writes it on the render thread; 'at' is when (GetTickCount64, 0: the map's sky is the one seen)
struct RtSkySunState { std::atomic<std::uint64_t> at{0}; std::atomic<bool> visible{false}; std::atomic<float> x{0.0f}, y{0.0f}, z{1.0f}; };
RtSkySunState rtSkySunState;
#include "RtScene.inl"
#include "FxLights.inl"
#include "RtSmoke.inl"
#include "RtOutlineRepair.inl"
#include "RtWaterProbe.inl"
#include "RtCapture.inl"
// The game's own heads-up display, sun flare, sun glare and bloom off (the lighting lab's picture is its own); what was
// set before comes back when the switch is turned off. A dvar this game does not have is skipped. Every frame, since the
// game writes some of them itself. The game's own sun flare (and the map's lens flare effects) stay when
// rtSettings.gameFlares says so; the editor's Lens Flare and Lens Dirt (Camera tab) are never touched by this.
bool rtGameFlaresHidden = false;   // read by T6 (D3D11::RtHidesGameFlares): the map's lens flares are hidden while it is
void RtCleanPicture(bool active)
{
    static std::map<std::string, int> saved;
    const bool clean = active && rtSettings.cleanPicture;
    // the lens flares stay hidden as long as ray tracing is on, compare held or not: put back for a moment, they spawn again
    // and keep drawing after they are hidden once more (the map's sun and moon flares came back)
    rtGameFlaresHidden = rtAddonOn.load(std::memory_order_relaxed) && labSettings.enabled && rtSettings.enabled && rtSettings.cleanPicture && !rtSettings.gameFlares;
    if (!clean && saved.empty()) return;
    // r_bloomTweaks = 1 hands bloom to the developer's tweak values, which are empty in this game: no bloom
    struct Wanted { const char* name; int value; bool sunFlare; };
    static const Wanted wanted[] = {{"cg_draw2D", 0, false}, {"cg_drawCrosshair", 0, false}, {"cg_drawCrosshairNames", 0, false}, {"r_sunflare_max_alpha", 0, true},
        {"r_sunflare_max_size", 0, true}, {"r_sunsprite_size", 0, true}, {"r_sunglare_max_lighten", 0, false}, {"r_sunblind_max_darken", 0, false}, {"r_bloomTweaks", 1, false}};
    for (const auto& [name, value, sunFlare] : wanted) {
        auto dvar = Mod::GetGameInterface()->GetDvar(name);
        if (!dvar || !dvar->value) continue;
        if (clean && !(sunFlare && rtSettings.gameFlares)) {
            if (dvar->value->int32 == value) continue;   // zero reads the same as a switch, a number or a fraction
            if (saved.try_emplace(name, dvar->value->int32).second) LOG_INFO("Clean picture: {} set to {}", name, value);
            dvar->value->int32 = value;
        } else if (const auto was = saved.find(name); was != saved.end()) {
            dvar->value->int32 = was->second;   // (the game's sun flare, kept: what it had comes back)
            saved.erase(was);
        }
    }
    if (!clean) saved.clear();
}

ID3D11ShaderResourceView* DrawRtViewmodel(UINT width, UINT height, bool multisampled, ID3D11PixelShader* composite)
{
    if (!rtViewmodel.captured || width != rtViewmodel.desc.Width || height != rtViewmodel.desc.Height ||
        multisampled != (rtViewmodel.desc.SampleDesc.Count > 1)) return nullptr;
    if (!rtViewmodelPS && !rtViewmodelCompileFailed) {
        rtViewmodelCompileFailed = !CompileRtPixel(labShaderSource.data(), labShaderSource.size(),
            "RtViewmodel", "psViewmodel", &rtViewmodelPS);
    }
    if (!rtViewmodelPS) return nullptr;
    if (!rtViewmodelCB) {
        D3D11_BUFFER_DESC cb{};
        cb.ByteWidth = sizeof(RtViewmodelConstants);
        cb.Usage = D3D11_USAGE_DEFAULT;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        if (FAILED(device->CreateBuffer(&cb, nullptr, rtViewmodelCB.GetAddressOf()))) return nullptr;
    }
    if (!rtViewmodelLit || rtViewmodelWidth != width || rtViewmodelHeight != height) {
        rtViewmodelLit.Reset();
        rtViewmodelLitTarget.Reset();
        D3D11_TEXTURE2D_DESC td{};
        td.Width = width;
        td.Height = height;
        td.MipLevels = td.ArraySize = td.SampleDesc.Count = 1;
        td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        if (FAILED(device->CreateTexture2D(&td, nullptr, texture.GetAddressOf())) ||
            FAILED(device->CreateRenderTargetView(texture.Get(), nullptr, rtViewmodelLitTarget.GetAddressOf())) ||
            FAILED(device->CreateShaderResourceView(texture.Get(), nullptr, rtViewmodelLit.GetAddressOf()))) return nullptr;
        rtViewmodelWidth = width;
        rtViewmodelHeight = height;
    }
    Microsoft::WRL::ComPtr<ID3D11Buffer> oldCB;
    context->PSGetConstantBuffers(8, 1, oldCB.GetAddressOf());
    context->UpdateSubresource(rtViewmodelCB.Get(), 0, nullptr, &rtViewmodel.camera, 0, 0);
    context->PSSetConstantBuffers(8, 1, rtViewmodelCB.GetAddressOf());
    ID3D11ShaderResourceView* depth = rtViewmodel.view.Get(), *empty = nullptr;
    const UINT slot = multisampled ? 38 : 37;
    context->PSSetShaderResources(slot, 1, &depth);
    context->OMSetRenderTargets(1, rtViewmodelLitTarget.GetAddressOf(), nullptr);
    context->PSSetShader(rtViewmodelPS.Get(), nullptr, 0);
    context->Draw(3, 0);
    context->PSSetShaderResources(slot, 1, &empty);
    context->PSSetConstantBuffers(8, 1, oldCB.GetAddressOf());
    context->OMSetRenderTargets(1, &backBufferView, nullptr);
    context->PSSetShader(composite, nullptr, 0);
    return rtViewmodelLit.Get();
}

// The ray tracing off, its memory given back, and the reason shown where its switch is. For a map or a game that cannot hold
// it: left on, every frame would try again and fail again (140 ms each, 7 times a second, on the nightclub).
void RtSwitchOff(const std::string& reason)
{
    LOG_ERROR("Ray tracing switched off: {} ({})", reason, Faults::DescribeMemory(Faults::ReadMemory()));
    labSettings.enabled = false; rtSettings.enabled = false;
    rtOffReason = reason;
    rtFrameShown = false; rtHaveHistory = false; rtRfHave = false;
    fxWanted = false; fxHide = false; fxOnlyLayer = false;
    try { RtHelperCloseOld(); ReleaseRtScene(); } catch (...) {}
    ToastMemory("T6Iris switched ray tracing off: " + reason);
}

// The addon switched on or off since the frame before, taken up here on the render thread. Off: the helper closed, the map's ray tracing
// data and the textures given back, and what the ray tracing set in the game (the clean picture's dvars, the native lights and film
// grade) put back. On: the helper's folder is the addon's.
void RtApplyAddon()
{
    if (!rtAddonChanged.exchange(false)) return;
    std::optional<std::filesystem::path> wanted;
    { std::lock_guard lock(rtAddonMutex); wanted = rtAddonWanted; }
    if (wanted) {
        rtHelperFolder = wanted->string();
        if (!rtAddonOn.exchange(true)) LOG_INFO("Ray tracing addon: switched on ({})", rtHelperFolder);
        return;
    }
    rtHelperFolder.clear();
    if (!rtAddonOn.exchange(false)) return;
    // (the Addons tab replaces the addon's files once RayTracingAddonActive says it has let go: that is when the helper is closed too)
    rtAddonClosing.store(true);
    struct Closed { ~Closed() { rtAddonClosing.store(false); } } closed;
    LOG_INFO("Ray tracing addon: switched off");
    rtFrameShown = false; rtHaveHistory = false; rtRfHave = false;
    fxWanted = false; fxHide = false; fxOnlyLayer = false;
    rtViewmodelWanted = false;
    rtSurfacePicking = false; rtWorldPicking = false; rtActorPicking = false; CancelRtLedPicking();   // (a picker the view was waiting on)
    try { RtHelperCloseOld(); ReleaseLightingLab(); } catch (...) {}
    RtCleanPicture(false);   // (rtAddonOn is false now: the dvars it changed come back, the lens flares are no longer hidden)
}

// The Filmtweaks' shader: the frame graded in its display values by the three ranges' matrices, each weighted by the pixel's luma
// (shadows below the first edge, highlights above the second, the midtones between, the edges soft). Brightness, contrast, saturation
// and tints that hold for all three ranges come out the same wherever the ranges meet.
constexpr char LAB_FILMTWEAKS_SHADER[] = R"(
Texture2D frame : register(t0);
cbuffer Grade : register(b0)
{
    float4 matrices[9];  // shadows', midtones', highlights': each the red, green and blue rows as (weights, offset)
    float4 edges;        // x: where the shadows end, y: where the highlights start, z and w: how far each edge softens to either side
};
struct VS_OUTPUT { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };
VS_OUTPUT vs(uint id : SV_VertexID)
{
    VS_OUTPUT output;
    output.uv = float2((id << 1) & 2, id & 2);
    output.pos = float4(output.uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
    return output;
}
float3 gradeBy(int first, float3 colour)
{
    return float3(dot(matrices[first].xyz, colour) + matrices[first].w,
                  dot(matrices[first + 1].xyz, colour) + matrices[first + 1].w,
                  dot(matrices[first + 2].xyz, colour) + matrices[first + 2].w);
}
float4 ps(VS_OUTPUT input) : SV_Target
{
    float4 source = frame.Load(int3(int2(input.pos.xy), 0));
    float3 colour = saturate(source.rgb);
    float luma = dot(colour, float3(0.2126f, 0.7152f, 0.0722f));
    float shadows = 1.0f - smoothstep(edges.x - edges.z, edges.x + edges.z, luma);
    float highlights = smoothstep(edges.y - edges.w, edges.y + edges.w, luma);
    float midtones = max(1.0f - shadows - highlights, 0.0f);
    float total = shadows + midtones + highlights;
    float3 graded = (gradeBy(0, colour) * shadows + gradeBy(3, colour) * midtones + gradeBy(6, colour) * highlights) / total;
    return float4(saturate(graded), source.a);
}
)";

bool MakeLabFilmtweaks()
{
    if (std::exchange(labGradeTried, true))
        return labGradePS != nullptr;
    const auto compile = [](const char* entry, const char* target, ID3DBlob*& code) {
        ID3DBlob* errors = nullptr;
        const auto result = GuardedCompile(LAB_FILMTWEAKS_SHADER, sizeof(LAB_FILMTWEAKS_SHADER) - 1, "LabFilmtweaks", nullptr, nullptr,
                                            entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
        if (FAILED(result))
            LOG_ERROR("Couldn't compile the Filmtweaks' pass for the ray tracing's picture: {} ({})", entry,
                      errors ? static_cast<const char*>(errors->GetBufferPointer()) : "no message");
        SafeRelease(errors);
        return SUCCEEDED(result);
    };
    ID3DBlob* vertexCode = nullptr;
    ID3DBlob* pixelCode = nullptr;
    bool made = compile("vs", "vs_4_0", vertexCode) && compile("ps", "ps_4_0", pixelCode);
    made = made && SUCCEEDED(device->CreateVertexShader(vertexCode->GetBufferPointer(), vertexCode->GetBufferSize(), nullptr, &labGradeVS));
    made = made && SUCCEEDED(device->CreatePixelShader(pixelCode->GetBufferPointer(), pixelCode->GetBufferSize(), nullptr, &labGradePS));
    SafeRelease(vertexCode);
    SafeRelease(pixelCode);

    D3D11_BUFFER_DESC constantsDesc{};
    constantsDesc.ByteWidth = sizeof(labFilmtweaksRows);
    constantsDesc.Usage = D3D11_USAGE_DYNAMIC;
    constantsDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    constantsDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    made = made && SUCCEEDED(device->CreateBuffer(&constantsDesc, nullptr, &labGradeConstants));

    D3D11_RASTERIZER_DESC rasterizerDesc{};
    rasterizerDesc.FillMode = D3D11_FILL_SOLID;
    rasterizerDesc.CullMode = D3D11_CULL_NONE;
    rasterizerDesc.DepthClipEnable = TRUE;
    made = made && SUCCEEDED(device->CreateRasterizerState(&rasterizerDesc, &labGradeRasterizer));
    D3D11_DEPTH_STENCIL_DESC depthDesc{};   // (no depth, no stencil)
    made = made && SUCCEEDED(device->CreateDepthStencilState(&depthDesc, &labGradeDepth));
    if (!made)
    {
        LOG_ERROR("Couldn't make the Filmtweaks' pass for the ray tracing's picture; they don't apply to it");
        ReleaseLabFilmtweaks();
        labGradeTried = true;
    }
    return made;
}

// After the traced picture is in the back buffer: the Filmtweaks over it, when the game's grade has been put aside for it (they would
// be applied twice otherwise) and the game thread has handed matrices over in the last second.
void DrawLabFilmtweaks(IDXGISwapChain* swapChain)
{
    if (!labOwnsFilmGrade.load(std::memory_order_relaxed))
        return;
    float rows[40];
    {
        std::lock_guard lock(labFilmtweaksMutex);
        if (!labFilmtweaksOn || GetTickCount64() - labFilmtweaksAt > 1000)
            return;
        std::memcpy(rows, labFilmtweaksRows, sizeof(rows));
    }
    // (matrices that change nothing are no pass: row r of each is the identity's when its weight r is 1 and the rest 0)
    bool changes = false;
    for (int row = 0; row < 9 && !changes; ++row)
        for (int i = 0; i < 4; ++i)
            if (std::fabs(rows[row * 4 + i] - (i == row % 3 ? 1.0f : 0.0f)) > 0.0005f)
            {
                changes = true;
                break;
            }
    if (!changes)
        return;
    if ((!backBufferView && !CreateBackBufferView(swapChain)) || !MakeLabFilmtweaks())
        return;
    ID3D11Texture2D* backBuffer = nullptr;
    if (FAILED(swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer))))
        return;
    const bool copied = CopyFrameForBlur(backBuffer);
    backBuffer->Release();
    if (!copied)
        return;
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(context->Map(labGradeConstants, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
        return;
    std::memcpy(mapped.pData, rows, sizeof(rows));
    context->Unmap(labGradeConstants, 0);

    static bool logged = false;
    if (!std::exchange(logged, true))
        LOG_INFO("Filmtweaks: applied to the ray tracing's picture by a pass of their own (the game's grade is put aside for it)");
    ContextState state;
    state.Save();
    const D3D11_VIEWPORT viewport{0.0f, 0.0f, static_cast<float>(blurFrameDesc.Width), static_cast<float>(blurFrameDesc.Height), 0.0f, 1.0f};
    context->RSSetViewports(1, &viewport);
    context->RSSetState(labGradeRasterizer);
    context->OMSetDepthStencilState(labGradeDepth, 0);
    SetOpaqueBlending(nullptr, nullptr);
    context->OMSetRenderTargets(1, &backBufferView, nullptr);
    context->IASetInputLayout(nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(labGradeVS, nullptr, 0);
    context->GSSetShader(nullptr, nullptr, 0);
    context->HSSetShader(nullptr, nullptr, 0);
    context->DSSetShader(nullptr, nullptr, 0);
    context->PSSetShader(labGradePS, nullptr, 0);
    context->PSSetConstantBuffers(0, 1, &labGradeConstants);
    context->PSSetShaderResources(0, 1, &blurFrameView);
    context->Draw(3, 0);
    ID3D11ShaderResourceView* none = nullptr;
    context->PSSetShaderResources(0, 1, &none);
    state.Restore();
}

void DrawLightingLab(IDXGISwapChain* swapChain)
{
    // Publish only after a usable cinematic composite. Failed, diagnostic,
    // and disabled frames hand native grading back on the next game frame.
    struct FilmGradeFrame {
        bool ownsGrade = false;
        ~FilmGradeFrame() {
            if (labOwnsFilmGrade.exchange(ownsGrade) != ownsGrade)
                LOG_INFO("Native film grade: {}", ownsGrade ? "bypassed for cinematic relighting" : "restored");
        }
    } filmGrade;
    struct CustomLightsFrame {
        bool traced = false;
        bool suppressNative = false;
        ~CustomLightsFrame() {
            labOwnsCustomLights.store(traced, std::memory_order_relaxed);
            if (labSuppressesNativeLights.exchange(suppressNative, std::memory_order_relaxed) != suppressNative)
                LOG_INFO("Native BO2 effect lighting: {}", suppressNative ? "bypassed for cinematic relighting" : "restored");
        }
    } customLights;
    struct LedAudioFrame {
        bool updated = false;
        ~LedAudioFrame() { if (!updated) UpdateRtLedAudio({}, {}, false); }
    } ledAudio;
    struct EndViewmodelFrame {
        ~EndViewmodelFrame() { rtViewmodel.captured=false; }
    } endViewmodelFrame;
    rtViewmodelWanted=false;
    rtFrameShown=false;
    RtApplyAddon();
    if (!rtAddonOn.load(std::memory_order_relaxed)) return;   // (no addon, none of this: the guards above hand the game's own back)
    FinishRtLedImport();
    static bool lookLoaded = false; if (!std::exchange(lookLoaded, true)) LoadRtLookSettings();
    if (!labSettings.enabled || rtSettings.debugView != 11 || Mod::GetGameInterface()->GetGameState() != Types::GameState::InDemo)
        rtMotionDebug.valid = false;
    const bool inDemo = Mod::GetGameInterface()->GetGameState()==Types::GameState::InDemo;
    const bool compare = inDemo && ImGui::GetCurrentContext() && rtCompareFrame == ImGui::GetFrameCount() &&
        (GetAsyncKeyState(VK_LBUTTON) & 0x8000) && GetForegroundWindow() == gameWindow.load();
    if (std::exchange(rtCompareActive, compare) != compare) {
        rtHaveHistory = false;
        rtRfHave = false;
    }
    if (std::exchange(rtWeaponReportWanted, false)) RtActors::WeaponReport();
    if (labSettings.enabled && rtSettings.enabled) {   // what could not be made in memory is not tried again every frame: off, with the reason
        if (rtGbFailed) RtSwitchOff(rtGbStatus);
        else if (rtBuildFailedFor) RtSwitchOff(rtStatus);
    }
    RtCleanPicture(inDemo && labSettings.enabled && rtSettings.enabled && !compare);
    if (!labSettings.enabled || !inDemo || compare) { fxWanted=false; fxHide=false; fxOnlyLayer=false; return; }
    auto camera = Components::Tracking::GetView();
    if (!camera) { labStatus="No camera snapshot"; return; }
    // The game draws one frame behind the one its frontend is filling: the snapshot above is the NEWER camera, but the depth
    // buffer (and the frame we composite onto) belong to the drawn one. Use the drawn view so the G-buffer, BVH rays and
    // reprojection all share the camera of the depth they are compared with; otherwise everything slides when looking around.
    const auto drawn = Mod::GetGameInterface()->GetDrawnView();
    if (drawn && drawn->fov>1.0f && drawn->fov<179.0f) {
        Components::Tracking::View v=*camera;
        const glm::vec3 fwd=glm::normalize(drawn->forward), up0=glm::normalize(drawn->up);
        const glm::vec3 left=glm::normalize(glm::cross(up0,fwd)), up=glm::cross(fwd,left);
        v.position=drawn->position; v.axis=glm::mat3(fwd,left,up);
        v.tanHalfFovX=std::tan(glm::radians(drawn->fov)*0.5f);
        v.tanHalfFovY=drawn->tanHalfFovY>0.0f?drawn->tanHalfFovY:v.tanHalfFovX*camera->tanHalfFovY/std::max(camera->tanHalfFovX,1e-4f);
        camera=v;
    }
    {   // F9: the view as it is now (camera, field of view, film time) to iris\bug-views, in the request format ("camera",
        // "seek_ms", "pause"), so a view where something looks wrong can be gone back to exactly
        static bool held = false;
        const bool down = (GetAsyncKeyState(VK_F9) & 0x8000) != 0;
        if (down && !held) {
            try {
                const auto folder = PathUtils::GetModPath() / "bug-views";
                std::filesystem::create_directories(folder);
                const auto tick = Components::Playback::GetTimelineTick();
                const auto fov = glm::degrees(2.0f * std::atan(camera->tanHalfFovX));
                const auto& p = camera->position; const auto f = camera->axis[0];
                const auto text = std::format("{{\"camera\":{{\"position\":[{},{},{}],\"direction\":[{},{},{}],\"fov\":{}}},\"pause\":true,\"seek_ms\":{},\"map\":\"{}\"}}",
                                              p.x, p.y, p.z, f.x, f.y, f.z, fov, tick, rtLastWorldName);
                const auto file = folder / std::format("view-{}.json", static_cast<long long>(std::time(nullptr)));
                std::ofstream(file) << text;
                LOG_INFO("Bug view saved: {}", file.string());
            } catch (...) {}
        }
        held = down;
    }
    rtPanSwapChain=swapChain; rtPan.drawnPosition=camera->position; rtPan.drawnForward=camera->axis[0];
    auto [depthPointer,zNear]=Components::LensFlare::GetDepthBuffer();
    ID3D11ShaderResourceView* depth=depthPointer?*depthPointer:nullptr;
    bool multisampled=false;
    if(depth) {
        D3D11_SHADER_RESOURCE_VIEW_DESC desc{};depth->GetDesc(&desc);
        ID3D11Device* owner=nullptr;depth->GetDevice(&owner);const bool same=owner==device;SafeRelease(owner);
        multisampled=desc.ViewDimension==D3D11_SRV_DIMENSION_TEXTURE2DMS;
        if(!same || (!multisampled && desc.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D))depth=nullptr;
    }
    if (!depth) { labStatus="No usable scene depth; pass skipped"; return; }
    {   // which kind of depth the game has now, once and again whenever it changes (the game's anti-aliasing setting decides it)
        static int loggedKind = -1;
        if (std::exchange(loggedKind, multisampled ? 1 : 0) != (multisampled ? 1 : 0))
            LOG_INFO("Ray tracing: the game's depth is {}", multisampled ? "multisampled" : "a plain texture, one sample a pixel");
    }
    if ((!backBufferView && !CreateBackBufferView(swapChain)) || !MakeScreenBlur()) return;
    if (!MakeLightingLab()) {
        // The first compile of the lighting shader takes minutes, and the 32-bit game loses address space while it runs (130 MB on the
        // nightclub, and the compile gives none of it back). The map's ray tracing data needs the most memory at once, so it is built
        // meanwhile: waiting for the compile left it "bad allocation" on a map that the cached shader built without trouble.
        if (!labTried && rtSettings.enabled) UpdateRtScene();
        return;
    }
    ID3D11Texture2D* back=nullptr;
    if (FAILED(swapChain->GetBuffer(0,__uuidof(ID3D11Texture2D),reinterpret_cast<void**>(&back)))) return;
    bool copied=CopyFrameForBlur(back); back->Release(); if (!copied) return;
    std::vector<LabLight> lights;
    { std::lock_guard lock(labMutex); lights=labLights; }
    if(!labTestLights.empty())lights=labTestLights;
    static bool previously=false;
    if (!labSettings.fixtures) previously=false;
    if (labSettings.fixtures) {
        // Deliberate test lights fixed in world space when the checkbox is enabled.
        static std::array<LabLight,2> fixtures;
        if (!previously) {
            for (int i=0;i<2;++i) {
                auto& l=fixtures[i];
                l.position=camera->position+camera->axis[0]*300.0f+camera->axis[1]*(i?220.0f:-220.0f)+camera->axis[2]*100.0f;
                l.direction=glm::normalize(camera->position+camera->axis[0]*800.0f-l.position);
                l.radius=1400; l.outerCos=std::cos(glm::radians(28.0f));
                l.innerCos=std::cos(glm::radians(18.0f));
                l.color=i?glm::vec3(0.08f,0.6f,2.0f):glm::vec3(2.0f,0.18f,0.04f);
            }
        }
        previously=true;
        lights.insert(lights.begin(),fixtures.begin(),fixtures.end());
    }
    LabConstants c{};
    c.eye=glm::vec4(camera->position,static_cast<float>(blurFrameDesc.Width));
    c.forward=glm::vec4(camera->axis[0],camera->tanHalfFovX);
    c.left=glm::vec4(camera->axis[1],camera->tanHalfFovY); c.up=glm::vec4(camera->axis[2],static_cast<float>(blurFrameDesc.Height));
    c.fog={labSettings.density,labSettings.gain,labSettings.distance,static_cast<float>(labSettings.steps)};
    const auto count=std::min<std::size_t>(lights.size(),8);
    rtExtraLights.assign(lights.begin()+count,lights.end());
    // The game draws the world into the reversed depth range 0 .. 63/64 (the rest is kept for the weapon in the hand), so a
    // world pixel holds near x 63/64 / distance. Without the factor every distance reads 1.6 % too long.
    float depthOffset = 0.0f;
    if (labSettings.depthSource == 2) {
        constexpr float worldDepthRange = 63.0f / 64.0f;
        if (drawn && drawn->depthOffset > 0.0f) {
            zNear = drawn->depthOffset;
            depthOffset = drawn->depthScale * worldDepthRange;
        }
        zNear *= worldDepthRange;
    }
    c.options={static_cast<float>(count),static_cast<float>(labSettings.depthSource+(multisampled?3:0)),zNear,labSettings.depthProbe?4.0f:(labSettings.materialDiagnostic?3.0f:(labSettings.shadowDiagnostic?2.0f:(labSettings.diagnostic?1.0f:0.0f)))};
    static unsigned labFrameParity=0; ++labFrameParity;
    c.look={labSettings.ambient,labSettings.surface,labSettings.anisotropy,static_cast<float>(labFrameParity&0xFFFF)};   // frame counter; shaders use look.w&3 as the 8x8-block phase and look.w/4 as a per-trace seed
    c.medium={labSettings.noise,labSettings.noiseScale,labSettings.heightFalloff,labSettings.fogHeight};
    c.reflection={labSettings.reflectionStrength,depthOffset,labSettings.reflectionDistance,labSettings.floorHeight};
    for (std::size_t i=0;i<count;++i) {
        c.lights[i].positionRadius=glm::vec4(lights[i].position,lights[i].radius);
        const auto direction = lights[i].direction;
        c.lights[i].directionOuter=glm::vec4(glm::dot(direction,direction)>1e-8f ? glm::normalize(direction) : glm::vec3(1,0,0),lights[i].outerCos);
        c.lights[i].colorInner=glm::vec4(lights[i].color,lights[i].innerCos);
    }

    if (!rtSettings.environmentPath.empty() && !rtHdriView)
        if (!SetRtEnvironment(rtSettings.environmentPath)) rtSettings.environmentPath.clear();
    // (time of day and clouds were removed 2026-12-01: the owner changes map lighting with HDRIs only)
    RtEnvironmentUpdate();   // HDRI > Sky Replace image > learned game sky: sets rtEnvironmentView / mode / rotation / scale / tint for this frame
    const bool rtReady=UpdateRtScene() && UploadRtParams();
    // The editor's lights (Add > Light) belong to the ray tracer whenever the traced picture is what is on screen: the static map's
    // light, the denoised one, and the game's own materials under the traced light. Nothing else decides it. (It used to need the legacy
    // lab's diagnostic boxes off, the G-buffer test switch at zero and view 7 or 8 exactly: with the Debug view on its last entry,
    // which draws a lit picture too, the lights went back to the game's renderer, which the ray tracer paints over, and stayed there.)
    const bool traceCustom = rtReady && !rtSettings.pathTrace && RtLitView(rtSettings.debugView);
    for (auto& light : c.lights) light.shadow.x = -1;
    c.lights[0].shadow.w = traceCustom ? 1.0f : 0.0f;
    const auto shadowCount = !traceCustom && count > 0 ? DrawLabShadowMaps(lights,c) : 0;
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if(FAILED(context->Map(labBuffer,0,D3D11_MAP_WRITE_DISCARD,0,&mapped)))return;
    std::memcpy(mapped.pData,&c,sizeof(c)); context->Unmap(labBuffer,0);
    const auto receiverTriangles=DrawLabReceivers(depth,multisampled);
    if(rtReady) RtHelperAutoStart(blurFrameDesc.Width,blurFrameDesc.Height);
    if (rtEnvironmentHistoryReset) {   // a new panorama, rotation or exposure invalidates the accumulated light
        rtHaveHistory = false;
        rtEnvironmentHistoryReset = false;
    }
    // players and weapons first: the G-buffer draws the same pose the ray tracer gets
    if(rtReady && rtSettings.helper && rtSettings.debugView>=4) RtActorsPublish();
    if(rtActorPickRequest && !rtActorFrame.draws.empty()) { rtActorPicking=true; RtActorPickFromView(*rtActorPickRequest); rtActorPickRequest.reset(); }
    if(rtActorLookRequest.is_object()) {   // sets values on the picked material; {"off":true} ends the highlight, {"reset":true} undoes
        if(rtActorSelected>0 && static_cast<std::size_t>(rtActorSelected)<=rtActorSlots.size()) {
            const auto& name=rtActorSlots[rtActorSelected-1];
            if(rtActorLookRequest.value("reset",false)) { rtActorLooks.erase(name); rtActorPiecesChanged=true; }
            else if(rtActorLookRequest.contains("metallic")||rtActorLookRequest.contains("roughness")) { auto& l=rtActorLooks[name]; l.metallic=rtActorLookRequest.value("metallic",l.metallic); l.roughness=rtActorLookRequest.value("roughness",l.roughness); rtActorPiecesChanged=true; }
        }
        if(rtActorLookRequest.value("off",false)) rtActorPicking=false;
        rtActorLookRequest=nlohmann::json();
    }
    labGbufferTimer.Start();
    const bool rtGBufferReady=rtReady && rtSettings.debugView>=4 && DrawRtGBuffer(blurFrameDesc.Width,blurFrameDesc.Height);
    labGbufferTimer.Stop();
    if (rtSettings.debugView == 11) {
        fxWanted = false;
        fxHide = false;
        fxOnlyLayer = false;
        rtHaveHistory = false;
        rtRfHave = false;
        if (!rtGBufferReady || !DrawRtMotionDebug(blurFrameDesc.Width, blurFrameDesc.Height, c))
            rtMotionDebug.valid = false;
        return;
    }
    // The game's effects of this frame and the lights they make, ahead of the ray tracer so it traces those lights now.
    ID3D11ShaderResourceView* fx[3]{};
    ID3D11ShaderResourceView* fxLamps = nullptr;
    ID3D11ShaderResourceView* smokeDepthGuide = nullptr;
    {
        const bool tracedPicture = rtGBufferReady && (rtSettings.debugView == 7 || rtSettings.debugView == 8);
        fxHide = tracedPicture && rtSettings.hideParticles;
        fxFrameViews[0] = fxFrameViews[1] = fxFrameViews[2] = nullptr;
        fxOnlyLayer = tracedPicture && rtSettings.keepEffects && !rtSettings.pathTrace;
        fxWanted = tracedPicture && (rtSettings.keepEffects || rtSettings.flashLights || rtSettings.hideParticles);
        rtViewmodelWanted = tracedPicture && rtSettings.viewmodel && !rtViewmodelCompileFailed && Mod::GetGameInterface()->GetGame() == Types::Game::T6;
        if (fxWanted || rtViewmodelWanted) TakeEffectLayer(blurFrameDesc.Width, blurFrameDesc.Height, fx);
        if (fxOnlyLayer && (rtSettings.particleLight > 0 || rtSettings.fogEnabled || rtSettings.smokeOcclusion))
            smokeDepthGuide = DrawSmokeDepthGuide(fx, labBuffer);
        RtSmokePublish(rtSettings.helper ? smokeDepthGuide : nullptr, c);   // smoke that shades light: to the DXR helper
        rtFxLamps.clear();
        if (tracedPicture && rtSettings.flashLights)
            fxLamps = RunFxLights(fx[0], fx[1], fx[0] ? fxGlowView : nullptr, fx[2], labBuffer, c, rtSettings.flashThreshold, rtSettings.flashStrength, rtSettings.flashSoftness,
                rtSettings.fogEnabled ? rtSettings.fogDensity * rtSettings.fogBrightness : 0.0f);
    }
    if (!labCaptureAtPath.empty()) {
        const auto tick = static_cast<std::uint32_t>(Components::Playback::GetTimelineTick());
        if (tick >= labCaptureAtTick && tick < labCaptureAtTick + 600) {
            LOG_INFO("Capture at tick {}: {} effect lights from the game, {} from the picture", tick, rtFxGameLamps, rtFxPictureLamps);
            for (const auto& l : rtFxLamps) LOG_INFO("  effect light at ({:.0f},{:.0f},{:.0f}) area {:.0f} colour ({:.2f},{:.2f},{:.2f}) range {:.0f}", l.at.x, l.at.y, l.at.z, l.area, l.colour.r, l.colour.g, l.colour.b, l.range);
            labCapturePath = std::exchange(labCaptureAtPath, {});
        }
    }
    UpdateRtLedAudio(camera->position, camera->axis[1], rtGBufferReady && rtSettings.debugView >= 7);
    ledAudio.updated = true;
    if(rtGBufferReady)RtHelperExportMaterials();
    bool rtDenoised=false;
    if(rtGBufferReady && (rtSettings.debugView==8 || rtSettings.debugView==10)){
        struct DenoiseScope{DenoiseScope(){labDenoiseTimer.Start();}~DenoiseScope(){labDenoiseTimer.Stop();}} denoiseScope;
        ID3D11ShaderResourceView* lv[15]={nullptr,multisampled?nullptr:depth,nullptr,multisampled?depth:nullptr,nullptr,rtNodeSRV,rtTriSRV,rtGbAlbedoSRV,rtGbNormalSRV,rtMatSRV,nullptr,nullptr,nullptr,rtMapLightSRV,rtEnvironmentView};
        rtDenoised=RunRtDenoise(blurFrameDesc.Width,blurFrameDesc.Height,c,lv,15);
    }
    RtWorldLookBinding worldMaterials;
    RtFilmicBinding filmic(rtReady && rtSettings.blenderFilmic);
    ID3D11Buffer* oldPS1=nullptr; context->PSGetConstantBuffers(1,1,&oldPS1);
    ContextState state; state.Save();
    D3D11_VIEWPORT viewport{0,0,static_cast<float>(blurFrameDesc.Width),static_cast<float>(blurFrameDesc.Height),0,1};
    context->RSSetViewports(1,&viewport); context->RSSetState(blurRasterizer);
    context->OMSetRenderTargets(1,&backBufferView,nullptr);
    SetOpaqueBlending(nullptr,nullptr);
    context->OMSetBlendState(opaqueBlendState,nullptr,0xffffffff);
    context->OMSetDepthStencilState(blurDepthState,0);
    context->IASetInputLayout(nullptr); context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(labVS,nullptr,0); context->PSSetShader(labPS,nullptr,0);
    context->GSSetShader(nullptr,nullptr,0); context->HSSetShader(nullptr,nullptr,0); context->DSSetShader(nullptr,nullptr,0);
    context->PSSetConstantBuffers(0,1,&labBuffer); ID3D11SamplerState* samplers[2]={pointSampler,labShadowSampler};context->PSSetSamplers(0,2,samplers);
    ID3D11ShaderResourceView* views[5]={blurFrameView,multisampled?nullptr:depth,labShadowSRV,multisampled?depth:nullptr,labReceiverSRV}; context->PSSetShaderResources(0,5,views);
    ID3D11SamplerState* oldS2=nullptr;context->PSGetSamplers(2,1,&oldS2);
    if(rtReady){context->PSSetSamplers(2,1,&rtWrapSampler);ID3D11ShaderResourceView* rtViews[9]={rtNodeSRV,rtTriSRV,rtGBufferReady?rtGbAlbedoSRV:nullptr,rtGBufferReady?rtGbNormalSRV:nullptr,rtMatSRV,rtDenoised?rtDenoisedSRV:nullptr,rtGBufferReady?rtHitTextures:nullptr,rtUvSRV,rtMapLightSRV};context->PSSetShaderResources(5,9,rtViews);context->PSSetConstantBuffers(1,1,&rtParamBuffer);}
    else {   // (v725) no ray tracing this frame: an empty slot reads as zeros, "no ray tracing", so the original fog is what is drawn. It used to read whatever the game had bound there.
        ID3D11Buffer* noRayTracing=nullptr; context->PSSetConstantBuffers(1,1,&noRayTracing);
    }
    ID3D11SamplerState* oldS4 = nullptr;
    context->PSGetSamplers(4, 1, &oldS4);
    ID3D11Buffer* oldPS4Cb = nullptr; context->PSGetConstantBuffers(4, 1, &oldPS4Cb);
    if (rtReady) {
        context->PSSetShaderResources(14, 1, &rtEnvironmentView);
        context->PSSetSamplers(4, 1, &rtEnvironmentSampler);
    }
    {   // the helper's light texture + camera for the final composite (players / weapons); a null buffer reads as zeros = "not available"
        ID3D11Buffer* helperCb = (rtReady && rtHelperActive) ? rtHelperCb : nullptr;
        ID3D11ShaderResourceView* helperSrv = (rtReady && rtHelperActive) ? rtHelperCurrent : nullptr;
        context->PSSetConstantBuffers(4, 1, &helperCb);
        context->PSSetShaderResources(15, 1, &helperSrv);
        // (v714) the players' light smoothed over time, as this frame's pass left it (RtHelper.inl): what the players' look-up reads when the final pass is told to (hFade.z)
        ID3D11ShaderResourceView* actorSmooth = (rtReady && rtHelperActive && rtActUse && rtActNewest >= 0) ? rtActSRV[rtActNewest] : nullptr;
        context->PSSetShaderResources(47, 1, &actorSmooth);
        ID3D11ShaderResourceView* propsSrv = (rtReady && rtGBufferReady) ? rtGbPropsSRV : nullptr; context->PSSetShaderResources(16, 1, &propsSrv);
        ID3D11ShaderResourceView* reflectSrv = (rtReady && rtGBufferReady && rtDenoised) ? rtReflectSRV : nullptr; context->PSSetShaderResources(17, 1, &reflectSrv);   // denoised automatic reflections
        ID3D11ShaderResourceView* glassSrvs[3] = {(rtReady && rtGBufferReady) ? rtGbBumpSRV : nullptr, (rtReady && rtGBufferReady) ? rtGbGlassSRV : nullptr, (rtReady && rtGBufferReady) ? rtGbGlassColourSRV : nullptr}; context->PSSetShaderResources(18, 3, glassSrvs);   // normal-map detail, glass
    }
    if (rtSettings.skyAuto && rtReady && (rtEnvMode == 0 || rtEnvMode == 3)) {
        // Learn the map's real sky: 64 x 36 samples of the game's frame wherever the depth buffer says "sky" (every 6th frame). Each sample's world direction
        // is known from the camera, so it is filed into an equirect panorama; the panorama fills in as the camera looks around and becomes the lighting
        // environment (diffuse sky light + reflections), tinted and as bright as the sky really is.
        static ID3D11Texture2D *skyTex = nullptr, *skyStaging = nullptr; static ID3D11RenderTargetView* skyRTV = nullptr;
        static ID3D11PixelShader* skyPS = nullptr; static std::string skyPSFor; static unsigned skyFrame = 0;
        constexpr UINT SKY_W = 64, SKY_H = 36;
        if (!skyPS || skyPSFor != labShaderSource) { SafeRelease(skyPS); if (CompileRtPixel(labShaderSource.data(), labShaderSource.size(), "LabSkySample", "psSkySample", &skyPS)) skyPSFor = labShaderSource; }
        if (!skyTex && skyPS) {
            D3D11_TEXTURE2D_DESC td{}; td.Width = SKY_W; td.Height = SKY_H; td.MipLevels = 1; td.ArraySize = 1; td.SampleDesc.Count = 1; td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
            td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_RENDER_TARGET;
            D3D11_TEXTURE2D_DESC sd = td; sd.Usage = D3D11_USAGE_STAGING; sd.BindFlags = 0; sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            if (FAILED(device->CreateTexture2D(&td, nullptr, &skyTex)) || FAILED(device->CreateRenderTargetView(skyTex, nullptr, &skyRTV)) || FAILED(device->CreateTexture2D(&sd, nullptr, &skyStaging))) { SafeRelease(skyRTV); SafeRelease(skyTex); SafeRelease(skyStaging); }
        }
        if (skyPS && skyTex && (skyFrame++ % 6) == 0) {
            D3D11_VIEWPORT skyViewport{0, 0, static_cast<float>(SKY_W), static_cast<float>(SKY_H), 0, 1}; context->RSSetViewports(1, &skyViewport);
            context->OMSetRenderTargets(1, &skyRTV, nullptr); context->PSSetShader(skyPS, nullptr, 0); context->Draw(3, 0);
            context->OMSetRenderTargets(1, &backBufferView, nullptr); context->RSSetViewports(1, &viewport); context->PSSetShader(labPS, nullptr, 0);
            // read last turn's samples without waiting for the GPU (waiting stalled the frame: a hitch while moving),
            // and queue the next copy only once the previous one has been read
            static LabConstants skyAt{}; static bool skyPending = false;
            D3D11_MAPPED_SUBRESOURCE m{};
            const LabConstants then = skyAt;
            const bool ready = skyPending && SUCCEEDED(context->Map(skyStaging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m));
            if (!skyPending) { context->CopyResource(skyStaging, skyTex); skyAt = c; skyPending = true; }
            if (ready) {
                skyPending = false;
                const glm::vec3 fwd(then.forward), left(then.left), up(then.up); const float tanX = then.forward.w, tanY = then.left.w;
                glm::vec3 sum(0); int n = 0;
                // (v732) The game's sky is brighter or darker by Global Lighting's stops, and the traced picture's exposure applies the same stops to its own light, so the sky
                // is learned as it is with none: counted twice, a night (-1.5 stops) would light the shade 3 stops down and the sun 1.5.
                const float stopsOut = std::exp2(-std::clamp(rtGameStops, -8.0f, 8.0f));
                for (UINT y = 0; y < SKY_H; ++y) {
                    const auto* row = reinterpret_cast<const std::uint16_t*>(static_cast<const char*>(m.pData) + y * m.RowPitch);
                    for (UINT x = 0; x < SKY_W; ++x) {
                        if (EnvHalf(row[x * 4 + 3]) <= 0.5f) continue;
                        const glm::vec3 color = glm::vec3(EnvHalf(row[x * 4]), EnvHalf(row[x * 4 + 1]), EnvHalf(row[x * 4 + 2])) * stopsOut;
                        const float u = (x + 0.5f) / SKY_W, v = (y + 0.5f) / SKY_H;
                        const glm::vec3 direction = glm::normalize(fwd - left * ((u * 2 - 1) * tanX) + up * ((1 - v * 2) * tanY));
                        RtLearnAddSample(direction, color); sum += color; ++n;
                    }
                }
                context->Unmap(skyStaging, 0);
                if (n >= 8) {
                    RtLearnUpload();
                    const glm::vec3 mean = sum / static_cast<float>(n);
                    if (rtEnvMode == 0) {   // no panorama yet: fall back to the flat sky colour from the mean
                        // (v731) kept apart from the Sky colour and Sky intensity sliders, which are the user's: UploadRtParams starts the flat sky from
                        // these and the sliders adjust it. Writing the sliders left them showing the learning's own numbers, and an HDRI loaded
                        // afterwards then took those as the user's choice.
                        const float peak = std::max({mean.r, mean.g, mean.b, 1e-4f});
                        rtSkyAutoColour = glm::vec3(mean.r / peak, mean.g / peak, mean.b / peak); rtSkyAutoFlat = true;
                        rtSkyAutoLevel = std::clamp(peak, 0.001f, 4.0f);
                    }
                    static unsigned skyLog = 0;
                    if ((skyLog++ % 20) == 0) LOG_INFO("Sky learn: {} sky samples, mean linear colour ({:.4f},{:.4f},{:.4f}), panorama {}", n, mean.r, mean.g, mean.b, rtLearnHasData ? "filling" : "empty");
                }
            }
        }
    }
    ID3D11ShaderResourceView* oldFxAdditiveDepth = nullptr;
    context->PSGetShaderResources(43, 1, &oldFxAdditiveDepth);
    ID3D11ShaderResourceView* oldSmokeGuide = nullptr;
    ID3D11SamplerState* oldSmokeSampler = nullptr;
    context->PSGetShaderResources(44, 1, &oldSmokeGuide);
    context->PSGetSamplers(3, 1, &oldSmokeSampler);
    context->PSSetShaderResources(44, 1, &smokeDepthGuide);
    context->PSSetSamplers(3, 1, &blurSampler);
    {   // the game's own effects and the lights they make, for the final pass
        ID3D11ShaderResourceView* shown[3] = {fx[0], fx[1], fx[2]};
        ID3D11ShaderResourceView* glow = fx[0] ? fxGlowView : nullptr;
        if (!rtSettings.keepEffects) shown[0] = shown[1] = shown[2] = glow = nullptr;
        context->PSSetShaderResources(21, 3, shown);
        context->PSSetShaderResources(24, 1, &fxLamps);
        context->PSSetShaderResources(36, 1, &glow);
        auto* additiveDepth = glow ? fxLayer.depthView[fxLegacyDepth ? 0 : 1] : nullptr;
        context->PSSetShaderResources(43, 1, &additiveDepth);
    }
    ID3D11ShaderResourceView* oldLedOverlay = nullptr;
    context->PSGetShaderResources(26, 1, &oldLedOverlay);
    ID3D11ShaderResourceView* overlay = rtGBufferReady && rtLedOverlayReady ? rtLedOverlaySRV : nullptr;
    context->PSSetShaderResources(26, 1, &overlay);
    const bool captureFrame = RtCaptureDue();   // v707: the frame the "save pictures" button asked for
    labGpuTimer.Start();
    {
        const RtOcclusionBinding occlusion(rtDenoised ? rtOcclusionField : nullptr);
        const RtLedShaderBinding ledPanels(rtWrapSampler);
        const RtActorLookBinding actorLooks;
        ID3D11ShaderResourceView* previous[3]{};
        context->PSGetShaderResources(37, 3, previous);
        auto* viewmodel = rtViewmodelWanted ? DrawRtViewmodel(blurFrameDesc.Width, blurFrameDesc.Height, multisampled, labPS) : nullptr;
        context->PSSetShaderResources(39, 1, &viewmodel);
        context->Draw(3,0);
        // (v706: the water probe reads what the composite just read and drew; it puts the targets and the shader back)
        if (rtGBufferReady && rtDenoised) RunRtWaterProbe(swapChain, backBufferView, viewport, labPS);
        if (captureFrame) RtCaptureAfterComposite(swapChain, backBufferView, rtGBufferReady);
        context->PSSetShaderResources(37, 3, previous);
        for (auto*& resource : previous) SafeRelease(resource);
    }
    ID3D11ShaderResourceView* none[25]{}; context->PSSetShaderResources(0,25,none); context->PSSetShaderResources(36,1,none);
    { ID3D11ShaderResourceView* noSmooth = nullptr; context->PSSetShaderResources(47, 1, &noSmooth); }   // the players' smoothed light (v714)
    context->PSSetShaderResources(26, 1, &oldLedOverlay);
    SafeRelease(oldLedOverlay);
    // (with the game's anti-aliasing off its depth is a plain texture: the passes read that too, they ran only with it on before)
    if (rtGBufferReady && c.options.w == 0 && (rtSettings.debugView == 7 || rtSettings.debugView == 8 || rtSettings.debugView == 10))
        DrawRtOutlineRepair(swapChain, depth, backBufferView, multisampled);
    // Silhouettes: the composite decides per pixel, the game's frame is multisampled. Pixels whose depth samples straddle
    // an edge are rebuilt from the clean pixels on both sides, in proportion to the samples.
    if (rtGBufferReady && multisampled && c.options.w == 0 && (rtSettings.debugView == 7 || rtSettings.debugView == 8 || rtSettings.debugView == 10)) {
        if (!labEdgeTried) { labEdgeTried = true; CompileRtPixel(labShaderSource.data(), labShaderSource.size(), "LabEdges", "psEdges", &labEdgePS); }
        if (labEdgePS) {
            ID3D11Texture2D* frame = nullptr;
            if (SUCCEEDED(swapChain->GetBuffer(0, IID_PPV_ARGS(&frame)))) {
                context->OMSetRenderTargets(0, nullptr, nullptr);
                const bool copied = CopyFrameForBlur(frame);
                SafeRelease(frame);
                if (copied) {
                    context->OMSetRenderTargets(1, &backBufferView, nullptr);
                    ID3D11ShaderResourceView* edgeViews[4] = {blurFrameView, nullptr, nullptr, depth};
                    context->PSSetShaderResources(0, 4, edgeViews);
                    context->PSSetShader(labEdgePS, nullptr, 0);
                    context->Draw(3, 0);
                    context->PSSetShaderResources(0, 4, none);
                }
            }
        }
    }
    // Heat haze of explosions and fire: shift the traced picture where the game's haze effects would have (EffectLayer.inl).
    if (fxOnlyLayer && rtSettings.keepEffects && fxDistortViews[0] && fxDistortViews[1] && c.options.w == 0) {
        if (!std::exchange(fxDistortTried, true) &&
            !CompileRtPixel(FX_DISTORT_SHADER, sizeof(FX_DISTORT_SHADER) - 1, "FxDistort", "distortPS", &fxDistortPS))
            LOG_ERROR("Heat haze: shader failed to compile");
        if (fxDistortPS) {
            ID3D11Texture2D* frame = nullptr;
            if (SUCCEEDED(swapChain->GetBuffer(0, IID_PPV_ARGS(&frame)))) {
                context->OMSetRenderTargets(0, nullptr, nullptr);
                const bool copied = CopyFrameForBlur(frame);
                SafeRelease(frame);
                if (copied) {
                    context->OMSetRenderTargets(1, &backBufferView, nullptr);
                    ID3D11ShaderResourceView* hazeViews[3] = {blurFrameView, fxDistortViews[0], fxDistortViews[1]};
                    context->PSSetShaderResources(0, 3, hazeViews);
                    context->PSSetSamplers(0, 1, &blurSampler);
                    context->PSSetShader(fxDistortPS, nullptr, 0);
                    context->Draw(3, 0);
                    context->PSSetShaderResources(0, 3, none);
                    context->PSSetSamplers(0, 1, &pointSampler);
                }
            }
        }
    }
    if (rtGBufferReady && rtSettings.cinematicGrade && rtSettings.gradeClarity > 0 && c.options.w == 0 &&
        (rtSettings.debugView == 7 || rtSettings.debugView == 8 || rtSettings.debugView == 10)) {
        if (!std::exchange(labClarityTried, true))
            CompileRtPixel(labShaderSource.data(), labShaderSource.size(), "LabClarity", "psClarity", &labClarityPS);
        if (labClarityPS) {
            ID3D11Texture2D* frame = nullptr;
            if (SUCCEEDED(swapChain->GetBuffer(0, IID_PPV_ARGS(&frame)))) {
                context->OMSetRenderTargets(0, nullptr, nullptr);
                const bool copied = CopyFrameForBlur(frame);
                SafeRelease(frame);
                if (copied) {
                    context->OMSetRenderTargets(1, &backBufferView, nullptr);
                    context->PSSetShaderResources(0, 1, &blurFrameView);
                    context->PSSetShader(labClarityPS, nullptr, 0);
                    context->Draw(3, 0);
                    context->PSSetShaderResources(0, 1, none);
                }
            }
        }
    }
    labGpuTimer.Stop();
    if (fxDebugLayer && fx[0] && fx[1])
        DrawFxLayerInspection(fx, labBuffer);
    if (captureFrame) RtCaptureFinish(swapChain);
    context->PSSetShaderResources(43, 1, &oldFxAdditiveDepth);
    SafeRelease(oldFxAdditiveDepth);
    context->PSSetShaderResources(44, 1, &oldSmokeGuide);
    SafeRelease(oldSmokeGuide);
    context->PSSetSamplers(3, 1, &oldSmokeSampler);
    SafeRelease(oldSmokeSampler);
    context->PSSetSamplers(4, 1, &oldS4); SafeRelease(oldS4);
    context->PSSetConstantBuffers(4, 1, &oldPS4Cb); SafeRelease(oldPS4Cb);
    context->PSSetSamplers(2,1,&oldS2);SafeRelease(oldS2);
    context->PSSetConstantBuffers(1,1,&oldPS1); SafeRelease(oldPS1);
    RtHelperReadsClose();   // everything of this frame that reads the helper's light texture has been queued: the GPU reports when it is through with it
    state.Restore();
    rtFrameShown = rtReady && (rtSettings.debugView < 4 || rtGBufferReady);
    filmGrade.ownsGrade = rtGBufferReady && ((rtSettings.blenderFilmic && rtFilmicView) ||
        (rtSettings.cinematicGrade && rtSettings.replaceNativeFilmGrade)) &&
        !labSettings.diagnostic && !labSettings.shadowDiagnostic && !labSettings.materialDiagnostic &&
        !labSettings.depthProbe && rtSettings.gbSkip == 0 &&
        (rtSettings.debugView == 7 || rtSettings.debugView == 8 || rtSettings.debugView == 10);
    customLights.traced = traceCustom && rtGBufferReady && !rtHelperPath;
    customLights.suppressNative = rtGBufferReady && !rtSettings.useNativeLights && rtSettings.gbSkip == 0 &&
        !labSettings.diagnostic && !labSettings.shadowDiagnostic && !labSettings.materialDiagnostic &&
        !labSettings.depthProbe && (rtSettings.debugView == 7 || rtSettings.debugView == 8);
    rtLabLightCount = static_cast<int>(count);
    rtLabLightsTraced = customLights.traced;
    {   // (for finding why the lights do or do not light the traced picture: said whenever any part of it changes, not every frame)
        static std::string lastRoute;
        static std::uint64_t lastRouteTick = 0;
        auto route = std::format("{} light{} {} (ray tracing {}, G-buffer {}, debug view {}, legacy diagnostic {}, G-buffer test switch {}, helper {})",
            count, count == 1 ? "" : "s", customLights.traced ? "lit by the ray tracer" : "left to the game's renderer",
            rtReady ? "ready" : "not ready", rtGBufferReady ? "drawn" : "not drawn", rtSettings.debugView, static_cast<int>(c.options.w),
            rtSettings.gbSkip, rtHelperActive ? "on" : "off");
        const auto now = GetTickCount64();
        if (route != lastRoute && now - lastRouteTick >= 1000) {   // (a state that flips every frame is told once a second, not every frame)
            LOG_INFO("Editor lights with ray tracing: {}", route);
            lastRoute = std::move(route); lastRouteTick = now;
        }
    }
    labStatus=std::format("Drawing: {} lights, {} shadow maps, {} samples, {} receiver triangles, {}x{} {}",count,shadowCount,labSettings.steps,receiverTriangles,blurFrameDesc.Width,blurFrameDesc.Height,multisampled?"MS depth":"2D depth");
}

