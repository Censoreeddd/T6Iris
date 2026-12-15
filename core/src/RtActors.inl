// Posed player + held-weapon triangles for the DXR helper. Included from RtHelper.inl.
// Port of Codex's out-of-process live pose capture (outputs\BO2-Actor-DXR-Updates\live-pose.inl) to run inside the game:
//   - the static parts of every model (rest positions, skin weights, indices) are read once and cached per model pointer,
//   - each frame only the bone poses are read and the cached vertices are skinned,
//   - all entities whose DObj holds a body (slot 0) and a world weapon (slot 1) are captured: players, bots and replay actors.
// Addresses are specific to this Redacted t6mpv43 build (they are the ones Codex verified on a live Uplink replay).
// Not covered: first-person viewmodels, alpha-tested / blended surfaces (hair cards, glass), quantized-vertex surfaces, any other attachments.
namespace RtActors {
using u8 = std::uint8_t; using u16 = std::uint16_t; using u32 = std::uint32_t;
struct V3 { float x, y, z; };
inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline bool finite3(V3 a) { return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z); }
struct Pose { V3 q; float w; V3 t; float weight; };
static_assert(sizeof(Pose) == 32);
inline V3 rotate(const Pose& p, V3 v, bool inverse) {
    V3 q = p.q * (inverse ? -1.0f : 1.0f);
    return v + (cross(q, v) * p.w + cross(q, cross(q, v))) * (2.0f / (dot(q, q) + p.w * p.w));
}
inline bool valid(const Pose& p) { const float q2 = dot(p.q, p.q) + p.w * p.w; return finite3(p.t) && dot(p.t, p.t) < 1e12f && q2 > 0.5f && q2 < 1.5f; }

template <class T> bool rd(std::uintptr_t p, T& out) { if (!p || IsBadReadPtr(reinterpret_cast<const void*>(p), sizeof(T))) return false; std::memcpy(&out, reinterpret_cast<const void*>(p), sizeof(T)); return true; }
inline bool rdBytes(std::uintptr_t p, std::size_t n, std::vector<u8>& out) {
    if (!p || !n || n > 64u * 1024 * 1024 || IsBadReadPtr(reinterpret_cast<const void*>(p), n)) return false;
    out.resize(n); std::memcpy(out.data(), reinterpret_cast<const void*>(p), n); return true;
}
template <class T> T at(const std::vector<u8>& b, std::size_t p) { T v{}; if (p + sizeof(T) <= b.size()) std::memcpy(&v, b.data() + p, sizeof(T)); return v; }
inline std::string cstr(std::uintptr_t p) {
    std::string s; if (!p) return s;
    for (int i = 0; i < 95; ++i) { if (IsBadReadPtr(reinterpret_cast<const void*>(p + i), 1)) break; const char c = *reinterpret_cast<const char*>(p + i); if (!c) break; s.push_back(c); }
    return s;
}

struct Weight { u16 bone; float value; };
using Weights = std::array<Weight, 4>;
struct SurfaceCache {
    std::vector<V3> rest; std::vector<Weights> weights; std::vector<u16> indices;   // indices: 3 per triangle
    std::vector<std::array<float, 2>> uv; std::vector<V3> normals;                  // per vertex, for the G-buffer and the ray tracer
    ID3D11ShaderResourceView *colour = nullptr, *spec = nullptr, *bump = nullptr;     // the material's maps (a reference is held)
    glm::vec4 rule{0.0f};                                                           // how it reflects (RtActorRule)
    ID3D11ShaderResourceView* occlusion = nullptr; int kind = 9;                    // its occlusion map (weapons have one) and RtActorKind
    std::vector<std::uint32_t> tint;                                                // per vertex, the colour map there (filled once)
    bool nativePane = false;
    bool overlay = false; float overlayCut = 0;                                     // a vehicle's decal or glow: the game's own pixel shows (RtActors::modelFor)
    int slot = 0;                                                                   // the material, for the user's settings
    std::vector<std::uint32_t> piece;                                               // per triangle: its piece number
    std::uint32_t material = 0;                                                     // the game's material, and the images it lists: what a camo's override swaps (SceneOverrides.hpp)
    std::vector<std::uint32_t> images;
};
struct ModelCache { bool built = false; bool usable = false; unsigned bones = 0; float reach = 0; std::vector<Pose> bind; std::vector<int> parent; std::vector<SurfaceCache> surfaces; std::string name; };
inline std::map<std::pair<u32, bool>, ModelCache> cache;

