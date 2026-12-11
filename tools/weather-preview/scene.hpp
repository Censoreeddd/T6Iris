// A made-up scene for the weather preview: a street at ground level with buildings, lamp posts, a sky with a sun (or a
// night) and a far ridge, ray cast to a frame and a depth buffer as the game's pass would read them.
#pragma once
#include "hlsl_emu.hpp"
#include <algorithm>
#include <array>
#include <map>
#include <vector>

struct SceneCamera
{
    float3 pos{0.0f, 0.0f, 64.0f};
    float3 forward{1.0f, 0.0f, 0.0f}, left{0.0f, 1.0f, 0.0f}, up{0.0f, 0.0f, 1.0f};
    float tanX = 0.8f, tanY = 0.45f;
};

struct SceneLook
{
    float sunElevation = 28.0f;  // degrees; below 0 it is night
    float sunAzimuth = 15.0f;
    float3 skyHorizon{0.78f, 0.84f, 0.92f};
    float3 skyZenith{0.28f, 0.50f, 0.86f};
    float sunLight = 1.0f;
    float ambient = 0.42f;
    bool lamps = false;
    bool windowsLit = false;
    int kind = 0;  // 0: a narrow street between tall buildings, 1: a wide plaza with low buildings and a lot of sky
    bool person = false;  // a figure of flat faces (dark clothes, a pack, a rifle) standing on the ground, its feet at personAt
    float3 personAt{0.0f, 0.0f, 0.0f};
};

inline float sc_hash(int x, int y, int z = 0)
{
    unsigned h = unsigned(x) * 374761393u + unsigned(y) * 668265263u + unsigned(z) * 2147483647u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= h >> 16;
    return float(h & 0xFFFFFF) / 16777216.0f;
}
inline float sc_noise(float x, float y)
{
    int ix = int(std::floor(x)), iy = int(std::floor(y));
    float fx = x - ix, fy = y - iy;
    fx = fx * fx * (3 - 2 * fx);
    fy = fy * fy * (3 - 2 * fy);
    float a = sc_hash(ix, iy), b = sc_hash(ix + 1, iy), c = sc_hash(ix, iy + 1), d = sc_hash(ix + 1, iy + 1);
    return (a + (b - a) * fx) + ((c + (d - c) * fx) - (a + (b - a) * fx)) * fy;
}

struct SceneBox
{
    float3 lo, hi, color;
};

// a flat face of a low poly model
struct SceneTri
{
    float3 a, b, c, color;
};

inline float3 sc_cross(const float3& a, const float3& b)
{
    return float3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}

// a blob of flat faces, as a low poly model's body parts are: an icosahedron (20 faces; 80 with one split of each), its
// corners pushed in and out a little, stretched to the radii and turned by yaw (radians) about the vertical
inline void sc_blob(std::vector<SceneTri>& tris, const float3& centre, const float3& radii, int splits, int seed, const float3& color,
                    float yaw = 0.0f, float rough = 0.12f)
{
    const float g = 1.6180339887f;
    std::vector<float3> v = {{-1, g, 0}, {1, g, 0}, {-1, -g, 0}, {1, -g, 0}, {0, -1, g}, {0, 1, g},
                             {0, -1, -g}, {0, 1, -g}, {g, 0, -1}, {g, 0, 1}, {-g, 0, -1}, {-g, 0, 1}};
    for (auto& p : v)
        p = h_normalize(p);
    std::vector<std::array<int, 3>> f = {{0, 11, 5}, {0, 5, 1}, {0, 1, 7}, {0, 7, 10}, {0, 10, 11}, {1, 5, 9}, {5, 11, 4},
                                         {11, 10, 2}, {10, 7, 6}, {7, 1, 8}, {3, 9, 4}, {3, 4, 2}, {3, 2, 6}, {3, 6, 8},
                                         {3, 8, 9}, {4, 9, 5}, {2, 4, 11}, {6, 2, 10}, {8, 6, 7}, {9, 8, 1}};
    for (int s = 0; s < splits; ++s)
    {
        std::vector<std::array<int, 3>> next;
        std::map<std::pair<int, int>, int> mids;
        auto mid = [&](int a, int b) {
            const auto key = std::make_pair(std::min(a, b), std::max(a, b));
            auto it = mids.find(key);
            if (it != mids.end())
                return it->second;
            v.push_back(h_normalize((v[a] + v[b]) * 0.5f));
            return mids[key] = int(v.size()) - 1;
        };
        for (const auto& t : f)
        {
            const int ab = mid(t[0], t[1]), bc = mid(t[1], t[2]), ca = mid(t[2], t[0]);
            next.push_back({t[0], ab, ca});
            next.push_back({t[1], bc, ab});
            next.push_back({t[2], ca, bc});
            next.push_back({ab, bc, ca});
        }
        f = next;
    }
    std::vector<float3> world(v.size());
    const float cy = std::cos(yaw), sy = std::sin(yaw);
    for (size_t i = 0; i < v.size(); ++i)
    {
        const float k = 1.0f + rough * (2.0f * sc_hash(int(i), seed, 21) - 1.0f);
        const float3 p(v[i].x * radii.x * k, v[i].y * radii.y * k, v[i].z * radii.z * k);
        world[i] = centre + float3(p.x * cy - p.y * sy, p.x * sy + p.y * cy, p.z);
    }
    for (const auto& t : f)
        tris.push_back({world[t[0]], world[t[1]], world[t[2]], color});
}

