cbuffer LensRain : register(b0)
{
    float2 pixel;    // one pixel, in the picture's own units (0 to 1 across)
    float aspect;    // the picture's width over its height
    float time;      // the film's seconds
    float amount;    // how wet the glass is, 0 to 1
    float size;      // how big the drops are, 1 for the usual
    float speed;     // how fast the big ones run, 1 for the usual
    float blur;      // how much a drop blurs what it shows, 0 to 1
    float hasMips;   // 1 when the second texture is the picture with its mips made, for the blur
    float3 unused;
};
Texture2D frame : register(t0);
Texture2D soft : register(t1);
SamplerState linearSampler : register(s0);
struct VS_OUTPUT { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };
VS_OUTPUT vs(uint id : SV_VertexID)
{
    VS_OUTPUT output;
    output.uv = float2((id << 1) & 2, id & 2);
    output.pos = float4(output.uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
    return output;
}
uint4 pcg4d(uint4 v)
{
    v = v * 1664525u + 1013904223u;
    v.x += v.y * v.w; v.y += v.z * v.x; v.z += v.x * v.y; v.w += v.y * v.z;
    v ^= v >> 16u;
    v.x += v.y * v.w; v.y += v.z * v.x; v.z += v.x * v.y; v.w += v.y * v.z;
    return v;
}
// four numbers from 0 to 1 for a cell, a purpose (salt) and a round of its life
float4 rnd(int2 cell, uint salt, uint lap)
{
    return (float4)(pcg4d(uint4((uint)cell.x, (uint)cell.y, salt, lap)) >> 8u) * (1.0f / 16777216.0f);
}
// A drop on the glass, as a lens: it shows the picture upside down and shrunk (more at its edge, as a thick lens does),
// a little blurred, with a dark rim that is darker where it faces up, a lit crescent at its bottom and a spot of light on
// it. local: where the pixel is from the drop's middle (the picture's height is 1); radius: half its height; stretch: its
// height over its width. It takes the place of the strongest drop so far where it is stronger (best: how much it covers,
// where it reads the picture from as a step from the pixel in heights, how blurred; look: how dark its rim, how lit its
// crescent, how bright its spot)
void addDrop(float2 local, float radius, float stretch, inout float4 best, inout float3 look)
{
    float2 n = float2(local.x * stretch, local.y) / radius;
    float r2 = dot(n, n);
    if (r2 >= 1.0f)
        return;
    float r = sqrt(r2);
    float mask = 1.0f - smoothstep(0.88f, 1.0f, r);
    if (mask <= best.x)
        return;
    float reach = radius * 2.2f * (1.0f + 0.6f * r2);
    float2 shift = -n * reach - local;
    float2 dn = n - float2(-0.36f, -0.44f);
    float glint = exp(-dot(dn, dn) / 0.025f) + 0.1f * exp(-dot(dn, dn) / 0.4f);
    float rim = smoothstep(0.5f, 1.0f, r);
    best = float4(mask, shift, blur * (0.8f + 3.0f * saturate(radius / 0.06f)));
    look = float3(rim * (0.3f + 0.25f * saturate(-n.y)), rim * saturate(n.y) * rim, glint);
}
float4 lensRain(VS_OUTPUT input) : SV_Target
{
    float2 uv = input.uv;
    float2 p = uv * float2(aspect, 1.0f);
    float4 best = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float3 look = float3(0.0f, 0.0f, 0.0f);
    // the big drops that run down, each in a column of its own with a trail behind it and a few small drops left where it
    // went
    float cw = 0.11f * size;
    int column = (int)floor(p.x / cw);
    float4 rc = rnd(int2(column, 0), 11u, 0u);
    if (rc.x < saturate(amount * 1.1f) * 0.6f)
    {
        float4 rd = rnd(int2(column, 1), 12u, 0u);
        float period = lerp(0.8f, 1.7f, rc.w);
        float velocity = (0.05f + 0.1f * rc.y) * speed;
        // (they stop and go)
        float runTime = time + 0.55f * sin(0.9f * time + rc.z * 31.4f) + 0.2f * sin(2.3f * time + rd.w * 12.7f);
        float travelled = velocity * runTime + rc.z * 17.0f;
        float middle = (travelled / period - floor(travelled / period)) * period;
        float above = middle - p.y;
        above = above - period * floor((above + 0.15f * period) / period);
        float radius = (0.02f + 0.026f * rd.y) * size;
        float wobble = 0.06f * cw * sin(time * 0.8f + rd.z * 6.28f);
        float centreX = (column + 0.5f + (rd.x - 0.5f) * 0.2f) * cw;
        float dx = p.x - (centreX + wobble);
        float trailLength = lerp(0.3f, 0.6f, rd.z) * period;
        // the drops it left: each stays where it is while the runner is within a trail's length past it, and shrinks as it goes
        [unroll] for (int k = 0; k < 3; ++k)
        {
            float place = frac(rd.w * 7.31f + (float)k * 0.2713f) * period;
            float ly = p.y - place;
            ly = ly - period * floor(ly / period + 0.5f);
            float behind = middle - (p.y - ly);
            behind = behind - period * floor(behind / period);
            float fade = 1.0f - smoothstep(0.5f * trailLength, 1.1f * trailLength, behind);
            float leftRadius = radius * (0.3f - 0.06f * (float)k) * fade;
            if (leftRadius > 0.002f)
                addDrop(float2(p.x - (centreX + (frac(rd.y * 5.7f + (float)k * 0.37f) - 0.5f) * cw * 0.3f), ly), leftRadius, 1.0f,
                        best, look);
        }
        addDrop(float2(dx, -above), radius, 1.3f, best, look);
        if (above > 0.0f && above < trailLength)
        {
            float fade = 1.0f - smoothstep(0.3f * trailLength, trailLength, above);
            // (it wanders a little, and is wider just behind the drop)
            float lean = 0.18f * radius * sin(above * 23.0f + rd.z * 40.0f);
            float width = radius * (0.32f + 0.3f * fade);
            float across = abs(dx - lean) / width;
            float body = (1.0f - smoothstep(0.35f, 1.0f, across)) * fade;
            if (body > best.x)
            {
                // a thin strip of water: it bends the picture sideways, toward its middle line
                best = float4(body * 0.8f, -(dx - lean) * 2.2f, 0.0f, blur * 0.5f);
                look = float3(smoothstep(0.3f, 1.0f, across) * 0.4f * fade, 0.0f, 0.0f);
            }
        }
    }
    // (drops are thicker in some places of the glass than in others)
    float clump = 0.5f + 0.25f * sin(p.x * 2.9f + 0.8f * sin(p.y * 1.7f)) + 0.25f * sin(p.y * 3.3f + 1.9f * sin(p.x * 1.3f));
    float thick = lerp(0.45f, 1.5f, clump);
    // the drops that stay, in three sizes: each cell has one that comes, stays a while and dries, and then a new one
    [unroll] for (int layer = 0; layer < 3; ++layer)
    {
        float cellSize = (layer == 0 ? 0.16f : (layer == 1 ? 0.075f : 0.04f)) * size;
        float chance = layer == 0 ? 0.35f : (layer == 1 ? 0.7f : 0.8f);
        float2 g = p / cellSize;
        int2 home = (int2)floor(g);
        // (the neighbours are looped, not unrolled: written out nine times the compiler took six seconds over it)
        [loop] for (int j = -1; j <= 1; ++j)
        {
            [loop] for (int i = -1; i <= 1; ++i)
            {
                int2 cell = home + int2(i, j);
                float4 r = rnd(cell, 21u + (uint)layer, 0u);
                float lifeTime = time / lerp(8.0f, 18.0f, r.w) + r.z * 7.0f;
                float lap = floor(lifeTime);
                float life = lifeTime - lap;
                float4 r2 = rnd(cell, 31u + (uint)layer, (uint)lap);
                if (r2.x < amount * chance * thick)
                {
                    float2 centre = (float2(cell) + 0.2f + 0.6f * r2.yz) * cellSize;
                    float radius = cellSize * lerp(layer == 0 ? 0.14f : 0.1f, layer == 0 ? 0.3f : 0.36f, r2.w * r2.w) *
                                   smoothstep(0.0f, 0.06f, life) * (1.0f - smoothstep(0.8f, 1.0f, life));
                    if (radius > 0.001f)
                        addDrop(p - centre, radius, 1.0f + 0.25f * r.x * (layer == 0 ? 1.0f : 0.4f), best, look);
                }
            }
        }
    }
    float3 here = frame.SampleLevel(linearSampler, uv, 0).rgb;
    // (a wet film over all of the glass softens the picture a little)
    if (hasMips > 0.5f)
        here = lerp(here, soft.SampleLevel(linearSampler, uv, 1.6f).rgb, 0.2f * amount);
    if (best.x <= 0.002f)
        return float4(here, 1.0f);
    float2 at = uv + best.yz / float2(aspect, 1.0f);
    float3 sharp = frame.SampleLevel(linearSampler, at, 0).rgb;
    float3 seen = sharp;
    if (hasMips > 0.5f)
        seen = lerp(sharp, soft.SampleLevel(linearSampler, at, best.w).rgb, saturate(blur * 1.2f));
    float luma = dot(seen, float3(0.299f, 0.587f, 0.114f));
    float3 inside = seen * (1.0f - look.x) + look.y * (0.12f + 0.5f * luma) + look.z * (0.25f + 0.9f * luma);
    return float4(lerp(here, inside, best.x), 1.0f);
}