// A material's texture of one kind: 16-byte entries, the kind at +7 (2 colour, 5 normal, 8 specular), the image at +12;
// an image starts with its shader view and has its name's pointer at +72.
// A material can carry more than one colour map: skin and eyes list a rim-light mask first (white on the arms, which made
// the hands chalky, black on the faces, which made them dark), some heads a swatch. Those are never the surface's colour.
inline ID3D11ShaderResourceView* textureOf(u32 material, u8 kind) {
    std::vector<u8> m; if (!rdBytes(material, 0x64, m)) return nullptr;
    const unsigned count = m[0x54]; if (!count || count >= 32) return nullptr;
    std::vector<u8> table; if (!rdBytes(at<u32>(m, 0x60), count * 16, table)) return nullptr;
    ID3D11ShaderResourceView* fallback = nullptr;
    for (unsigned i = 0; i < count; ++i) {
        if (table[i * 16 + 7] != kind) continue;
        const u32 image = at<u32>(table, i * 16 + 12); u32 view = 0, name = 0;
        if (!rd(image, view) || !view || !rd(image + 72, name)) continue;
        const std::string picture = cstr(name);
        if (kind == 5 && picture.starts_with("$identity")) continue;
        auto* srv = reinterpret_cast<ID3D11ShaderResourceView*>(static_cast<std::uintptr_t>(view));
        if (IsBadReadPtr(srv, 4)) continue;
        if (kind == 2 && (picture.find("rim_mask") != std::string::npos || picture.find("swatch") != std::string::npos || picture.starts_with("sw_") || picture.starts_with("$"))) {
            if (!fallback) fallback = srv;
            continue;
        }
        srv->AddRef(); return srv;
    }
    if (fallback && kind != 2) { fallback->AddRef(); return fallback; }
    return nullptr;
}
// Every image a material lists (the 16-byte entries of its texture table, the image at +12), whatever it is for: a weapon's camo
// swaps a placeholder image of the gun's materials for the camo's own (R_AddImageOverride).
inline std::vector<u32> imagesOf(u32 material) {
    std::vector<u32> images;
    std::vector<u8> m; if (!rdBytes(material, 0x64, m)) return images;
    const unsigned count = m[0x54]; if (!count || count >= 32) return images;
    std::vector<u8> table; if (!rdBytes(at<u32>(m, 0x60), count * 16, table)) return images;
    for (unsigned i = 0; i < count; ++i) if (const u32 image = at<u32>(table, i * 16 + 12)) images.push_back(image);
    return images;
}
inline float halfValue(u16 h) {
    const u32 sign = (h & 0x8000u) << 16, exponent = (h >> 10) & 31u, mantissa = h & 1023u;
    if (exponent == 0) return 0.0f;
    const u32 bits = sign | ((exponent + 112) << 23) | (mantissa << 13); float f; std::memcpy(&f, &bits, 4); return f;
}