struct Scene
{
    std::vector<float> frame;  // rgba
    std::vector<float> depth;  // the depth buffer's values (what the shader's sceneDepth reads)
    std::vector<float> linear; // the distance along the view of each pixel (1e9 for the sky)
    std::vector<float> normal; // xyz of each pixel's normal (0 for the sky)
    int w = 0, h = 0;
};

inline float3 SkyColor(const SceneLook& L, float3 d)
{
    d = h_normalize(d);
    const float e = std::asin(std::max(-1.0f, std::min(1.0f, d.z)));
    const float t = std::pow(std::max(0.0f, std::min(1.0f, e / 1.2f)), 0.55f);
    float3 c = h_lerp(L.skyHorizon, L.skyZenith, t);
    const float el = L.sunElevation * 3.14159265f / 180.0f, az = L.sunAzimuth * 3.14159265f / 180.0f;
    const float3 sun(std::cos(el) * std::cos(az), std::cos(el) * std::sin(az), std::sin(el));
    const float s = std::max(0.0f, h_dot(d, sun));
    if (L.sunElevation > -5.0f)
    {
        c = c + float3(1.0f, 0.85f, 0.6f) * (std::pow(s, 8.0f) * 0.25f + std::pow(s, 120.0f) * 0.6f);
        if (s > 0.99985f)
            c = float3(4.0f, 3.6f, 3.0f);
    }
    return c;
}

