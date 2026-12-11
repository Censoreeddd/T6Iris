#pragma once
#include <string>

// The weather pass's pixel shader as it was before the sky of clouds, the lightning's bolt and the embers' heat (the
// version of the Preferences patch, v671), kept so that if the graphics driver's compiler will not take the new shader
// (WeatherShader.hpp) the weather still draws, in its plainer way. Its constant buffer is the start of the new one's, which
// the pass fills whole. Not edited: when the new shader has proved itself in the game this goes.
namespace IWXMVM::D3D11::WeatherShader
{
    inline constexpr const char* LEGACY_PIECES[] = {
R"(cbuffer Weather : register(b0)
{
    float3 forward; float tanX;
    float3 left; float tanY;
    float3 up; float zNear;
    float2 pixel; float depthMode; float time;
    float4 bandOrigin[3];  // where the camera is in this band's cells, once the whole cells are taken off (0 to 1 each)
    int4 bandBase[3];      // the whole cells that were taken off
    float4 bandInfo[3];    // the cell's size, where along the view it is looked for from and to, how likely a cell has a particle
    float4 bandFade[3];    // the distances it fades in over and fades out over
    float4 bandShape[3];   // its radius and the length of its streak, in the game's units
    float4 particle;       // radius, length of the streak, how far it sways, opacity
    float4 motion;         // the way it moves (a unit vector), how fast
    float4 tint;           // colour, how much it glows of its own
    float4 mist;           // colour, density
    float4 grade;          // overcast, shelter, 1 for a streak and 0 for a round one, the dimmest a particle is of its brightest
    float4 cover;          // how high above a particle to look for a roof, how much a particle is kept as bright as what is behind it
    float4 camPos;         // where the camera is
    float4 flash;          // lightning: how bright the flash is now (0 for none)
    float4 flashColor;     // its colour
    float4 bolt;           // the bolt: which way round it is (radians), a number its shape comes of, how bright it is
    float4 ground;         // the ground: how wet, how much of it is puddles, how many splashes, how much it is covered
    float4 coverColor;     // what covers it
    float4 wetTint;        // what the wet ground and the puddles show: the sky's colour
    float4 peopleInfo;     // how many people there are (up to 16)
    float4 people[16];     // the middle of each
};
Texture2D frame : register(t0);
Texture2D<float> depthBuffer : register(t1);
SamplerState pointSampler : register(s0);
struct VS_OUTPUT { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };
VS_OUTPUT vs(uint id : SV_VertexID)
{
    VS_OUTPUT output;
    output.uv = float2((id << 1) & 2, id & 2);
    output.pos = float4(output.uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
    return output;
}
// how far along the view a pixel's surface is (a big number for the sky)
float sceneDepth(float2 uv)
{
    float z = depthBuffer.SampleLevel(pointSampler, saturate(uv), 0);
    if (z >= 1.0f || z <= 0.0f)
        return 1000000.0f;
    return depthMode > 1.5f ? zNear / z : zNear / max(1.0f - z, 0.000001f);
}
float3 rayOf(float2 uv)
{
    return forward - (uv.x * 2.0f - 1.0f) * tanX * left + (1.0f - uv.y * 2.0f) * tanY * up;
}
uint4 pcg4d(uint4 v)
{
    v = v * 1664525u + 1013904223u;
    v.x += v.y * v.w; v.y += v.z * v.x; v.z += v.x * v.y; v.w += v.y * v.z;
    v ^= v >> 16u;
    v.x += v.y * v.w; v.y += v.z * v.x; v.z += v.x * v.y; v.w += v.y * v.z;
    return v;
}
float4 unit4(uint4 h)
{
    return float4(h >> 8u) * (1.0f / 16777216.0f);
}
// how much of the picture's light the air has: a few spots of it spread wide, so a dark night's rain is dim and a bright
// day's bright
float airLight(float2 uv)
{
    float sum = 0.0f;
    [unroll] for (int j = 0; j < 3; ++j)
    {
        [unroll] for (int i = 0; i < 3; ++i)
        {
            float3 c = frame.SampleLevel(pointSampler, saturate(float2(0.2f + 0.3f * i, 0.2f + 0.3f * j)), 0).rgb;
            sum += dot(c, float3(0.299f, 0.587f, 0.114f));
        }
    }
    return sum / 9.0f;
}
// whether there is a roof over a place (a point from the camera): a surface nearer than the point a little above it, on
// the picture; 0 for open, 1 for covered
float coveredAt(float3 rel)
{
    float covered = 0.0f;
    [unroll] for (int k = 1; k <= 2; ++k)
    {
        float3 q = rel + float3(0.0f, 0.0f, cover.x * k);
        float along = dot(q, forward);
        if (along > zNear)
        {
            float2 uv = float2(0.5f - 0.5f * dot(q, left) / (along * tanX), 0.5f - 0.5f * dot(q, up) / (along * tanY));
            if (uv.x > 0.0f && uv.x < 1.0f && uv.y > 0.0f && uv.y < 1.0f)
                covered = max(covered, smoothstep(0.0f, 60.0f, along - sceneDepth(uv)));
        }
    }
    return covered;
}
float sq(float x) { return x * x; }
float hash21(int2 c, uint salt)
{
    return (float)(pcg4d(uint4((uint)c.x, (uint)c.y, salt, 77u)).x >> 8u) * (1.0f / 16777216.0f);
}
float valueNoise(float2 p)
{
    int2 c = (int2)floor(p);
    float2 f = p - floor(p);
    f = f * f * (3.0f - 2.0f * f);
    float a = hash21(c, 1u);
    float b = hash21(c + int2(1, 0), 1u);
    float d = hash21(c + int2(0, 1), 1u);
    float e = hash21(c + int2(1, 1), 1u);
    return lerp(lerp(a, b, f.x), lerp(d, e, f.x), f.y);
}
float fbm2(float2 p)
{
    return valueNoise(p) * 0.65f + valueNoise(p * 2.31f + 5.7f) * 0.35f;
}
// which way the surface at a pixel faces (a unit vector, towards the camera's side of it), from the depth round it: the
// nearer of each pair of neighbours, so an edge isn't read as a slope. w: 0 when the neighbours don't make a surface
float4 surfaceAt(float2 uv, float3 dir, float t)
{
    float2 px = pixel * 2.0f;
    float tR = sceneDepth(uv + float2(px.x, 0.0f));
    float tL = sceneDepth(uv - float2(px.x, 0.0f));
    float tD = sceneDepth(uv + float2(0.0f, px.y));
    float tU = sceneDepth(uv - float2(0.0f, px.y));
    float3 p = dir * t;
    bool right = abs(tR - t) < abs(t - tL);
    bool down = abs(tD - t) < abs(t - tU);
    float3 dx = right ? rayOf(uv + float2(px.x, 0.0f)) * tR - p : p - rayOf(uv - float2(px.x, 0.0f)) * tL;
    float3 dy = down ? rayOf(uv + float2(0.0f, px.y)) * tD - p : p - rayOf(uv - float2(0.0f, px.y)) * tU;
    float3 n = cross(dx, dy);
    float len = length(n);
    float steep = max(length(dx), length(dy));
    float valid = (len > 0.000001f && steep < t * 0.35f) ? 1.0f : 0.0f;
    n = len > 0.000001f ? n / len : float3(0.0f, 0.0f, 1.0f);
    n = dot(n, dir) > 0.0f ? -n : n;
    return float4(n, valid);
}
// the rings that rain makes on wet ground (xy: where on the ground, in the game's units): each cell of the ground has
// one drop at a time, a ring spreading from where it fell and fading, a bright spot where it hit
float ripples(float2 xy, float footprint)
{
    float2 g = xy / 36.0f;
    int2 c = (int2)floor(g);
    float sum = 0.0f;
    float w = max(0.7f, footprint * 1.3f);
    [unroll] for (int j = -1; j <= 1; ++j)
    {
        [unroll] for (int i = -1; i <= 1; ++i)
        {
            int2 cc = c + int2(i, j);
            float4 r0 = unit4(pcg4d(uint4((uint)cc.x, (uint)cc.y, 101u, 3u)));
            float period = lerp(0.6f, 1.4f, r0.w);
            float tt = time / period + r0.x * 13.0f;
            float cycle = floor(tt);
            float life = tt - cycle;
            float4 r1 = unit4(pcg4d(uint4((uint)cc.x, (uint)cc.y, (uint)(int)cycle, 9u)));
            if (r1.z < ground.z)
            {
                float2 centre = (float2(cc) + 0.15f + 0.7f * r1.xy) * 36.0f;
                float d = length(xy - centre);
                float radius = life * 11.0f * lerp(0.7f, 1.2f, r1.w);
                float fading = (1.0f - life) * (1.0f - life);
                float keep = min(1.0f, 1.2f / w);
                float ring = exp(-sq((d - radius) / w)) * fading * keep;
                float inner = exp(-sq((d - radius * 0.6f) / w)) * fading * keep * 0.5f;
                float hit = exp(-(d * d) / (w * w * 1.5f)) * smoothstep(0.1f, 0.0f, life) * keep;
                sum += ring + inner + hit * 1.3f;
            }
        }
    }
    return sum;
}
// how much of the place is a person's (0 to 1): a tall round space about each one's middle, from their boots to over
// their heads, the ground at their feet below it
float peopleAt(float3 world)
{
    float held = 0.0f;
    int n = (int)peopleInfo.x;
    [loop] for (int i = 0; i < n; ++i)
    {
        float3 d = world - people[i].xyz;
        float side = 1.0f - smoothstep(38.0f, 46.0f, length(d.xy));
        float height = smoothstep(-34.0f, -26.0f, d.z) * (1.0f - smoothstep(60.0f, 75.0f, d.z));
        held = max(held, side * height);
    }
    return held;
}
// the ground: rain's rings, the wet look and its puddles, and what covers it (snow, ash, sand); on what faces up, in the
// open, near enough to read
float3 groundOf(float3 color, float2 uv, float3 dir, float t, float ambient, float light)
{
    // (not at the camera's own hands and gun, whose faces it would take as patches, nor on the people in the scene)
    float fade = (1.0f - smoothstep(2200.0f, 3600.0f, t)) * smoothstep(30.0f, 70.0f, t);
    if (fade <= 0.0f)
        return color;
    fade *= 1.0f - peopleAt(camPos.xyz + dir * t);
    if (fade <= 0.0f)
        return color;
    float4 surface = surfaceAt(uv, dir, t);
    float3 n = surface.xyz;
    float up = smoothstep(0.62f, 0.88f, n.z) * fade * surface.w;
    if (up <= 0.0f)
        return color;
    float3 rel = dir * t;
    float2 xy = camPos.xy + rel.xy;
    if (grade.y > 0.0f)
        up *= 1.0f - grade.y * coveredAt(rel);
    if (up <= 0.0f)
        return color;
    float3 view = normalize(dir);
    float fres = 0.06f + 0.94f * pow(1.0f - saturate(dot(n, -view)), 4.0f);
    if (ground.x > 0.0f || ground.y > 0.0f)
    {
        float wet = ground.x * up;
        float field = fbm2(xy / 110.0f + 17.0f);
        float puddle = smoothstep(0.62f - 0.30f * ground.y, 0.72f - 0.25f * ground.y, field) * ground.y * up;
        color *= 1.0f - 0.3f * wet;
        float3 sky = wetTint.rgb * ambient;
        color = lerp(color, color * 0.6f + sky * (0.35f + 0.9f * fres), puddle * 0.85f);
        color += sky * fres * 0.25f * wet * (1.0f - puddle);
        if (ground.z > 0.0f)
        {
            float closeBy = 1.0f - smoothstep(900.0f, 2200.0f, t);
            float footprint = t * pixel.y * 2.0f * tanY / max(n.z, 0.35f);
            float rings = ripples(xy, footprint) * closeBy;
            color += sky * rings * (0.12f * wet + 0.7f * puddle) * (0.5f + fres);
        }
    }
    if (ground.w > 0.0f)
    {
        float shape = fbm2(xy / 38.0f);
        float x = ground.w * 1.25f + (shape - 0.5f) * 0.8f;
        float m = smoothstep(0.35f, 0.65f, x) * smoothstep(0.5f, 0.85f, n.z) * fade;
        if (grade.y > 0.0f)
            m *= 1.0f - grade.y * coveredAt(rel);
        float3 lit = coverColor.rgb * lerp(0.5f, 1.05f, light);
        float grey = dot(color, float3(0.299f, 0.587f, 0.114f));
        color = lerp(color, lit * (0.88f + 0.12f * saturate(grey * 2.0f)), m * 0.92f);
    }
    return color;
}
// the lightning's bolt, seen in the sky: a jagged line from high to low, a branch from its middle and a glow round both
float boltOf(float3 dir)
{
    float3 v = normalize(dir);
    float az = atan2(v.y, v.x);
    float el = asin(clamp(v.z, -1.0f, 1.0f));
    float da = az - bolt.x;
    da = da - 6.2831853f * floor((da + 3.1415927f) / 6.2831853f);
    float y = saturate((el - 0.03f) / 0.85f);
    float seed = bolt.y;
    float jag = (valueNoise(float2(y * 7.0f + seed, 3.0f)) - 0.5f) * 0.07f +
                (valueNoise(float2(y * 21.0f + seed * 2.0f, 9.0f)) - 0.5f) * 0.02f +
                (valueNoise(float2(y * 57.0f + seed * 3.0f, 5.0f)) - 0.5f) * 0.006f;
    float across = da * cos(el) - jag;
    float inside = smoothstep(0.0f, 0.04f, el - 0.03f) * (1.0f - smoothstep(0.8f, 0.9f, el));
    float core = exp(-sq(across / 0.0024f)) + 0.25f * exp(-sq(across / 0.022f));
    // (a branch leaving the middle of it, down to one side)
    float yb = saturate((y - 0.45f) / 0.55f);
    float side = (bolt.y > 0.5f ? 1.0f : -1.0f);
    float jagB = (valueNoise(float2(yb * 11.0f + seed * 5.0f, 2.0f)) - 0.5f) * 0.03f;
    float acrossB = da * cos(el) - jag - side * yb * 0.2f + jagB;
    float branchLine = (y > 0.45f ? 1.0f : 0.0f) * exp(-sq(acrossB / 0.0018f)) * (1.0f - yb) * 0.7f;
    return (core + branchLine) * inside;
}
)",
R"(// One size of cells: each is a place a particle may be, from the whole cell's number, and the ray is walked through the
// cells from where this band starts to where it ends or the surface is. acc: the picture covered (x), the brightness of
// what covers it times that (y) and what covers it added up (z)
void walk(int band, float3 dir, float sceneT, inout float3 acc)
{
    float size = bandInfo[band].x;
    float nearT = bandInfo[band].y;
    float farT = min(bandInfo[band].z, sceneT + size);
    if (farT <= nearT)
        return;
    float chance = bandInfo[band].w;
    if (chance <= 0.0f)
        return;
    float3 origin = bandOrigin[band].xyz;
    float3 d = dir / size;
    float3 p = origin + d * nearT;
    int3 cell = (int3)floor(p);
    int3 stepDir = int3(d.x >= 0.0f ? 1 : -1, d.y >= 0.0f ? 1 : -1, d.z >= 0.0f ? 1 : -1);
    float3 inv = 1.0f / max(abs(d), 0.000001f);
    float3 gap = float3(d.x >= 0.0f ? (cell.x + 1.0f - p.x) : (p.x - cell.x), d.y >= 0.0f ? (cell.y + 1.0f - p.y) : (p.y - cell.y),
                        d.z >= 0.0f ? (cell.z + 1.0f - p.z) : (p.z - cell.z));
    float3 reach = nearT + gap * inv;
    float pixelSize = pixel.y * 2.0f * tanY;
    float baseRadius = bandShape[band].x;
    float streak = bandShape[band].y;
    float sway = particle.z;
    float3 heading = motion.xyz;
    float fadeIn = bandFade[band].x, fadeInEnd = bandFade[band].y, fadeOut = bandFade[band].z, fadeOutEnd = bandFade[band].w;
    [loop] for (int i = 0; i < 28; ++i)
    {
        uint4 h = pcg4d(uint4((uint)(cell.x + bandBase[band].x), (uint)(cell.y + bandBase[band].y),
                              (uint)(cell.z + bandBase[band].z), (uint)(band + 1)));
        float4 r = unit4(h);
        if (r.w < chance)
        {
            float4 r2 = unit4(pcg4d(h));
            float radius = baseRadius * lerp(0.6f, 1.5f, r2.x) / size;
            float tailLength = streak * lerp(0.8f, 1.2f, r2.y) / size;
            float3 tail = -heading * tailLength;
            float swayAmount = sway / size;
            float margin = radius * 1.6f + swayAmount;
            float3 low = margin + max(-tail, 0.0f);
            float3 high = 1.0f - margin - max(tail, 0.0f);
            float3 spot = lerp(low, max(high, low), r.xyz);
            spot = (high.x < low.x || high.y < low.y || high.z < low.z) ? 0.5f.xxx : spot;
            float2 wave = sin(time * float2(1.3f, 1.7f) * (0.6f + r2.y) + r2.zw * 6.2832f) * swayAmount;
            spot.x += wave.x;
            spot.y += wave.y;
            float3 w0 = origin - (float3(cell) + spot);
            float a = dot(d, d);
            float b = dot(d, tail);
            float c = dot(tail, tail);
            float dd = dot(d, w0);
            float e = dot(tail, w0);
            float denom = a * c - b * b;
            float u = denom > 0.000000001f ? saturate((a * e - b * dd) / denom) : 0.0f;
            float t = (b * u - dd) / a;
            float3 off = w0 + d * t - tail * u;
            float dist = length(off) * size;
            float rWorld = radius * size;
            float footprint = max(t, 1.0f) * pixelSize;
            float soft = max(rWorld, 0.5f * footprint);
            float edge = 1.0f - smoothstep(soft * 0.45f, soft * 1.25f, dist);
            float energy = min(1.0f, rWorld / soft);
            energy = grade.z > 0.5f ? energy : energy * energy;
            float taper = lerp(1.0f, 0.3f, u * grade.z);
            float seen = 1.0f - smoothstep(0.0f, max(rWorld * 2.0f, 2.0f), t - sceneT);
            float bandWeight = smoothstep(fadeIn, fadeInEnd, t) * (1.0f - smoothstep(fadeOut, fadeOutEnd, t));
            float close = smoothstep(8.0f, 70.0f, t);
            float alpha = edge * energy * taper * seen * bandWeight * close;
            if (alpha > 0.003f)
            {
                if (grade.y > 0.0f)
                    alpha *= 1.0f - grade.y * coveredAt(dir * t - off * size);
                float glint = lerp(grade.w, 1.0f, r2.w);
                acc.x = 1.0f - (1.0f - acc.x) * (1.0f - alpha);
                acc.y += alpha * glint;
                acc.z += alpha;
            }
        }
        float next = min(reach.x, min(reach.y, reach.z));
        if (next >= farT)
            break;
        if (reach.x <= next) { cell.x += stepDir.x; reach.x += inv.x; }
        else if (reach.y <= next) { cell.y += stepDir.y; reach.y += inv.y; }
        else { cell.z += stepDir.z; reach.z += inv.z; }
    }
}
float4 weather(VS_OUTPUT input) : SV_Target
{
    float4 source = frame.SampleLevel(pointSampler, input.uv, 0);
    float3 color = source.rgb;
    float3 dir = rayOf(input.uv);
    float sceneT = sceneDepth(input.uv);
    float light = saturate(airLight(input.uv) * 1.7f);
    float ambient = lerp(0.3f, 1.0f, light);
    // overcast: the colour drawn out and the light lowered
    float grey = dot(color, float3(0.299f, 0.587f, 0.114f));
    color = lerp(color, float3(grey, grey, grey) * float3(0.92f, 0.96f, 1.0f) * lerp(1.0f, 0.78f, grade.x), grade.x * 0.75f);
    // mist: the distance gone to a colour, the further the thicker
    if (mist.w > 0.0f)
    {
        float reachFar = sceneT > 100000.0f ? 2600.0f : min(sceneT, 7000.0f) * length(dir);
        float fogged = 1.0f - exp(-mist.w * 0.00045f * reachFar);
        color = lerp(color, mist.rgb * ambient, fogged);
    }
    // the ground, under the particles
    if (sceneT < 100000.0f && (ground.x > 0.0f || ground.y > 0.0f || ground.w > 0.0f))
        color = groundOf(color, input.uv, dir, sceneT, ambient, light);
    // the particles
    float3 acc = 0.0f.xxx;
    walk(0, dir, sceneT, acc);
    walk(1, dir, sceneT, acc);
    walk(2, dir, sceneT, acc);
    float shown = acc.x * particle.w;
    if (shown > 0.0f)
    {
        float glint = acc.y / max(acc.z, 0.0001f);
        float3 lit = tint.rgb * glint * lerp(ambient, 1.0f, tint.w);
        lit = lerp(lit, max(lit, color * 1.08f), cover.y);
        color = lerp(color, lit, shown * (1.0f - tint.w * 0.5f));
        color += lit * (shown * tint.w * 1.5f);
    }
    // lightning: the whole picture lit for a moment (the sky most), and the bolt in the sky where nothing stands in front
    if (flash.x > 0.0f)
    {
        float sky = sceneT > 100000.0f ? 1.0f : 0.0f;
        color = color * (1.0f + 1.1f * flash.x) + flashColor.rgb * flash.x * lerp(0.1f, 0.3f, sky);
    }
    if (bolt.z > 0.0f)
    {
        float visible = smoothstep(1500.0f, 4000.0f, sceneT);
        color += flashColor.rgb * boltOf(dir) * bolt.z * visible * 1.6f;
    }
    return float4(color, source.a);
}
)",
    };

    inline std::string LegacySource()
    {
        std::string source;
        for (const char* piece : LEGACY_PIECES)
            source += piece;
        return source;
    }
}  // namespace IWXMVM::D3D11::WeatherShader
