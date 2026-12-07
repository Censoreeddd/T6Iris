#pragma once
#include "StdInclude.hpp"

// People of the campaign (Woods, ...) as models of the multiplayer game: a model pack (t6xmodelpack, "T6iris-campaign-
// models.bin" in the release's Plugins\T6iris\packs, or next to the game's .exe) read and rebuilt in memory as the game
// lays an XModel out (OpenAssetTools'
// T6_Assets.h at 32 bits), each surface's vertices and triangles in Direct3D buffers of its own, as the game's models
// have them (the game's log showed: one buffer each, exactly vertCount * 32 and triCount * 6 bytes, default usage).
// The people's zones can't be loaded by the multiplayer game (it hung), so their meshes are built here instead; they
// stand on the multiplayer skeleton (plus the face's bones), whose animations they play.
//
// Their materials are the game's own, found by the techset the campaign's has (or the stand-in the caller gives where
// the multiplayer game has none): the textures come later.
namespace IWXMVM::T6::CampaignModels
{
    // What the game has, for the models' materials. Game's thread.
    struct Donors
    {
        // the game's materials by the name of their techset (the first of each; the game's Material structure)
        std::map<std::string, const std::uint8_t*, std::less<>> byTechset;
        // the game's materials by their own name ("mc/mtl_gen_eye_iris_blue": the eyes are the game's own, as the characters have)
        std::map<std::string, const std::uint8_t*, std::less<>> byName;
        // the game's images by their own name ("c_gen_arm_rim_mask_norim_c", the GfxImage structure): what the pack's
        // materials name with a ',' first (common_mp's: the pack hasn't their pictures) is the game's copy of that one
        std::map<std::string, const std::uint8_t*, std::less<>> imageByName;
        // the material a surface gets where none has its techset
        const std::uint8_t* standIn = nullptr;
        // SL_GetString: a script string's number (the bones' names are those)
        std::function<std::uint16_t(const char*)> scriptString;
    };

    struct Model
    {
        std::string name;
        const std::uint8_t* xmodel = nullptr;  // the game's XModel structure, kept for good
        std::uint32_t bones = 0;
    };

    // Reads the pack and builds its models (those already built by name are left as they are). The models' small text
    // files of settings (T6iris-hair.txt) are kept in settingsFolder, the game's, wherever the pack is. Returns a line
    // for the log: what was built, or why it wasn't.
    std::string Load(const std::filesystem::path& file, const Donors& donors, const std::filesystem::path& settingsFolder);

    // The built models' textures: each image of the pack read from the game's archives (sp.ipak, base.ipak, ...: where they are), made a Direct3D texture, and
    // each surface's material made again from the game's own of its techset with those textures. Game's thread, after
    // Load. Returns a line for the log.
    std::string GiveTextures(const Donors& donors, const std::filesystem::path& zoneFolder);

    // Whether the game's script strings or materials are new since the models were built or last refreshed (a film was
    // loaded again), and giving the models the bones' names as the game has them now and forgetting their materials,
    // which GiveTextures makes again. Game's thread.
    bool NeedsRefresh(const Donors& donors);
    void Refresh(const Donors& donors);

    // What the game binds when it draws the built models' surfaces, from the draw hook's record since the last call
    // (D3D11::TakeSurfaceDraws), logged: the pictures put right where the game binds another material's, how often, and
    // each new way a surface was bound, named. The check's pictures are given again where the game's changed. Every few
    // seconds, game's thread.
    void LogSurfaceDraws();

    // The bones of a built model's face: the eyes and lids that T6iris poses itself (the eyes turn and the lids blink,
    // where no face animation moves them), their indices in its skeleton, -1 where it hasn't one; and all the face's
    // bones (the brows, cheeks, lips, jaw, nose, eyes and lids), which the face animations move by name and T6iris
    // carries along with the head where none does
    struct FaceRig
    {
        int head = -1;
        int eye[2] = {-1, -1};     // left, right
        int lidTop[2] = {-1, -1};  // left, right
        int lidBottom[2] = {-1, -1};
        struct Bone
        {
            int index;
            std::uint16_t name;  // its script string, which an animation's bone list holds
            std::string text;
        };
        std::vector<Bone> bones;
    };
    // the face rig of a built model (its XModel); null for any other. Any thread.
    const FaceRig* GetFaceRig(const void* xmodel);

    // a built model by name; null for none. Any thread.
    const std::uint8_t* Find(std::string_view name);
    // every built model. Any thread.
    std::vector<Model> GetAll();
}  // namespace IWXMVM::T6::CampaignModels