// A colour map as 128 x 128 sRGB texels, drawn by the GPU (the maps are block compressed) and read back once.
inline const std::vector<std::uint32_t>* smallPicture(ID3D11ShaderResourceView* colour) {
    static std::map<ID3D11ShaderResourceView*, std::vector<std::uint32_t>> pictures;
    if (const auto found = pictures.find(colour); found != pictures.end()) return &found->second;
    if (!colour || !rtFsVS || !rtAvgPS || !rtDrawBuffer || !rtWrapSampler) return nullptr;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> target, readable; Microsoft::WRL::ComPtr<ID3D11RenderTargetView> view;
    D3D11_TEXTURE2D_DESC td{}; td.Width = td.Height = 128; td.MipLevels = 1; td.ArraySize = 1; td.SampleDesc.Count = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB; td.BindFlags = D3D11_BIND_RENDER_TARGET;
    if (FAILED(device->CreateTexture2D(&td, nullptr, &target)) || FAILED(device->CreateRenderTargetView(target.Get(), nullptr, &view))) return nullptr;
    td.BindFlags = 0; td.Usage = D3D11_USAGE_STAGING; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(device->CreateTexture2D(&td, nullptr, &readable))) return nullptr;
    auto& picture = pictures[colour];
    {
        ContextState state; state.Save();
        ID3D11Buffer* oldCb = nullptr; ID3D11SamplerState* oldSampler = nullptr;
        context->PSGetConstantBuffers(2, 1, &oldCb); context->PSGetSamplers(2, 1, &oldSampler);
        D3D11_MAPPED_SUBRESOURCE m{};
        if (SUCCEEDED(context->Map(rtDrawBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
            const glm::vec4 info(RtSrvIsSrgb(colour) ? 0.0f : 1.0f, 1.0f, 1.0f, 0.0f); std::memcpy(m.pData, &info, sizeof(info)); context->Unmap(rtDrawBuffer, 0);
            ID3D11RenderTargetView* to = view.Get(); context->OMSetRenderTargets(1, &to, nullptr);
            context->OMSetBlendState(opaqueBlendState, nullptr, 0xffffffff); context->OMSetDepthStencilState(rtGbDepthState, 0); context->RSSetState(rtGbRaster);
            const D3D11_VIEWPORT vp{0, 0, 128, 128, 0, 1}; context->RSSetViewports(1, &vp);
            context->IASetInputLayout(nullptr); context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            context->VSSetShader(rtFsVS, nullptr, 0); context->GSSetShader(nullptr, nullptr, 0); context->HSSetShader(nullptr, nullptr, 0); context->DSSetShader(nullptr, nullptr, 0);
            context->PSSetShader(rtAvgPS, nullptr, 0); context->PSSetShaderResources(0, 1, &colour);
            context->PSSetConstantBuffers(2, 1, &rtDrawBuffer); context->PSSetSamplers(2, 1, &rtWrapSampler);
            context->Draw(3, 0);
            ID3D11ShaderResourceView* none = nullptr; context->PSSetShaderResources(0, 1, &none);
            context->CopyResource(readable.Get(), target.Get());
            if (SUCCEEDED(context->Map(readable.Get(), 0, D3D11_MAP_READ, 0, &m))) {
                picture.resize(128 * 128);
                for (int y = 0; y < 128; ++y) std::memcpy(&picture[y * 128], static_cast<const char*>(m.pData) + y * m.RowPitch, 128 * 4);
                context->Unmap(readable.Get(), 0);
            }
        }
        context->PSSetConstantBuffers(2, 1, &oldCb); context->PSSetSamplers(2, 1, &oldSampler);
        SafeRelease(oldCb); SafeRelease(oldSampler);
        state.Restore();
    }
    return &picture;
}
// A model's vertex colours, once its colour maps can be read.
inline void tintModel(ModelCache& m) {
    for (auto& s : m.surfaces) {
        if (!s.tint.empty()) continue;
        const auto* picture = smallPicture(s.colour);
        if (s.colour && !picture) continue;
        s.tint.assign(s.rest.size(), 0xff303030u);
        if (!picture || picture->empty()) continue;
        for (std::size_t v = 0; v < s.rest.size(); ++v) {
            auto wrapped = [](float c) { return std::min(127, static_cast<int>((c - std::floor(c)) * 128.0f)); };
            s.tint[v] = (*picture)[wrapped(s.uv[v][1]) * 128 + wrapped(s.uv[v][0])];
        }
    }
}

// The surface's connected parts, each given a piece number: triangles that share a corner position belong together (the
// mesh's texture seams split vertices, so positions are compared, not vertex numbers).
inline void splitPieces(SurfaceCache& s, const std::string& prefix) {
    const std::size_t vc = s.rest.size(), triangles = s.indices.size() / 3;
    std::vector<unsigned> root(vc);
    std::map<std::tuple<int, int, int>, unsigned> at;
    for (unsigned v = 0; v < vc; ++v) root[v] = at.try_emplace({static_cast<int>(std::lround(s.rest[v].x * 50)), static_cast<int>(std::lround(s.rest[v].y * 50)), static_cast<int>(std::lround(s.rest[v].z * 50))}, v).first->second;
    auto find = [&](unsigned v) { while (root[v] != v) { root[v] = root[root[v]]; v = root[v]; } return v; };
    for (std::size_t t = 0; t < triangles; ++t) {
        const unsigned a = s.indices[t * 3], b = s.indices[t * 3 + 1], c = s.indices[t * 3 + 2];
        if (a >= vc || b >= vc || c >= vc) continue;
        root[find(b)] = find(a); root[find(c)] = find(a);
    }
    std::map<unsigned, std::uint32_t> numbers;
    s.piece.assign(triangles, 0);
    for (std::size_t t = 0; t < triangles; ++t) {
        const unsigned a = s.indices[t * 3]; if (a >= vc) continue;
        auto [found, added] = numbers.try_emplace(find(a), static_cast<std::uint32_t>(rtActorPieceKeys.size()));
        if (added) rtActorPieceKeys.push_back(prefix + std::to_string(numbers.size() - 1));
        s.piece[t] = found->second;
    }
}

// Opaque surfaces only: the colour pass state must be opaque with depth write (same test Codex used on the live asset table).
inline bool opaqueMaterial(u32 pointer) {
    std::vector<u8> m; if (!rdBytes(pointer, 0x6c, m)) return false;
    if (m[0x58] != 0 && m[0x58] != 3 && m[0x58] != 6) return false;
    if (!m[0x56] || !at<u32>(m, 0x68)) return false;
    std::vector<u8> states; if (!rdBytes(at<u32>(m, 0x68), m[0x56] * 20u, states)) return false;
    bool found = false;
    for (unsigned i = 2; i < 26; ++i) {
        const unsigned index = m[0x30 + i]; if (index >= m[0x56]) continue;
        const u32 bits = at<u32>(states, index * 20);
        if (!(bits & (1u << 27))) continue;
        found = true;
        const unsigned op = (bits >> 8) & 7u;
        if (!(bits & (1u << 11)) || (op != 0 && !(op == 1 && (bits & 15u) == 2 && ((bits >> 4) & 15u) == 1))) return false;
    }
    return found;
}

inline ModelCache& modelFor(u32 pointer, bool rigid = false) {
    auto& c = cache[{pointer, rigid}];
    if (c.built) return c;
    c.built = true;
    std::vector<u8> model; if (!rdBytes(pointer, 0x28 + 28, model)) return c;
    c.name = cstr(at<u32>(model, 0));
    // Rigid scene submission also contains the map's environment shell. It is rendered by BO2,
    // but must never become an opaque actor receiver or a ray-traced occluder.
    if (c.name == "skybox" || c.name.starts_with("skybox_")) return c;
    const unsigned bones = model[4], count = at<u16>(model, 0x2c), first = at<u16>(model, 0x2e);
    if (!bones || bones > 160 || !count || first + count > model[6]) return c;
    std::vector<u8> bind, surfaces, materials;
    if ((!rigid && !rdBytes(at<u32>(model, 0x1c), bones * 32, bind)) || !rdBytes(at<u32>(model, 0x20), (first + count) * 80, surfaces) || !rdBytes(at<u32>(model, 0x24), (first + count) * 4, materials)) return c;
    c.bones = bones;
    if (!rigid) {
        c.bind.resize(bones);
        std::memcpy(c.bind.data(), bind.data(), bones * 32);
    }
    // each bone's parent: the list at 0xC holds, for every bone after the roots (their number at 5), how far back it is
    c.parent.assign(bones, -1);
    if (const unsigned roots = model[5]; roots < bones) {
        std::vector<u8> back;
        if (rdBytes(at<u32>(model, 0xc), bones - roots, back))
            for (unsigned b = roots; b < bones; ++b) if (back[b - roots] && back[b - roots] <= b) c.parent[b] = static_cast<int>(b - back[b - roots]);
    }
    unsigned skippedPacked = 0, skippedBlend = 0; std::string blendNames;
    for (unsigned si = first; si < first + count; ++si) {
        const std::size_t b = si * 80;
        const unsigned flags = at<u16>(surfaces, b + 2), vc = at<u16>(surfaces, b + 4), tc = at<u16>(surfaces, b + 6);
        if ((flags & 1) || !vc || !tc) { skippedPacked += (flags & 1) ? 1 : 0; continue; }   // quantized layouts are separate
        const u32 material = at<u32>(materials, si * 4);
        u32 materialName = 0;
        rd(material, materialName);
        const auto name = cstr(materialName);
        // A vehicle model holds its wrecked state too ("..._destroyed_red", "..._d", "shattered"), hidden until it is blown up. All of it
        // was captured on top of the intact body: two bodies in the same place, so the car flickered between them and showed its
        // insides (half transparent SUVs). The intact parts only, unless the model itself is a wreck.
        if (c.name.starts_with("veh_") && c.name.find("destroyed") == std::string::npos && !c.name.ends_with("_d") && c.name.find("_dest") == std::string::npos &&
            (name.find("destroyed") != std::string::npos || name.find("_dest") != std::string::npos || name.ends_with("_d") || name.find("shattered") != std::string::npos)) { ++skippedBlend; continue; }
        const bool opaque = opaqueMaterial(material);
        u8 region = 0;
        const int kind = RtActorKind(name);
        const bool pane = !opaque && (kind == 3 || kind == 2) && material && rd(material + 0x58, region) && (region == 1 || region == 4);
        // A vehicle's blended decals and glows (police lettering and numbers, flickering light bars) are in no other pass: the
        // opaque body under them is lit from its own albedo, which loses them. They go into the G-buffer as overlays (alpha 0.7:
        // the final pass keeps the game's own pixel there, as it does for the map's glowing overlays).
        u8 overlayRegion = 0;
        const bool overlay = !opaque && !pane && c.name.starts_with("veh_") && material && rd(material + 0x58, overlayRegion) &&
                             (overlayRegion == 1 || overlayRegion == 3 || overlayRegion == 4) && name.find("invisible") == std::string::npos &&
                             name.find("shadow") == std::string::npos && name.find("caulk") == std::string::npos;
        if (!opaque && !pane && !overlay) { ++skippedBlend; if (blendNames.size() < 300) blendNames += name + " "; continue; }
        std::vector<Weights> weights(vc); unsigned next = 0, words = 0; bool bad = false;
        if (const unsigned lists = rigid ? 0 : surfaces[b + 1]) {
            std::vector<u8> list; if (!rdBytes(at<u32>(surfaces, b + 0x28), lists * 12u, list)) continue;
            for (unsigned j = 0; j < lists && !bad; ++j) {
                const unsigned offset = at<u16>(list, j * 12), n = at<u16>(list, j * 12 + 2);
                if (offset % 64 || offset / 64 >= bones || n > vc - next) { bad = true; break; }
                for (unsigned v = 0; v < n; ++v) weights[next++][0] = {static_cast<u16>(offset / 64), 1.0f};
            }
        }
        if (bad) continue;
        std::array<unsigned, 4> groups{};
        for (unsigned j = 0; j < 4; ++j) { groups[j] = at<u16>(surfaces, b + 0x10 + j * 2); words += groups[j] * (j * 2 + 1); }
        if (!rigid && words) {
            std::vector<u8> blend; if (!rdBytes(at<u32>(surfaces, b + 0x18), words * 2, blend)) continue;
            unsigned word = 0;
            for (unsigned j = 0; j < 4 && !bad; ++j) {
                if (groups[j] > vc - next) { bad = true; break; }
                for (unsigned v = 0; v < groups[j] && !bad; ++v) {
                    auto& w = weights[next++]; unsigned offset = at<u16>(blend, word++ * 2);
                    if (offset % 64 || offset / 64 >= bones) { bad = true; break; }
                    w[0] = {static_cast<u16>(offset / 64), 1.0f};
                    for (unsigned k = 1; k <= j; ++k) {
                        offset = at<u16>(blend, word++ * 2);
                        const float weight = at<u16>(blend, word++ * 2) / 65535.0f;
                        if (offset % 64 || offset / 64 >= bones) { bad = true; break; }
                        w[k] = {static_cast<u16>(offset / 64), weight}; w[0].value -= weight;
                    }
                    if (w[0].value < -0.0001f) bad = true;
                    w[0].value = std::max(w[0].value, 0.0f);
                }
            }
        }
        if (rigid || (!words && !surfaces[b + 1] && !(flags & 2u))) {
            for (auto& weight : weights) weight[0] = {0, 1.0f};
            next = vc;
        }
        if (bad || next != vc) continue;
        std::vector<u8> packed, indices;
        if (!rdBytes(at<u32>(surfaces, b + 0x20), vc * 32u, packed) || !rdBytes(at<u32>(surfaces, b + 0xc), tc * 6u, indices)) continue;
        SurfaceCache s; s.rest.resize(vc); s.weights = std::move(weights); s.indices.resize(tc * 3);
        for (unsigned v = 0; v < vc; ++v) s.rest[v] = at<V3>(packed, v * 32);
        std::memcpy(s.indices.data(), indices.data(), tc * 6u);
        // a packed vertex: position, bitangent sign, colour, texture coordinates (two half floats) at 20, normal (signed 10:10:10) at 24
        s.uv.resize(vc); s.normals.resize(vc);
        for (unsigned v = 0; v < vc; ++v) {
            const u32 uv = at<u32>(packed, v * 32 + 20), n = at<u32>(packed, v * 32 + 24);
            s.uv[v] = {halfValue(static_cast<u16>(uv)), halfValue(static_cast<u16>(uv >> 16))};
            auto signed10 = [](u32 bits) { return static_cast<float>(static_cast<int>(bits & 1023u) - ((bits & 512u) ? 1024 : 0)) / 511.0f; };
            s.normals[v] = {signed10(n), signed10(n >> 10), signed10(n >> 20)};
        }
        s.nativePane = pane;
        s.overlay = overlay;
        // lettering and numbers have a cut-out in the colour map's alpha; glows are the whole polygon
        s.overlayCut = overlay && (name.find("decal") != std::string::npos || name.find("letter") != std::string::npos || name.find("number") != std::string::npos || name.find("text") != std::string::npos || name.find("livery") != std::string::npos || name.find("police") != std::string::npos) && name.find("light") == std::string::npos && name.find("glow") == std::string::npos ? 0.35f : 0.0f;
        s.colour = textureOf(material, 2); s.spec = textureOf(material, 8); s.bump = textureOf(material, 5);
        s.material = material; s.images = imagesOf(material);
        s.rule = RtActorRule(name);
        s.kind = kind; s.occlusion = textureOf(material, 10); s.slot = RtActorSlot(name);
        splitPieces(s, name + "#" + c.name + "#" + std::to_string(si - first) + "#");
        // How far its rest vertices reach from its origin: the envelope that rejects stale bones must fit the model (a car is
        // longer than a person).
        for (const auto& v : s.rest) c.reach = std::max(c.reach, std::sqrt(dot(v, v)));
        c.surfaces.push_back(std::move(s));
    }
    c.usable = !c.surfaces.empty();
    // which surfaces of a model the traced scene lacks (a car missing its body shows through and casts no shadow)
    if (skippedPacked || skippedBlend || c.surfaces.size() + skippedPacked + skippedBlend < count)
        LOG_INFO("RT actor model {}: {} of {} surfaces kept; left out: {} packed, {} blended [{}]", c.name, c.surfaces.size(),
                 count, skippedPacked, skippedBlend, blendNames);
    return c;
}

// Skinning runs every frame while the demo plays, so it is made cheap: each bone's rest-to-live transform is worked out
// once per actor as a 3 x 4 matrix (the same rotation as 'rotate' above, which is linear in the point), the actors are
// skinned side by side on the machine's cores, and the models' names are read only once.
struct Bone { V3 x, y, z, t; bool ok, own; };   // posed = x * v.x + y * v.y + z * v.z + t; own: before hiding
// The game computes only the bones the drawn level of detail needs (their bits at 0x3C of the object, the first bone the
// highest); the others hold whatever was last in that memory, often another actor's. Their vertices follow the nearest
// computed bone above them.
inline void bonesOf(const ModelCache& m, const std::vector<u8>& poses, unsigned boneBase, const std::vector<u8>& object, std::vector<Bone>& bones) {
    bones.resize(m.bones);
    for (unsigned b = 0; b < m.bones; ++b) {
        Bone& out = bones[b];
        const unsigned global = boneBase + b;
        const Pose rest = m.bind[b], live = at<Pose>(poses, global * 32);
        const u32 bit = 0x80000000u >> (global % 32);
        const bool computed = (at<u32>(object, 0x3c + 4 * (global / 32)) & bit) != 0;
        if (!computed && m.parent[b] >= 0) { out = bones[m.parent[b]]; out.ok = out.own; }   // parents come before their children
        else {
            out.ok = out.own = computed && valid(rest) && valid(live);
            if (out.ok) {
                out.x = rotate(live, rotate(rest, V3{1, 0, 0}, true), false);
                out.y = rotate(live, rotate(rest, V3{0, 1, 0}, true), false);
                out.z = rotate(live, rotate(rest, V3{0, 0, 1}, true), false);
                out.t = live.t - (out.x * rest.t.x + out.y * rest.t.y + out.z * rest.t.z);
            }
        }
        if (at<u32>(object, 0x5c + 4 * (global / 32)) & bit) out.ok = false;   // a hidden part
    }
}
// Skins one cached model with the actor's live poses and appends accepted triangles (3 vertices each).
inline void skin(const ModelCache& m, const std::vector<u8>& poses, unsigned boneBase, unsigned totalPoses, const std::vector<u8>& object, RtActorFrame& frame,
                 const D3D11::RigidScenePlacement* placement = nullptr, const std::vector<SceneOverrides::Override>* overrides = nullptr, unsigned modelIndex = 0) {
    std::vector<float>& out = frame.positions;
    if (!m.usable || (!placement && boneBase + m.bones > totalPoses)) return;
    thread_local std::vector<Bone> bones;
    thread_local std::vector<V3> posed;
    thread_local std::vector<char> okay;
    thread_local std::vector<std::uint32_t> turned;
    Pose root = at<Pose>(poses, boneBase * 32);
    float scale = 1.0f;
    if (placement) {
        const auto& q = placement->rotation;
        const auto& o = placement->origin;
        root = {{q.x, q.y, q.z}, q.w, {o.x, o.y, o.z}, 1.0f};
        scale = placement->scale;
        bones.assign(1, {rotate(root, {scale, 0, 0}, false),
                         rotate(root, {0, scale, 0}, false),
                         rotate(root, {0, 0, scale}, false), root.t, true, true});
    } else {
        bonesOf(m, poses, boneBase, object, bones);
    }
    const float envelope = std::max(118.0f, 2.0f * scale * m.reach + 32.0f);   // a person's 118 units, or the model's own size
    for (const auto& s : m.surfaces) {
        const unsigned vc = static_cast<unsigned>(s.rest.size());
        // a weapon's camo (or any surface the game draws with an image or material swapped): its colour maps are not what the game shows
        const bool gameColour = overrides && !overrides->empty() && SceneOverrides::ChangesSurface(*overrides, modelIndex, s.material, s.images);
        posed.resize(vc); okay.assign(vc, 1); turned.resize(vc);
        for (unsigned v = 0; v < vc; ++v) {
            const V3 o = s.rest[v], on = s.normals[v]; V3 p{0, 0, 0}, nrm{0, 0, 0};
            for (const auto& w : s.weights[v]) {
                if (w.value <= 0) continue;
                const Bone& b = bones[w.bone];
                if (!b.ok) { okay[v] = 0; break; }
                p.x += (b.x.x * o.x + b.y.x * o.y + b.z.x * o.z + b.t.x) * w.value;
                p.y += (b.x.y * o.x + b.y.y * o.y + b.z.y * o.z + b.t.y) * w.value;
                p.z += (b.x.z * o.x + b.y.z * o.y + b.z.z * o.z + b.t.z) * w.value;
                nrm = nrm + (b.x * on.x + b.y * on.y + b.z * on.z) * w.value;
            }
            {   const float length = std::sqrt(dot(nrm, nrm)); if (length > 1e-6f) nrm = nrm * (1.0f / length);
                auto bits = [](float c) { return static_cast<std::uint32_t>(std::clamp(c * 511.5f + 512.0f, 0.0f, 1023.0f)); };
                turned[v] = bits(nrm.x) | (bits(nrm.y) << 10) | (bits(nrm.z) << 20); }
            // Uncalculated animation slots can hold old world positions: reject anything far outside a plausible model envelope.
            if (!finite3(p) || dot(p - root.t, p - root.t) > envelope * envelope) okay[v] = 0;
            posed[v] = p;
        }
        auto stretched = [&](unsigned a, unsigned b) { const V3 oe = s.rest[a] - s.rest[b], ne = posed[a] - posed[b]; const float limit = 5.0f + 2.0f * scale * std::sqrt(dot(oe, oe)); return dot(ne, ne) > limit * limit; };
        const std::size_t start = out.size();
        out.resize(start + s.indices.size() * 3);
        float* to = out.data() + start;
        std::size_t runStart = frame.vertices.size(); int runSlot = s.slot;
        // one draw per run of triangles with the same settings: a picked or changed piece is drawn on its own
        auto closeRun = [&](std::size_t end) {
            if (end > runStart) frame.draws.push_back({s.colour, s.spec, s.bump, s.rule, static_cast<std::uint32_t>(runStart), static_cast<std::uint32_t>(end - runStart), s.occlusion, s.kind, runSlot, s.nativePane, s.overlay, s.overlayCut, gameColour});
        };
        for (std::size_t t = 0; t + 2 < s.indices.size(); t += 3) {
            const unsigned a = s.indices[t], b = s.indices[t + 1], c = s.indices[t + 2];
            if (a >= vc || b >= vc || c >= vc || !okay[a] || !okay[b] || !okay[c] || stretched(a, b) || stretched(b, c) || stretched(c, a)) continue;
            std::memcpy(to, &posed[a], 12); std::memcpy(to + 3, &posed[b], 12); std::memcpy(to + 6, &posed[c], 12); to += 9;
            const std::uint32_t piece = s.piece[t / 3];
            const int own = piece < rtActorPieceSlots.size() ? rtActorPieceSlots[piece] : 0, slot = own ? own : s.slot;
            if (slot != runSlot) { closeRun(frame.vertices.size()); runStart = frame.vertices.size(); runSlot = slot; }
            frame.pieces.push_back(piece);
            for (const unsigned v : {a, b, c}) {
                frame.vertices.push_back({{posed[v].x, posed[v].y, posed[v].z}, {s.uv[v][0], s.uv[v][1]}, turned[v]});
                frame.colours.push_back(s.tint.size() == vc ? s.tint[v] : 0xff303030u);
            }
        }
        out.resize(static_cast<std::size_t>(to - out.data()));
        closeRun(frame.vertices.size());
    }
}

struct Job {
    std::vector<std::pair<ModelCache*, unsigned>> parts;   // the object's models in order, each with its number of bones
    std::vector<u8> object, poses;
    RtActorFrame frame;
    std::optional<D3D11::RigidScenePlacement> rigid;
    bool priority = true;   // a person: kept ahead of the map's props when the frame's room runs out
    std::vector<SceneOverrides::Override> overrides;   // the camo the game puts on its models (empty: none, or the setting is off)
};

// Captures players, bodies and the editor's actors from the objects the game handed to its renderer for this frame
// (D3D11::NoteSceneObject): their bones are the ones being drawn. (The game's entity table was read before: it misses
// the editor's actors, and holds stale bones for entities that are not drawn.)
// The bones are copies made on the game's thread between two frames (D3D11::SealSceneObjects): read here, during the
// frame's drawing, they were being rewritten for the next one, and actors flickered or lost parts.
// False (and 'out' untouched) when no new frame was sealed since the last call.
inline bool captureAll(RtActorFrame& out, std::size_t maxFloats) {
    const auto sealed = D3D11::TakeSceneObjects();
    if (!sealed) return false;
    const auto& objects = *sealed;
    out.clear();
    static std::vector<Job> jobs;   // kept between frames: their buffers need not be made again
    struct ModelFlags { bool character = false, staticVehicle = false; };   // per model pointer, from its name
    static std::map<u32, ModelFlags> flags;
    std::size_t count = 0;
    const bool camoFromGame = rtSettings.camoFromGame;   // (read once: the workers below must not)
    u32 newest = 0;   // the skeletons' frame stamp (0x50)
    for (const auto& noted : objects) newest = std::max(newest, at<u32>(noted.header, 0x50));
    for (const auto& noted : objects) {
        if (noted.rigid) {
            auto& model = modelFor(static_cast<u32>(reinterpret_cast<std::uintptr_t>(noted.object)), true);
            if (!model.usable) continue;
            tintModel(model);
            if (count == jobs.size()) jobs.emplace_back();
            auto& job = jobs[count++];
            job.parts.assign(1, {&model, 0});
            job.rigid = noted.rigid;
            job.priority = false;
            job.overrides.clear();
            continue;
        }
        if (noted.kind == 2) continue;
        // 1023 is the first-person view model (hands and gun). It is shaded in its own pass (psViewmodel) and is posed
        // for its own field of view at the camera, so as world geometry it showed up in some frames in the free camera
        // as black spikes, a doubled actor and big shadows around the camera. It holds a character model (the hands),
        // which is why the test below let it in.
        if (noted.entity == 1023) continue;
        // An object the game draws for a map entity: a vehicle, a scripted prop, a door. Its stamp may be old when nothing
        // moves it; its pose is still the one drawn. (Players and actors need a fresh pose. 1023 is the first-person view
        // model, and 1024 and up are fxanim markers, not map entities.)
        const bool mapEntity = noted.kind == 0 && noted.entity >= 18 && noted.entity < 1023;
        if (!mapEntity && newest - at<u32>(noted.header, 0x50) > 2) continue;
        if (count == jobs.size()) jobs.emplace_back();
        Job& job = jobs[count];
        if (noted.header.size() != 0x7c) continue;
        job.object = noted.header;
        const unsigned modelCount = job.object[9], totalPoses = job.object[10];
        if (!modelCount || modelCount > 32 || !totalPoses || totalPoses > 254) continue;
        std::vector<u8> pointers; if (!rdBytes(at<u32>(job.object, 0x78), modelCount * 4, pointers)) continue;
        bool hasCharacter = false, staticVehicle = false;
        for (unsigned m = 0; m < modelCount; ++m) {
            const u32 model = at<u32>(pointers, m * 4); if (!model) continue;
            auto known = flags.find(model);
            if (known == flags.end()) {
                u32 namePtr = 0; rd(model, namePtr); const std::string name = cstr(namePtr);
                known = flags.emplace(model, ModelFlags{name.starts_with("c_"), name.starts_with("veh_t6_civ_")}).first;
                LOG_INFO("T6 drawn object model: {} (entity {}, kind {}){}{}", name, noted.entity, noted.kind,
                         known->second.character ? ": a character" : "",
                         mapEntity && !known->second.staticVehicle ? ": a map prop, captured every frame" : "");
            }
            hasCharacter = hasCharacter || known->second.character;
            staticVehicle = staticVehicle || known->second.staticVehicle;
        }
        // Players and the editor's actors are captured as before: the Person pass, entities 0..17, and any object holding a
        // character model (the first-person hands). A map entity's object is captured whatever it is, so a car that is
        // driven or blown up follows its live pose and model. The map's civilian display cars are already in the static
        // scene (Lights.cpp FindVehicles), so they are left to it.
        const bool player = noted.kind == 1 || (noted.entity >= 0 && noted.entity < 18);
        if (!(player || mapEntity || hasCharacter) || (mapEntity && staticVehicle)) continue;
        job.parts.clear(); bool whole = true, any = false;
        for (unsigned m = 0; m < modelCount; ++m) {
            const u32 model = at<u32>(pointers, m * 4); u8 bones = 0;
            if (!model || !rd(model + 4, bones)) { whole = false; break; }
            auto& cached = modelFor(model); any = any || cached.usable; tintModel(cached);
            job.parts.emplace_back(&cached, bones);
        }
        if (!whole || !any) continue;
        if (noted.poses.size() != totalPoses * 32) continue;
        job.poses = noted.poses;
        if (const auto id = at<u16>(job.object, 4); id && job.object[8] >= 21) {   // script-driven duplicate bones follow their source bone
            u32 scriptBase = 0; rd(0x02C22AA4, scriptBase);
            std::vector<u8> dup;
            if (scriptBase && rdBytes(scriptBase + 24u * id + 4, job.object[8], dup))
                for (unsigned i = 20; i + 1 < dup.size() && dup[i]; i += 2) {
                    const unsigned dst = dup[i] - 1u, src = dup[i + 1] - 1u;
                    if (dst >= totalPoses || src >= totalPoses || dst == src) continue;
                    const Pose parent = at<Pose>(job.poses, src * 32);
                    if (valid(parent)) std::memcpy(job.poses.data() + dst * 32, &parent, sizeof(parent));
                }
        }
        job.rigid.reset();
        job.priority = !mapEntity;   // people first: a map full of props must not push the players out of the frame's room
        if (camoFromGame) job.overrides = noted.overrides; else job.overrides.clear();
        ++count;
    }
    std::stable_sort(jobs.begin(), jobs.begin() + count, [](const Job& a, const Job& b) { return a.priority > b.priority; });
    RtActorUpdatePieces();
    std::for_each(std::execution::par, jobs.begin(), jobs.begin() + count, [](Job& job) {
        job.frame.clear();
        if (job.rigid) {
            skin(*job.parts.front().first, {}, 0, 0, {}, job.frame, &*job.rigid);
            return;
        }
        const unsigned totalPoses = job.object[10];
        unsigned boneBase = 0, modelIndex = 0;
        for (const auto& [model, bones] : job.parts) {
            if (model->usable) skin(*model, job.poses, boneBase, totalPoses, job.object, job.frame, nullptr, &job.overrides, modelIndex);
            boneBase += bones; ++modelIndex;
        }
    });
    for (std::size_t i = 0; i < count; ++i) {
        const auto& frame = jobs[i].frame;
        if (frame.positions.empty()) continue;
        if (out.positions.size() + frame.positions.size() > maxFloats) continue;   // no room: this one is left out
        const auto base = static_cast<std::uint32_t>(out.vertices.size());
        out.positions.insert(out.positions.end(), frame.positions.begin(), frame.positions.end());
        out.vertices.insert(out.vertices.end(), frame.vertices.begin(), frame.vertices.end());
        out.colours.insert(out.colours.end(), frame.colours.begin(), frame.colours.end());
        out.pieces.insert(out.pieces.end(), frame.pieces.begin(), frame.pieces.end());
        for (auto draw : frame.draws) { draw.first += base; out.draws.push_back(draw); }
        ++out.actors;
    }
    return true;
}
}  // namespace RtActors