inline Scene RenderScene(const SceneCamera& cam, const SceneLook& L, int w, int h)
{
    Scene scene;
    scene.w = w;
    scene.h = h;
    scene.frame.assign(size_t(w) * h * 4, 0.0f);
    scene.depth.assign(size_t(w) * h, 0.0f);
    scene.linear.assign(size_t(w) * h, 1e9f);
    scene.normal.assign(size_t(w) * h * 3, 0.0f);
    // the street: buildings along both sides
    std::vector<SceneBox> boxes;
    if (L.kind == 1)
    {
        // a plaza: low blocks scattered at a distance, none near the camera
        for (int i = 0; i < 34; ++i)
        {
            const float ring = 1400.0f + 360.0f * i + sc_hash(i, 1) * 500.0f;
            const float ang = (sc_hash(i, 2) - 0.5f) * 2.6f;
            const float cx = ring * std::cos(ang), cy = ring * std::sin(ang);
            const float sx = 260.0f + sc_hash(i, 3) * 520.0f, sy = 260.0f + sc_hash(i, 4) * 520.0f;
            const float height = 160.0f + sc_hash(i, 5) * 520.0f;
            const float g = 0.34f + sc_hash(i, 6) * 0.22f;
            boxes.push_back({float3(cx, cy, 0.0f), float3(cx + sx, cy + sy, height),
                             float3(g * (0.9f + 0.3f * sc_hash(i, 7)), g * 0.9f, g * (0.8f + 0.2f * sc_hash(i, 8)))});
        }
        // two near blocks to either side
        boxes.push_back({float3(650.0f, 520.0f, 0.0f), float3(1050.0f, 900.0f, 260.0f), float3(0.42f, 0.38f, 0.34f)});
        boxes.push_back({float3(900.0f, -1000.0f, 0.0f), float3(1400.0f, -640.0f, 340.0f), float3(0.36f, 0.38f, 0.42f)});
    }
    else
    for (int side = -1; side <= 1; side += 2)
        for (int i = 0; i < 16; ++i)
        {
            const float x0 = 350.0f + i * 520.0f + sc_hash(i, side) * 60.0f;
            const float depth = 420.0f + sc_hash(i, side, 3) * 200.0f;
            const float height = 420.0f + sc_hash(i, side, 7) * 900.0f;
            const float g = 0.30f + sc_hash(i, side, 11) * 0.25f;
            const float3 color(g * (0.9f + 0.3f * sc_hash(i, side, 5)), g * 0.88f, g * (0.8f + 0.2f * sc_hash(i, side, 9)));
            if (side < 0)
                boxes.push_back({float3(x0, -380.0f - depth, 0.0f), float3(x0 + 470.0f, -380.0f, height), color});
            else
                boxes.push_back({float3(x0, 380.0f, 0.0f), float3(x0 + 470.0f, 380.0f + depth, height), color});
        }
    // a block across the end of the street
    if (L.kind == 0)
        boxes.push_back({float3(9000.0f, -2500.0f, 0.0f), float3(9800.0f, 2500.0f, 1600.0f), float3(0.34f, 0.32f, 0.30f)});
    // a person, as the game's depth has one: flat faces, each facing its own way (its pelvis is 36 units up, as the game's
    // people's are, and it faces +x)
    std::vector<SceneTri> tris;
    float3 figureAt(0.0f);
    if (L.person)
    {
        const float3 o = L.personAt;
        const float3 cloth(0.07f, 0.09f, 0.13f), vest(0.06f, 0.07f, 0.075f), gear(0.10f, 0.11f, 0.12f);
        auto at = [&](float x, float y, float z) { return float3(o.x + x, o.y + y, o.z + z); };
        auto box = [&](float x0, float y0, float z0, float x1, float y1, float z1, const float3& c) {
            boxes.push_back({float3(o.x + x0, o.y + y0, o.z + z0), float3(o.x + x1, o.y + y1, o.z + z1), c});
        };
        sc_blob(tris, at(0, 0, 63), float3(6.6f, 5.8f, 7.8f), 1, 1, cloth, 0.2f);        // head in its hood
        sc_blob(tris, at(-1, 0, 47), float3(8.5f, 12.5f, 13.5f), 1, 2, vest, 0.1f);      // chest
        sc_blob(tris, at(0, 0, 35), float3(7.5f, 10.5f, 6.5f), 1, 3, cloth, -0.1f);      // hips
        sc_blob(tris, at(0, 12.5f, 55), float3(6.5f, 6.5f, 5.5f), 0, 4, cloth, 0.4f);    // shoulders
        sc_blob(tris, at(0, -12.5f, 55), float3(6.5f, 6.5f, 5.5f), 0, 5, cloth, -0.3f);
        sc_blob(tris, at(4, 15.5f, 47), float3(4.5f, 4.5f, 10.0f), 0, 6, cloth, 0.2f);   // arms
        sc_blob(tris, at(8, -14.0f, 48), float3(10.0f, 4.5f, 4.5f), 0, 7, cloth, -0.2f);
        sc_blob(tris, at(0, 5.5f, 22), float3(5.5f, 5.5f, 13.0f), 1, 8, cloth, 0.3f);    // legs
        sc_blob(tris, at(0, -5.5f, 22), float3(5.5f, 5.5f, 13.0f), 1, 9, cloth, -0.2f);
        sc_blob(tris, at(2, 5.5f, 7), float3(5.5f, 5.0f, 8.5f), 0, 10, cloth, 0.1f);
        sc_blob(tris, at(2, -5.5f, 7), float3(5.5f, 5.0f, 8.5f), 0, 11, cloth, 0.5f);
        sc_blob(tris, at(-11, 0, 48), float3(7.5f, 9.5f, 12.0f), 0, 12, gear, 0.2f);     // pack
        box(6, 3, 46, 46, 6, 50, gear);                                                   // rifle, its muzzle well out of reach of the body
        figureAt = at(0, 0, 36);
    }
    const float el = L.sunElevation * 3.14159265f / 180.0f, az = L.sunAzimuth * 3.14159265f / 180.0f;
    const float3 sun(std::cos(el) * std::cos(az), std::cos(el) * std::sin(az), std::sin(el));
    const float zNear = 4.0f;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
        {
            const float u = (x + 0.5f) / w, v = (y + 0.5f) / h;
            // the shader's rayOf: forward - (u*2-1)*tanX*left + (1-2v)*tanY*up
            const float3 d = cam.forward - cam.left * ((u * 2.0f - 1.0f) * cam.tanX) + cam.up * ((1.0f - v * 2.0f) * cam.tanY);
            float bestT = 1e9f;
            float3 n(0.0f), albedo(0.0f), emissive(0.0f);
            bool sky = true;
            // the ground
            if (d.z < -1e-5f)
            {
                const float t = -cam.pos.z / d.z;
                if (t > 0 && t < bestT)
                {
                    bestT = t;
                    sky = false;
                    n = float3(0, 0, 1);
                    const float3 p = cam.pos + d * t;
                    const float ay = std::fabs(p.y);
                    float g;
                    if (L.kind == 1)
                    {
                        // paving: slabs with joints, worn and stained
                        g = 0.30f * (0.8f + 0.4f * sc_noise(p.x / 30.0f, p.y / 30.0f)) * (0.9f + 0.2f * sc_noise(p.x / 5.0f, p.y / 5.0f));
                        const float jx = std::fmod(std::fabs(p.x), 180.0f), jy = std::fmod(std::fabs(p.y), 180.0f);
                        if (jx < 3.0f || jy < 3.0f)
                            g *= 0.55f;
                        if (ay < 6.0f && std::fmod(std::fabs(p.x), 200.0f) < 110.0f)
                            g = 0.6f;
                    }
                    else
                    {
                        g = ay < 300 ? 0.10f : (ay < 420 ? 0.36f : 0.22f);
                        // a worn road: noise, a middle line, a kerb
                        g *= 0.85f + 0.3f * sc_noise(p.x / 14.0f, p.y / 14.0f);
                        if (ay < 8 && std::fmod(std::fabs(p.x), 160.0f) < 90.0f)
                            g = 0.55f;
                        if (std::fabs(ay - 300.0f) < 3.0f)
                            g = 0.5f;
                    }
                    albedo = float3(g, g * 0.98f, g * 0.95f);
                }
            }
            // the boxes
            for (const auto& b : boxes)
            {
                float t0 = 0.0f, t1 = 1e9f;
                int axis = -1;
                float sgn = 0;
                const float o[3] = {cam.pos.x, cam.pos.y, cam.pos.z};
                const float dd[3] = {d.x, d.y, d.z};
                const float lo[3] = {b.lo.x, b.lo.y, b.lo.z};
                const float hi[3] = {b.hi.x, b.hi.y, b.hi.z};
                bool miss = false;
                for (int a = 0; a < 3; ++a)
                {
                    if (std::fabs(dd[a]) < 1e-9f)
                    {
                        if (o[a] < lo[a] || o[a] > hi[a])
                            miss = true;
                        continue;
                    }
                    float ta = (lo[a] - o[a]) / dd[a], tb = (hi[a] - o[a]) / dd[a];
                    float s = -1.0f;
                    if (ta > tb)
                    {
                        std::swap(ta, tb);
                        s = 1.0f;
                    }
                    if (ta > t0)
                    {
                        t0 = ta;
                        axis = a;
                        sgn = s;
                    }
                    t1 = std::min(t1, tb);
                }
                if (miss || t0 > t1 || axis < 0 || t0 <= 0 || t0 >= bestT)
                    continue;
                bestT = t0;
                sky = false;
                float nn[3] = {0, 0, 0};
                nn[axis] = sgn;
                n = float3(nn[0], nn[1], nn[2]);
                const float3 p = cam.pos + d * t0;
                albedo = b.color;
                emissive = float3(0.0f);
                if (axis != 2)
                {
                    // windows: a grid, some lit at night
                    const float wx = (axis == 0 ? p.y : p.x) / 70.0f, wz = p.z / 90.0f;
                    const float fx = wx - std::floor(wx), fz = wz - std::floor(wz);
                    if (fx > 0.2f && fx < 0.8f && fz > 0.25f && fz < 0.75f && p.z > 60.0f)
                    {
                        albedo = albedo * 0.35f;
                        if (L.windowsLit && sc_hash(int(std::floor(wx)), int(std::floor(wz)), int(b.lo.x)) < 0.28f)
                            emissive = float3(1.0f, 0.78f, 0.45f) * 0.9f;
                    }
                }
            }
            // the figure's flat faces (only for the rays that pass near it)
            if (!tris.empty())
            {
                const float3 oc = cam.pos - figureAt;
                const float qb = h_dot(oc, d), qa = h_dot(d, d), qc = h_dot(oc, oc) - 56.0f * 56.0f;
                if (qb * qb - qa * qc > 0.0f)
                    for (size_t k = 0; k < tris.size(); ++k)
                    {
                        const auto& tri = tris[k];
                        const float3 e1 = tri.b - tri.a, e2 = tri.c - tri.a;
                        const float3 pv = sc_cross(d, e2);
                        const float det = h_dot(e1, pv);
                        if (std::fabs(det) < 1e-9f)
                            continue;
                        const float inv = 1.0f / det;
                        const float3 tv = cam.pos - tri.a;
                        const float bu = h_dot(tv, pv) * inv;
                        if (bu < 0.0f || bu > 1.0f)
                            continue;
                        const float3 qv = sc_cross(tv, e1);
                        const float bv = h_dot(d, qv) * inv;
                        if (bv < 0.0f || bu + bv > 1.0f)
                            continue;
                        const float tt = h_dot(e2, qv) * inv;
                        if (tt <= 0.0f || tt >= bestT)
                            continue;
                        bestT = tt;
                        sky = false;
                        float3 fn = h_normalize(sc_cross(e1, e2));
                        if (h_dot(fn, d) > 0.0f)
                            fn = -fn;
                        n = fn;
                        albedo = tri.color * (0.8f + 0.4f * sc_hash(int(k), 5, 17));
                        emissive = float3(0.0f);
                    }
            }
            float3 color;
            if (sky)
            {
                color = SkyColor(L, d);
                // a far ridge
                const float aziM = std::atan2(d.y, d.x);
                const float ridge = 0.025f + 0.05f * sc_noise(aziM * 6.0f, 1.0f) + 0.02f * sc_noise(aziM * 23.0f, 4.0f);
                const float eM = std::asin(std::max(-1.0f, std::min(1.0f, d.z / h_length(d))));
                if (eM < ridge)
                {
                    bestT = 30000.0f;
                    sky = false;
                    n = float3(-1.0f, 0.0f, 0.0f);
                    color = h_lerp(color, float3(0.22f, 0.27f, 0.34f), 0.7f);
                    albedo = float3(0.0f);
                    emissive = color;
                }
            }
            if (!sky)
            {
                const float3 p = cam.pos + d * bestT;
                float lit = 1.0f;
                if (bestT < 29000.0f && L.sunElevation > 0.0f)
                {
                    // a shadow: a ray towards the sun against the boxes
                    const float3 q = p + n * 0.5f;
                    for (const auto& b : boxes)
                    {
                        float t0 = 0.0f, t1 = 1e9f;
                        const float o[3] = {q.x, q.y, q.z};
                        const float dd[3] = {sun.x, sun.y, sun.z};
                        const float lo[3] = {b.lo.x, b.lo.y, b.lo.z};
                        const float hi[3] = {b.hi.x, b.hi.y, b.hi.z};
                        bool miss = false;
                        for (int a = 0; a < 3; ++a)
                        {
                            if (std::fabs(dd[a]) < 1e-9f)
                            {
                                if (o[a] < lo[a] || o[a] > hi[a])
                                    miss = true;
                                continue;
                            }
                            float ta = (lo[a] - o[a]) / dd[a], tb = (hi[a] - o[a]) / dd[a];
                            if (ta > tb)
                                std::swap(ta, tb);
                            t0 = std::max(t0, ta);
                            t1 = std::min(t1, tb);
                        }
                        if (!miss && t0 < t1 && t1 > 0.0f)
                        {
                            lit = 0.0f;
                            break;
                        }
                    }
                }
                const float diffuse = std::max(0.0f, h_dot(n, sun)) * (L.sunElevation > 0.0f ? lit : 0.0f) * L.sunLight;
                const float sky_amb = L.ambient * (0.65f + 0.35f * n.z);
                color = albedo * (diffuse + sky_amb) * float3(1.0f, 0.97f, 0.92f) + emissive;
                if (bestT > 29000.0f)
                    color = emissive;
            }
            const size_t i = size_t(y) * w + x;
            // lamp posts: a pole and a bright head, drawn over (with its own depth)
            scene.frame[i * 4 + 0] = color.x;
            scene.frame[i * 4 + 1] = color.y;
            scene.frame[i * 4 + 2] = color.z;
            scene.frame[i * 4 + 3] = 1.0f;
            scene.linear[i] = sky ? 1e9f : bestT;
            scene.depth[i] = sky ? 0.0f : zNear / std::max(bestT, zNear);
            scene.normal[i * 3 + 0] = n.x;
            scene.normal[i * 3 + 1] = n.y;
            scene.normal[i * 3 + 2] = n.z;
        }
    // lamp heads as bright discs with a soft halo, at the sidewalk (drawn after, as lights the frame already has)
    if (L.lamps)
        for (int side = -1; side <= 1; side += 2)
            for (int i = 0; i < 12; ++i)
            {
                const float3 head(300.0f + i * 700.0f, side * 335.0f, 300.0f);
                const float3 rel = head - cam.pos;
                const float along = h_dot(rel, cam.forward);
                if (along < 20.0f)
                    continue;
                const float u = 0.5f - 0.5f * h_dot(rel, cam.left) / (along * cam.tanX);
                const float v = 0.5f - 0.5f * h_dot(rel, cam.up) / (along * cam.tanY);
                const float cx = u * w, cy = v * h;
                const float radius = 14.0f / along * (h / (2.0f * cam.tanY));
                const int r = int(radius * 7.0f) + 2;
                for (int yy = int(cy) - r; yy <= int(cy) + r; ++yy)
                    for (int xx = int(cx) - r; xx <= int(cx) + r; ++xx)
                    {
                        if (xx < 0 || yy < 0 || xx >= w || yy >= h)
                            continue;
                        const size_t k = size_t(yy) * w + xx;
                        if (scene.linear[k] < along - 1.0f)
                            continue;
                        const float dd = std::sqrt((xx - cx) * (xx - cx) + (yy - cy) * (yy - cy));
                        const float core = std::exp(-(dd * dd) / (radius * radius * 0.8f)) * 2.2f;
                        const float halo = std::exp(-dd / (radius * 3.0f)) * 0.35f;
                        const float3 add = float3(1.0f, 0.86f, 0.6f) * (core + halo);
                        scene.frame[k * 4 + 0] += add.x;
                        scene.frame[k * 4 + 1] += add.y;
                        scene.frame[k * 4 + 2] += add.z;
                    }
            }
    for (auto& v : scene.frame)
        v = std::max(0.0f, std::min(1.0f, v));
    return scene;
}
