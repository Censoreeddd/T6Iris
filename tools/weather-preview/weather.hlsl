cbuffer Weather : register(b0)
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
    float4 wetTint;        // what the wet ground and the puddles show: the sky's colour, and how much they mirror (w)
    float4 peopleInfo;     // how many people there are (up to 16)
    float4 people[16];     // the middle of each
    float4 clouds;         // the clouds: how much of the sky they cover, how dark they are, where they have drifted to (x, y)
    float4 dust;           // the billows in the mist: how strong, where the wind has carried them (x, y), how far they have churned
    float4 flashDir;       // lightning: which way its light comes from (a unit vector)
    float4 boltPlane;      // the bolt: the cosine and sine of the way round it lies
    float4 boltSeg[56];    // the bolt's lines: x0, y0, x1, y1 in the plane across the way it lies (see WeatherMath.hpp)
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
float hash31(int x, int y, int z)
{
    return (float)(pcg4d(uint4((uint)x, (uint)y, (uint)z, 91u)).x >> 8u) * (1.0f / 16777216.0f);
}
// the same in three dimensions (for what is laid on a person, whichever way their surface faces)
float valueNoise3(float3 p)
{
    float3 b = floor(p);
    float3 f = p - b;
    f = f * f * (3.0f - 2.0f * f);
    int x = (int)b.x;
    int y = (int)b.y;
    int z = (int)b.z;
    float a0 = lerp(lerp(hash31(x, y, z), hash31(x + 1, y, z), f.x), lerp(hash31(x, y + 1, z), hash31(x + 1, y + 1, z), f.x), f.y);
    float a1 = lerp(lerp(hash31(x, y, z + 1), hash31(x + 1, y, z + 1), f.x), lerp(hash31(x, y + 1, z + 1), hash31(x + 1, y + 1, z + 1), f.x), f.y);
    return lerp(a0, a1, f.z);
}
// a smooth noise, 0 to 1 (gradients at the lattice's corners, so it has no blocks to it as value noise does)
float gradCorner(float2 cell, float2 d)
{
    uint h = (uint)(int)cell.x * 374761393u + (uint)(int)cell.y * 668265263u;
    h = (h ^ (h >> 13u)) * 1274126177u;
    h = h ^ (h >> 16u);
    return (((h & 1u) != 0u) ? d.x : -d.x) + (((h & 2u) != 0u) ? d.y : -d.y);
}
float cloudNoise(float2 p)
{
    float2 i = floor(p);
    float2 f = p - i;
    float2 u = f * f * f * (f * (f * 6.0f - 15.0f) + 10.0f);
    float a = gradCorner(i, f);
    float b = gradCorner(i + float2(1.0f, 0.0f), f - float2(1.0f, 0.0f));
    float c = gradCorner(i + float2(0.0f, 1.0f), f - float2(0.0f, 1.0f));
    float d = gradCorner(i + float2(1.0f, 1.0f), f - float2(1.0f, 1.0f));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y) * 0.5f + 0.5f;
}
// octaves of it, each finer and fainter, turned a little so the lattice doesn't show; 0 to 1, about 0.5 on average
float cloudFbm(float2 p, float detail)
{
    float sum = 0.0f;
    float amp = 0.5f;
    // (looped, not written out five times: it is called from many places, and the compiler's time goes with the size)
    [loop] for (int i = 0; i < 5; ++i)
    {
        sum += amp * cloudNoise(p) * (i >= 3 ? detail : 1.0f);
        p = float2(0.8f * p.x - 0.6f * p.y, 0.6f * p.x + 0.8f * p.y) * 2.03f + 11.3f;
        amp *= 0.5f;
    }
    return sum;
}
float fogLightOf(float light)
{
    return lerp(0.12f, 1.0f, light);
}
// the mist's colour as the picture's light has it (and a lightning flash's)
float3 fogColorOf(float light)
{
    return mist.rgb * fogLightOf(light) + flashColor.rgb * flash.x * 0.3f;
}
// how much of the sky the haze hides, 0 to 1: the mist through the air's layer, which is longer the lower the ray, down to
// the horizon where it is what the far ground goes to
float skyHaze(float3 v)
{
    return 1.0f - exp(-mist.w * 0.00045f * min(800.0f / max(v.z, 0.04f), 7000.0f));
}
// the sky as a deck of cloud (base: what the picture has there, which shows where the cloud is thin): a direction of any
// length; light: how bright the picture is, 0 to 1
float3 skyOf(float3 base, float3 dir, float light)
{
    float3 v = normalize(dir);
    float elev = max(v.z, 0.0f);
    // (a dome: the cloud's pattern squeezed towards the horizon, as a deck of it far off is)
    float2 q = v.xy / (elev * 0.9f + 0.3f) * 1.6f + clouds.zw;
    float detail = smoothstep(0.0f, 0.22f, v.z) * 0.7f + 0.3f;
    float2 warp = float2(cloudFbm(q * 0.55f + 3.1f, 0.0f), cloudFbm(q * 0.55f + 8.7f, 0.0f)) - 0.5f;
    float2 qq = q + warp * 0.9f;
    float n = cloudFbm(qq, detail);
    float lo = lerp(0.86f, -0.04f, clouds.x);
    float density = smoothstep(lo, lo + 0.4f, n);
    // thick where the pattern is high: the darker underside of it
    float thick = saturate((n - 0.28f) / 0.5f) * density;
    float skyLight = fogLightOf(light);
    float3 bright = mist.rgb * (skyLight * 1.4f);
    float3 dark = bright * lerp(0.7f, 0.3f, clouds.y);
    float3 cloud = lerp(bright, dark, thick * thick);
    // the light from above on the swells of it: lighter on one side, darker on the other
    float n2 = cloudFbm(qq + float2(0.07f, 0.05f), detail);
    cloud *= 1.0f + clamp((n - n2) * 7.0f, -0.5f, 0.5f) * 0.5f;
    // where the sun shows through thin cloud
    float glow = max(dot(base, float3(0.299f, 0.587f, 0.114f)) - 0.75f, 0.0f);
    cloud += base * glow * 0.3f * (1.0f - thick);
    // lightning lights the cloud from within, most where the strike is and in the thin of it
    if (flash.x > 0.0f)
    {
        float facing = saturate(dot(v, flashDir.xyz));
        float field = 0.2f + 1.5f * facing * facing * facing * facing;
        cloud += flashColor.rgb * flash.x * field * lerp(1.0f, 0.4f, thick) * 0.5f;
        base += flashColor.rgb * flash.x * 0.25f;
    }
    float3 result = lerp(base, cloud, density);
    return lerp(result, fogColorOf(light), skyHaze(v));
}
// how much of what is a distance (reach, along the ray) off is lost in the mist, 0 to 1
float fogOf(float3 dir, float reach)
{
    float len = length(dir);
    if (dust.x <= 0.0f)
        return 1.0f - exp(-mist.w * 0.00045f * reach * len);
    // billows: the air's thickness changes along the ray as the wind carries it, and it hangs low
    float tau = 0.0f;
    float stride = reach / 6.0f;
    [loop] for (int i = 0; i < 6; ++i)
    {
        float t = stride * (i + 0.5f);
        float3 p = camPos.xyz + dir * t;
        float n = cloudFbm(p.xy * 0.00055f + dust.yz + float2(dust.w, -dust.w * 0.6f), 0.0f);
        float billow = saturate((n - 0.5f) * 3.2f + 0.5f) * 2.0f;
        float low = lerp(1.0f, 0.4f + 0.9f * exp(-max(p.z, 0.0f) * 0.0007f), dust.x * 0.7f);
        tau += lerp(1.0f, billow, dust.x) * low * stride;
    }
    return 1.0f - exp(-mist.w * 0.00045f * tau * len);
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
// how much of the surface round a pixel faces up (0 to 1), with the flat faces of a person's low poly model run into one
// another: each face has one way it faces, so what is laid on them by that has the model's edges (the shapes of its
// polygons). Here it is the way the surface faces on the whole of a disc of the picture about six of the game's units
// across (a body part, not a face): a plane fitted (least squares) to the depths in it, not counting what is of another
// surface (a depth far from this one's); the depth has no steps where the faces meet, so the fitted plane turns over from
// one face to the next instead of changing at once. narrow: surfaceAt's
float softUp(float2 uv, float t, float perPixel, float4 narrow)
{
    float reach = clamp(3.3f / perPixel, 3.0f, 200.0f);
    float tol = reach * perPixel * 1.2f + 1.0f;
    // the plane is w = a u + b v + c: u across the picture, v up it and w along the view, in the game's units, from this
    // pixel's place
    float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
    float sw = 1.0f;
    float su = 0.0f;
    float sv = 0.0f;
    float sz = 0.0f;
    float suu = 0.0f;
    float suv = 0.0f;
    float svv = 0.0f;
    float suz = 0.0f;
    float svz = 0.0f;
    [loop] for (int i = 0; i < 16; ++i)
    {
        float angle = (float)i * 2.3999632f;
        float radius = reach * sqrt(((float)i + 0.5f) / 16.0f);
        float2 at = uv + float2(cos(angle), sin(angle)) * radius * pixel;
        float ti = sceneDepth(at);
        float dz = ti - t;
        float w = 1.0f - smoothstep(tol, tol * 2.0f, abs(dz));
        if (w > 0.0f)
        {
            float u = ((at.x * 2.0f - 1.0f) * ti - ndc.x * t) * tanX;
            float v = ((1.0f - at.y * 2.0f) * ti - ndc.y * t) * tanY;
            sw += w;
            su += w * u;
            sv += w * v;
            sz += w * dz;
            suu += w * u * u;
            suv += w * u * v;
            svv += w * v * v;
            suz += w * u * dz;
            svz += w * v * dz;
        }
    }
    float mu = su / sw;
    float mv = sv / sw;
    float mz = sz / sw;
    float cuu = suu - su * mu;
    float cuv = suv - su * mv;
    float cvv = svv - sv * mv;
    float cuz = suz - su * mz;
    float cvz = svz - sv * mz;
    float det = cuu * cvv - cuv * cuv;
    // (too few places of this surface, or in a line: what surfaceAt had)
    if (sw < 4.0f || det <= 0.0001f * sq(cuu + cvv))
        return narrow.w > 0.5f ? smoothstep(0.42f, 0.85f, narrow.z) : 0.0f;
    float a = (cuz * cvv - cvz * cuv) / det;
    float b = (cvz * cuu - cuz * cuv) / det;
    // (the picture's across, in the world, is the opposite of left; the surface faces back along the view)
    float3 n = normalize(a * (-left) + b * up - forward);
    return smoothstep(0.42f, 0.85f, n.z);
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
// their heads, the ground at their feet below it; and the middle of the one it is most of
float peopleAt(float3 world, out float3 middle)
{
    float held = 0.0f;
    middle = float3(0.0f, 0.0f, 0.0f);
    int n = (int)peopleInfo.x;
    [loop] for (int i = 0; i < n; ++i)
    {
        float3 d = world - people[i].xyz;
        float side = 1.0f - smoothstep(38.0f, 46.0f, length(d.xy));
        float height = smoothstep(-34.0f, -26.0f, d.z) * (1.0f - smoothstep(60.0f, 75.0f, d.z));
        float here = side * height;
        if (here > held)
        {
            held = here;
            middle = people[i].xyz;
        }
    }
    return held;
}
// the distance from a point to a line segment
float segmentDistance(float2 p, float2 a, float2 b)
{
    float2 pa = p - a;
    float2 ba = b - a;
    float h = saturate(dot(pa, ba) / max(dot(ba, ba), 0.00000001f));
    return length(pa - ba * h);
}
// the lightning's bolt, seen in the sky: the lines of WeatherMath's MakeBolt as a bright thin core, a glow close round it
// and a broad glow (x: core and glow, y: the broad glow of the cloud round the main channel). A direction of any length
float2 boltOf(float3 dir)
{
    float3 v = normalize(dir);
    float s = dot(v, float3(boltPlane.x, boltPlane.y, 0.0f));
    if (s < 0.25f)
        return float2(0.0f, 0.0f);
    float2 p = float2(dot(v, float3(-boltPlane.y, boltPlane.x, 0.0f)), v.z) / s;
    // (how wide a pixel is in these units: no line is thinner)
    float fp = pixel.y * 2.0f * tanY / s * 1.4f;
    float core = 0.0f;
    float halo = 0.0f;
    float broad = 0.0f;
    [loop] for (int i = 0; i < 56; ++i)
    {
        float4 sg = boltSeg[i];
        float w;
        if (i < 24)
            w = lerp(0.5f, 1.0f, saturate(i / 5.0f));
        else
        {
            int k = (i - 24) % 8;
            int b = (i - 24) / 8;
            w = (0.75f - 0.1f * b) * (1.0f - 0.85f * k / 8.0f);
        }
        float d = segmentDistance(p, sg.xy, sg.zw);
        core = max(core, w * exp(-sq(d / max(w * 0.0022f, fp))));
        halo = max(halo, w * exp(-sq(d / (0.011f + fp * 2.0f))));
        if (i < 24)
            broad = max(broad, exp(-sq(d / 0.12f)));
    }
    return float2(core * 1.5f + halo * 0.45f, broad);
}
// the overcast's grade of a colour: the colour drawn out and the light lowered
float3 overcastOf(float3 c)
{
    float grey = dot(c, float3(0.299f, 0.587f, 0.114f));
    return lerp(c, float3(grey, grey, grey) * float3(0.92f, 0.96f, 1.0f) * lerp(1.0f, 0.78f, grade.x), grade.x * 0.75f);
}
// where a point (from the camera) is on the picture: x, y its place on it (0 to 1 each), z how far along the view it is
float3 screenOf(float3 rel)
{
    float along = max(dot(rel, forward), 0.0001f);
    return float3(0.5f - 0.5f * dot(rel, left) / (along * tanX), 0.5f - 0.5f * dot(rel, up) / (along * tanY), dot(rel, forward));
}
// the sky a ray sees (what wet ground mirrors where the picture has nothing of it): the picture's own sky where the ray
// goes to one, the clouds and the haze, and the bolt
float3 skyReflection(float3 ray, float light, float ambient)
{
    float3 base = wetTint.rgb * ambient;
    float3 at = screenOf(ray * 1000.0f);
    if (at.z > zNear && at.x > 0.0f && at.x < 1.0f && at.y > 0.0f && at.y < 1.0f && sceneDepth(at.xy) > 100000.0f)
        base = frame.SampleLevel(pointSampler, at.xy, 0).rgb;
    float3 c;
    if (clouds.x > 0.0f)
        c = skyOf(base, ray, light);
    else
    {
        c = base;
        if (mist.w > 0.0f)
            c = lerp(c, fogColorOf(light), skyHaze(normalize(ray)));
        if (flash.x > 0.0f)
            c = c * (1.0f + 0.6f * flash.x) + flashColor.rgb * flash.x * 0.3f;
    }
    if (bolt.z > 0.0f)
        c += flashColor.rgb * boltOf(ray).x * bolt.z;
    return c;
}
// what a ray from a point on the ground (start, from the camera) comes to on the picture: stepped out until it passes behind
// a surface, then narrowed down on it. xyz: the colour there as the weather draws it; w: how sure (0 where it left the
// picture or came to nothing). rough: how blurred, 0 to 1
float4 traceOf(float3 start, float3 ray, float light, float rough)
{
    float stride = max(6.0f, length(start) * 0.015f);
    float s = 0.0f;
    float before = 0.0f;
    [loop] for (int i = 0; i < 28; ++i)
    {
        before = s;
        s += stride;
        stride *= 1.25f;
        float3 at = screenOf(start + ray * s);
        if (at.z < zNear * 1.5f || at.x < 0.0f || at.x > 1.0f || at.y < 0.0f || at.y > 1.0f)
            break;
        float behind = at.z - sceneDepth(at.xy);
        if (behind > 0.0f && behind < max(14.0f + at.z * 0.04f, (s - before) * 1.5f))
        {
            float lo = before;
            float hi = s;
            [unroll] for (int k = 0; k < 5; ++k)
            {
                float mid = 0.5f * (lo + hi);
                float3 m = screenOf(start + ray * mid);
                if (m.z - sceneDepth(m.xy) > 0.0f)
                    hi = mid;
                else
                    lo = mid;
            }
            float3 hit = screenOf(start + ray * hi);
            // (what is there, a little blurred where the ground is rough)
            float spread = rough * 0.012f * (0.5f + s * 0.0004f);
            float3 c = frame.SampleLevel(pointSampler, hit.xy, 0).rgb * 2.0f;
            c += frame.SampleLevel(pointSampler, saturate(hit.xy + float2(spread, 0.0f)), 0).rgb;
            c += frame.SampleLevel(pointSampler, saturate(hit.xy - float2(spread, 0.0f)), 0).rgb;
            c += frame.SampleLevel(pointSampler, saturate(hit.xy + float2(0.0f, spread * 1.6f)), 0).rgb;
            c += frame.SampleLevel(pointSampler, saturate(hit.xy - float2(0.0f, spread * 1.6f)), 0).rgb;
            c = overcastOf(c / 6.0f);
            if (mist.w > 0.0f)
            {
                float reach = min(sceneDepth(hit.xy), 7000.0f);
                c = lerp(c, fogColorOf(light), 1.0f - exp(-mist.w * 0.00045f * reach * length(rayOf(hit.xy))));
            }
            float edge = smoothstep(0.0f, 0.08f, min(min(hit.x, 1.0f - hit.x), min(hit.y, 1.0f - hit.y)));
            return float4(c, edge);
        }
    }
    return float4(0.0f, 0.0f, 0.0f, 0.0f);
}
// the ground: rain's rings, the wet look and its puddles, and what covers it (snow, ash, sand); on what faces up, in the
// open, near enough to read
float3 groundOf(float3 color, float2 uv, float3 dir, float t, float ambient, float light)
{
    // (in a first-person view not at the camera's own hands and gun, whose faces it would take as patches; in any other
    // view it goes as near as there is a surface to read: a person filmed close up has the same as one far off)
    float nearFade = peopleInfo.y > 0.5f ? smoothstep(30.0f, 70.0f, t) : smoothstep(2.0f, 8.0f, t);
    float fade = (1.0f - smoothstep(2200.0f, 3600.0f, t)) * nearFade;
    if (fade <= 0.0f)
        return color;
    // (the people in the scene, whose depth is a few flat faces: no wetness or puddles on them, and what covers the ground
    // lies on them as a soft dusting, on what faces up, whichever way the flat face they are drawn with faces)
    float3 middle;
    float held = peopleAt(camPos.xyz + dir * t, middle);
    bool dusted = held > 0.0f && ground.w > 0.0f;
    float4 surface = surfaceAt(uv, dir, t);
    float3 n = surface.xyz;
    float lies = smoothstep(0.62f, 0.88f, n.z) * fade * surface.w;
    if (lies <= 0.0f && !dusted)
        return color;
    float3 rel = dir * t;
    float2 xy = camPos.xy + rel.xy;
    // (under a roof it is neither wet nor covered)
    float roofed = grade.y > 0.0f ? 1.0f - grade.y * coveredAt(rel) : 1.0f;
    lies *= roofed;
    float up = lies * (1.0f - held);
    if (lies <= 0.0f && !dusted)
        return color;
    float3 view = normalize(dir);
    float fres = 0.06f + 0.94f * pow(1.0f - saturate(dot(n, -view)), 4.0f);
    if (up > 0.0f && (ground.x > 0.0f || ground.y > 0.0f))
    {
        float wet = ground.x * up;
        float field = fbm2(xy / 110.0f + 17.0f);
        float puddle = smoothstep(0.62f - 0.30f * ground.y, 0.72f - 0.25f * ground.y, field) * ground.y * up;
        color *= 1.0f - 0.3f * wet;
        float3 sky = wetTint.rgb * ambient;
        float3 shown = lerp(color, color * 0.6f + sky * (0.35f + 0.9f * fres), puddle * 0.85f);
        shown += sky * fres * 0.25f * wet * (1.0f - puddle);
        float closeBy = 1.0f - smoothstep(900.0f, 2200.0f, t);
        float footprint = t * pixel.y * 2.0f * tanY / max(n.z, 0.35f);
        float rings = 0.0f;
        if (ground.z > 0.0f)
            rings = ripples(xy, footprint) * closeBy;
        if (wetTint.w > 0.0f && (wet > 0.0f || puddle > 0.0f))
        {
            // the ground mirrors what is above and round it: a flat mirror, the rain's rings bending it
            float3 mirrorN = float3(0.0f, 0.0f, 1.0f);
            if (ground.z > 0.0f && closeBy > 0.0f && puddle > 0.02f)
            {
                float e = max(1.5f, footprint);
                float hx = ripples(xy + float2(e, 0.0f), footprint) * closeBy;
                float hy = ripples(xy + float2(0.0f, e), footprint) * closeBy;
                mirrorN = normalize(float3(-(hx - rings) / e * 5.0f * puddle, -(hy - rings) / e * 5.0f * puddle, 1.0f));
            }
            float3 ray = reflect(view, mirrorN);
            float grazing = pow(1.0f - saturate(dot(mirrorN, -view)), 4.0f);
            float4 found = traceOf(rel + mirrorN * max(2.0f, t * 0.004f), ray, light, lerp(0.9f, 0.1f, puddle));
            float3 seen = lerp(skyReflection(ray, light, ambient), found.rgb, found.w);
            float strength = saturate(puddle * lerp(0.3f, 1.0f, grazing) + wet * (1.0f - puddle) * 0.5f * grazing);
            float3 base = lerp(color, color * 0.6f, puddle * 0.85f);
            shown = lerp(shown, lerp(base, seen, strength), wetTint.w);
        }
        color = shown;
        if (ground.z > 0.0f)
            color += sky * rings * (0.12f * wet + 0.7f * puddle) * (0.5f + fres);
    }
    if (ground.w > 0.0f)
    {
        // (drifts lie along the wind: where it blows across the ground the patches are long, else round)
        float2 along = motion.xy / max(length(motion.xy), 0.0001f);
        float stretch = smoothstep(0.3f, 0.9f, length(motion.xy));
        float2 patch = float2(dot(xy, along), dot(xy, float2(-along.y, along.x)));
        float shape = fbm2(lerp(xy / 38.0f, patch / float2(150.0f, 26.0f), stretch));
        float x = ground.w * 1.25f + (shape - 0.5f) * 0.8f;
        float m = smoothstep(0.3f, 0.75f, x) * smoothstep(0.5f, 0.85f, n.z);
        if (held > 0.0f)
        {
            // on a person: a dusting, a thin layer of grains on what faces up (softUp, a blur over the model's flat faces,
            // so it has no edges of its polygons), more of it high on them (the hood, the shoulders) than low; the grains
            // are fixed on the person, not on the place they pass through, and are gone to their average where they are
            // finer than a pixel
            float perPixel = t * pixel.y * 2.0f * tanY;
            float3 spot = camPos.xyz + rel - middle;
            float coarse = lerp(valueNoise3(spot / 3.2f + 11.0f), 0.5f, smoothstep(0.35f, 1.0f, perPixel / 3.2f));
            float fine = lerp(valueNoise3(spot / 0.8f), 0.5f, smoothstep(0.35f, 1.0f, perPixel / 0.8f));
            float grain = coarse * 0.5f + fine * 0.5f;
            float powder = saturate(ground.w * 1.2f);
            float high = smoothstep(-12.0f, 44.0f, spot.z);
            float level = softUp(uv, t, perPixel, surface) * (0.4f + 0.6f * high) * (0.3f + 0.95f * powder) * (0.45f + 1.1f * grain);
            m = lerp(m, smoothstep(0.25f, 0.75f, level), held);
        }
        m *= fade * roofed;
        float3 lit = coverColor.rgb * lerp(0.5f, 1.05f, light);
        float grey = dot(color, float3(0.299f, 0.587f, 0.114f));
        float shade = 0.88f + 0.12f * saturate(grey * 2.0f);
        float layer = 0.92f;
        if (held > 0.0f)
        {
            // (a thin layer: what is under shows through, a dark cloth more than the snow of the ground)
            shade = lerp(shade, 0.7f + 0.3f * saturate(grey * 3.0f), held);
            layer = lerp(layer, 0.82f, held);
        }
        color = lerp(color, lit * shade, m * layer);
    }
    return color;
}
// an ember's colour by how hot it is (0 to 1): from the colour set dim and dark, through it, to near white
float3 emberColor(float temp)
{
    float3 cool = tint.rgb * float3(0.45f, 0.12f, 0.06f);
    float3 hotColor = lerp(tint.rgb, float3(1.0f, 0.95f, 0.8f), 0.75f);
    float3 c = lerp(cool, tint.rgb, smoothstep(0.0f, 0.55f, temp));
    return lerp(c, hotColor, smoothstep(0.55f, 1.0f, temp));
}
// One size of cells: each is a place a particle may be, from the whole cell's number, and the ray is walked through the
// cells from where this band starts to where it ends or the surface is. acc: the picture covered (x), the brightness of
// what covers it times that (y) and what covers it added up (z)
void walk(int band, float3 dir, float sceneT, inout float3 acc, inout float3 hot)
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
            // (embers: each lives a few seconds, born white-hot at a new place in its cell, cooling to red as it goes)
            float temp = 1.0f;
            float flicker = 1.0f;
            float lifeFade = 1.0f;
            if (tint.w > 0.0f)
            {
                float cycleTime = time * (0.2f + 0.25f * r2.x) + r2.z * 9.0f;
                float cycle = floor(cycleTime);
                float life = cycleTime - cycle;
                r.xyz = unit4(pcg4d(uint4(h.x ^ ((uint)cycle * 2654435761u), h.y, h.z, h.w + 7u))).xyz;
                temp = pow(1.0f - life, 0.9f);
                flicker = 0.78f + 0.22f * sin(time * (9.0f + r2.y * 8.0f) + r2.w * 40.0f);
                lifeFade = smoothstep(0.0f, 0.05f, life) * (1.0f - smoothstep(0.82f, 1.0f, life));
            }
            float radius = baseRadius * lerp(0.6f, 1.5f, r2.x) * lerp(1.0f, lerp(0.55f, 1.1f, temp), tint.w) / size;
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
            // (an ember has a glow round it)
            edge = max(edge, exp(-sq(dist / max(soft * 3.5f, 0.001f))) * energy * 0.22f * tint.w * temp);
            energy = grade.z > 0.5f ? energy : energy * energy;
            float taper = lerp(1.0f, 0.3f, u * grade.z);
            float seen = 1.0f - smoothstep(0.0f, max(rWorld * 2.0f, 2.0f), t - sceneT);
            float bandWeight = smoothstep(fadeIn, fadeInEnd, t) * (1.0f - smoothstep(fadeOut, fadeOutEnd, t));
            float close = smoothstep(8.0f, 70.0f, t);
            float alpha = edge * energy * taper * seen * bandWeight * close;
            alpha *= lerp(1.0f, lifeFade * flicker * (0.2f + 0.8f * temp), tint.w);
            if (alpha > 0.003f)
            {
                if (grade.y > 0.0f)
                    alpha *= 1.0f - grade.y * coveredAt(dir * t - off * size);
                float glint = lerp(grade.w, 1.0f, r2.w);
                acc.x = 1.0f - (1.0f - acc.x) * (1.0f - alpha);
                acc.y += alpha * glint;
                acc.z += alpha;
                hot += emberColor(temp) * (0.35f + 2.2f * temp * temp) * alpha;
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
    bool isSky = sceneT > 100000.0f;
    float light = saturate(airLight(input.uv) * 1.7f);
    float ambient = lerp(0.3f, 1.0f, light);
    // overcast: the colour drawn out and the light lowered (a sky of clouds is a layer of its own)
    if (!(isSky && clouds.x > 0.0f))
        color = overcastOf(color);
    // mist: the distance gone to a colour, the further the thicker; in the sky the haze low down
    if (isSky)
    {
        if (clouds.x > 0.0f)
            color = skyOf(color, dir, light);
        else if (mist.w > 0.0f)
            color = lerp(color, fogColorOf(light), skyHaze(normalize(dir)));
    }
    else if (mist.w > 0.0f)
        color = lerp(color, fogColorOf(light), fogOf(dir, min(sceneT, 7000.0f)));
    // the ground, under the particles
    if (!isSky && (ground.x > 0.0f || ground.y > 0.0f || ground.w > 0.0f))
        color = groundOf(color, input.uv, dir, sceneT, ambient, light);
    // the particles
    float3 acc = 0.0f.xxx;
    float3 hot = 0.0f.xxx;
    walk(0, dir, sceneT, acc, hot);
    walk(1, dir, sceneT, acc, hot);
    walk(2, dir, sceneT, acc, hot);
    float shown = acc.x * particle.w;
    if (shown > 0.0f)
    {
        float glint = acc.y / max(acc.z, 0.0001f);
        float3 lit = tint.rgb * glint * lerp(ambient, 1.0f, tint.w) + flashColor.rgb * flash.x * 0.7f;
        lit = lerp(lit, hot / max(acc.z, 0.0001f), tint.w);
        lit = lerp(lit, max(lit, color * 1.08f), cover.y);
        color = lerp(color, lit, shown * (1.0f - tint.w * 0.5f));
        color += lit * (shown * tint.w * 1.5f);
    }
    // lightning: what faces the strike is lit, the rest less (the sky's clouds were lit in the sky); and the bolt in the sky
    // where nothing stands in front
    if (flash.x > 0.0f)
    {
        if (!isSky)
        {
            float4 face = surfaceAt(input.uv, dir, sceneT);
            float toward = face.w > 0.5f ? saturate(dot(face.xyz, flashDir.xyz)) : 0.5f;
            float over = face.w > 0.5f ? saturate(face.z) * 0.4f : 0.2f;
            float amount = flash.x * (0.12f + 0.9f * toward + over);
            color += (color * 1.6f + 0.035f) * flashColor.rgb * amount * 0.9f;
        }
        else if (clouds.x <= 0.0f)
            color = color * (1.0f + 0.6f * flash.x) + flashColor.rgb * flash.x * 0.3f;
    }
    if (bolt.z > 0.0f)
    {
        float visible = smoothstep(1500.0f, 4000.0f, sceneT);
        float2 b = boltOf(dir);
        color += flashColor.rgb * (b.x * bolt.z + b.y * bolt.z * 0.22f * (isSky ? 1.0f : 0.0f)) * visible;
    }
    return float4(color, source.a);
}