// The game's first-person (view) and third-person (world) model of every weapon in memory, side by side in the log: bones,
// surfaces, vertices and triangles of the most detailed level, and the largest colour map. Request "weapon_report".
// Offsets: the weapon table 0x324CD88 (256 WeaponVariantDef pointers), the variant's WeaponDef at +8, its gunXModel (view
// models, 16 alternates) at +0x4 and worldModel at +0x394 (OpenAssetTools T6_Assets.h, the same as Props.cpp).
namespace RtActors {
inline std::string ModelSummary(u32 model) {
    std::vector<u8> m; if (!rdBytes(model, 0x30, m)) return "unreadable";
    const std::string name = cstr(at<u32>(m, 0));
    const unsigned bones = m[4], count = at<u16>(m, 0x2c), first = at<u16>(m, 0x2e);
    std::vector<u8> surfaces, materials;
    if (!count || !rdBytes(at<u32>(m, 0x20), (first + count) * 80, surfaces) || !rdBytes(at<u32>(m, 0x24), (first + count) * 4, materials))
        return std::format("{} (bones {}, no surfaces read)", name, bones);
    unsigned verts = 0, tris = 0, packed = 0, largest = 0;
    for (unsigned s = first; s < first + count; ++s) {
        const unsigned flags = at<u16>(surfaces, s * 80 + 2);
        verts += at<u16>(surfaces, s * 80 + 4); tris += at<u16>(surfaces, s * 80 + 6); if (flags & 1) ++packed;
        if (auto* colour = textureOf(at<u32>(materials, s * 4), 2)) {
            ID3D11Resource* resource = nullptr; colour->GetResource(&resource);
            if (ID3D11Texture2D* texture = nullptr; resource && SUCCEEDED(resource->QueryInterface(IID_PPV_ARGS(&texture)))) {
                D3D11_TEXTURE2D_DESC d{}; texture->GetDesc(&d); largest = std::max(largest, static_cast<unsigned>(d.Width)); texture->Release();
            }
            SafeRelease(resource); colour->Release();
        }
    }
    return std::format("{} (bones {}, surfaces {}, vertices {}, triangles {}, colour map up to {} px{})", name, bones, count, verts, tris, largest,
                       packed ? std::format(", {} packed surfaces", packed) : std::string());
}
inline void WeaponReport() {
    std::set<std::pair<u32, u32>> seen; unsigned shown = 0;
    for (u32 number = 1; number < 256; ++number) {
        u32 variant = 0, def = 0, views = 0, worlds = 0, view = 0, world = 0;
        if (!rd(0x324CD88u + number * 4, variant) || !variant || !rd(variant + 8, def) || !def) continue;
        if (!rd(def + 0x4, views) || !rd(def + 0x394, worlds)) continue;
        if (views) rd(views, view);
        if (worlds) rd(worlds, world);
        if (!view && !world) continue;
        if (!seen.insert({view, world}).second) continue;
        ++shown;
        LOG_INFO("Weapon {}: first person {} | third person {}", number, view ? ModelSummary(view) : std::string("none"),
                 world ? ModelSummary(world) : std::string("none"));
    }
    LOG_INFO("Weapon report: {} weapons with distinct models", shown);
}
}  // namespace RtActors