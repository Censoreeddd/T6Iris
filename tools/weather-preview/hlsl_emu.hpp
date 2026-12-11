// HLSL's vectors and intrinsics for C++, enough to run the weather shader's pixel function on the CPU (translate.py turns
// the shader's text into C++ that includes this). Not a general HLSL: only what the shader uses.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

using uint = unsigned int;

#define V2_OPS(V, S)                                                                                      \
    inline V operator+(V a, V b) { return V(a.x + b.x, a.y + b.y); }                                      \
    inline V operator-(V a, V b) { return V(a.x - b.x, a.y - b.y); }                                      \
    inline V operator*(V a, V b) { return V(a.x * b.x, a.y * b.y); }                                      \
    inline V operator/(V a, V b) { return V(a.x / b.x, a.y / b.y); }                                      \
    inline V operator+(V a, S b) { return V(a.x + b, a.y + b); }                                          \
    inline V operator-(V a, S b) { return V(a.x - b, a.y - b); }                                          \
    inline V operator*(V a, S b) { return V(a.x * b, a.y * b); }                                          \
    inline V operator/(V a, S b) { return V(a.x / b, a.y / b); }                                          \
    inline V operator+(S a, V b) { return V(a + b.x, a + b.y); }                                          \
    inline V operator-(S a, V b) { return V(a - b.x, a - b.y); }                                          \
    inline V operator*(S a, V b) { return V(a * b.x, a * b.y); }                                          \
    inline V operator/(S a, V b) { return V(a / b.x, a / b.y); }                                          \
    inline V operator-(V a) { return V(-a.x, -a.y); }                                                     \
    inline V& operator+=(V& a, V b) { a = a + b; return a; }                                              \
    inline V& operator-=(V& a, V b) { a = a - b; return a; }                                              \
    inline V& operator*=(V& a, V b) { a = a * b; return a; }                                              \
    inline V& operator/=(V& a, V b) { a = a / b; return a; }                                              \
    inline V& operator+=(V& a, S b) { a = a + b; return a; }                                              \
    inline V& operator-=(V& a, S b) { a = a - b; return a; }                                              \
    inline V& operator*=(V& a, S b) { a = a * b; return a; }                                              \
    inline V& operator/=(V& a, S b) { a = a / b; return a; }

#define V3_OPS(V, S)                                                                                      \
    inline V operator+(V a, V b) { return V(a.x + b.x, a.y + b.y, a.z + b.z); }                           \
    inline V operator-(V a, V b) { return V(a.x - b.x, a.y - b.y, a.z - b.z); }                           \
    inline V operator*(V a, V b) { return V(a.x * b.x, a.y * b.y, a.z * b.z); }                           \
    inline V operator/(V a, V b) { return V(a.x / b.x, a.y / b.y, a.z / b.z); }                           \
    inline V operator+(V a, S b) { return V(a.x + b, a.y + b, a.z + b); }                                 \
    inline V operator-(V a, S b) { return V(a.x - b, a.y - b, a.z - b); }                                 \
    inline V operator*(V a, S b) { return V(a.x * b, a.y * b, a.z * b); }                                 \
    inline V operator/(V a, S b) { return V(a.x / b, a.y / b, a.z / b); }                                 \
    inline V operator+(S a, V b) { return V(a + b.x, a + b.y, a + b.z); }                                 \
    inline V operator-(S a, V b) { return V(a - b.x, a - b.y, a - b.z); }                                 \
    inline V operator*(S a, V b) { return V(a * b.x, a * b.y, a * b.z); }                                 \
    inline V operator/(S a, V b) { return V(a / b.x, a / b.y, a / b.z); }                                 \
    inline V operator-(V a) { return V(-a.x, -a.y, -a.z); }                                               \
    inline V& operator+=(V& a, V b) { a = a + b; return a; }                                              \
    inline V& operator-=(V& a, V b) { a = a - b; return a; }                                              \
    inline V& operator*=(V& a, V b) { a = a * b; return a; }                                              \
    inline V& operator/=(V& a, V b) { a = a / b; return a; }                                              \
    inline V& operator+=(V& a, S b) { a = a + b; return a; }                                              \
    inline V& operator-=(V& a, S b) { a = a - b; return a; }                                              \
    inline V& operator*=(V& a, S b) { a = a * b; return a; }                                              \
    inline V& operator/=(V& a, S b) { a = a / b; return a; }

#define V4_OPS(V, S)                                                                                      \
    inline V operator+(V a, V b) { return V(a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w); }                \
    inline V operator-(V a, V b) { return V(a.x - b.x, a.y - b.y, a.z - b.z, a.w - b.w); }                \
    inline V operator*(V a, V b) { return V(a.x * b.x, a.y * b.y, a.z * b.z, a.w * b.w); }                \
    inline V operator/(V a, V b) { return V(a.x / b.x, a.y / b.y, a.z / b.z, a.w / b.w); }                \
    inline V operator+(V a, S b) { return V(a.x + b, a.y + b, a.z + b, a.w + b); }                        \
    inline V operator-(V a, S b) { return V(a.x - b, a.y - b, a.z - b, a.w - b); }                        \
    inline V operator*(V a, S b) { return V(a.x * b, a.y * b, a.z * b, a.w * b); }                        \
    inline V operator/(V a, S b) { return V(a.x / b, a.y / b, a.z / b, a.w / b); }                        \
    inline V operator+(S a, V b) { return V(a + b.x, a + b.y, a + b.z, a + b.w); }                        \
    inline V operator-(S a, V b) { return V(a - b.x, a - b.y, a - b.z, a - b.w); }                        \
    inline V operator*(S a, V b) { return V(a * b.x, a * b.y, a * b.z, a * b.w); }                        \
    inline V operator/(S a, V b) { return V(a / b.x, a / b.y, a / b.z, a / b.w); }                        \
    inline V operator-(V a) { return V(-a.x, -a.y, -a.z, -a.w); }                                         \
    inline V& operator+=(V& a, V b) { a = a + b; return a; }                                              \
    inline V& operator-=(V& a, V b) { a = a - b; return a; }                                              \
    inline V& operator*=(V& a, V b) { a = a * b; return a; }                                              \
    inline V& operator/=(V& a, V b) { a = a / b; return a; }                                              \
    inline V& operator+=(V& a, S b) { a = a + b; return a; }                                              \
    inline V& operator-=(V& a, S b) { a = a - b; return a; }                                              \
    inline V& operator*=(V& a, S b) { a = a * b; return a; }                                              \
    inline V& operator/=(V& a, S b) { a = a / b; return a; }

struct int2; struct int3; struct int4; struct uint2; struct uint3; struct uint4; struct float2; struct float3; struct float4;

struct float2
{
    union { struct { float x, y; }; struct { float r, g; }; };
    float2() : x(0), y(0) {}
    float2(float s) : x(s), y(s) {}
    float2(float a, float b) : x(a), y(b) {}
    explicit float2(const int2& v);
    explicit float2(const uint2& v);
};
struct float3
{
    union { struct { float x, y, z; }; struct { float r, g, b; }; };
    float3() : x(0), y(0), z(0) {}
    float3(float s) : x(s), y(s), z(s) {}
    float3(float a, float b, float c) : x(a), y(b), z(c) {}
    float3(float2 v, float c) : x(v.x), y(v.y), z(c) {}
    float3(float a, float2 v) : x(a), y(v.x), z(v.y) {}
    explicit float3(const int3& v);
    explicit float3(const uint3& v);
    float2 xy() const { return float2(x, y); }
    float2 xz() const { return float2(x, z); }
    float2 yz() const { return float2(y, z); }
    float3 xyz() const { return *this; }
    float3 rgb() const { return *this; }
};
struct float4
{
    union { struct { float x, y, z, w; }; struct { float r, g, b, a; }; };
    float4() : x(0), y(0), z(0), w(0) {}
    float4(float s) : x(s), y(s), z(s), w(s) {}
    float4(float a, float b, float c, float d) : x(a), y(b), z(c), w(d) {}
    float4(float3 v, float d) : x(v.x), y(v.y), z(v.z), w(d) {}
    float4(float2 v, float c, float d) : x(v.x), y(v.y), z(c), w(d) {}
    float4(float2 v, float2 u) : x(v.x), y(v.y), z(u.x), w(u.y) {}
    float4(float a, float2 v, float d) : x(a), y(v.x), z(v.y), w(d) {}
    float4(float a, float b, float2 v) : x(a), y(b), z(v.x), w(v.y) {}
    float4(float a, float3 v) : x(a), y(v.x), z(v.y), w(v.z) {}
    explicit float4(const int4& v);
    explicit float4(const uint4& v);
    float2 xy() const { return float2(x, y); }
    float2 yz() const { return float2(y, z); }
    float2 xz() const { return float2(x, z); }
    float2 zw() const { return float2(z, w); }
    float3 xyz() const { return float3(x, y, z); }
    float3 rgb() const { return float3(x, y, z); }
};
struct int2
{
    int x, y;
    int2() : x(0), y(0) {}
    int2(int s) : x(s), y(s) {}
    int2(int a, int b) : x(a), y(b) {}
    explicit int2(const float2& v) : x(int(v.x)), y(int(v.y)) {}
};
struct int3
{
    int x, y, z;
    int3() : x(0), y(0), z(0) {}
    int3(int s) : x(s), y(s), z(s) {}
    int3(int a, int b, int c) : x(a), y(b), z(c) {}
    explicit int3(const float3& v) : x(int(v.x)), y(int(v.y)), z(int(v.z)) {}
};
struct int4
{
    int x, y, z, w;
    int4() : x(0), y(0), z(0), w(0) {}
    int4(int s) : x(s), y(s), z(s), w(s) {}
    int4(int a, int b, int c, int d) : x(a), y(b), z(c), w(d) {}
    explicit int4(const float4& v) : x(int(v.x)), y(int(v.y)), z(int(v.z)), w(int(v.w)) {}
};
struct uint2
{
    uint x, y;
    uint2() : x(0), y(0) {}
    uint2(uint s) : x(s), y(s) {}
    uint2(uint a, uint b) : x(a), y(b) {}
};
struct uint3
{
    uint x, y, z;
    uint3() : x(0), y(0), z(0) {}
    uint3(uint s) : x(s), y(s), z(s) {}
    uint3(uint a, uint b, uint c) : x(a), y(b), z(c) {}
};
struct uint4
{
    uint x, y, z, w;
    uint4() : x(0), y(0), z(0), w(0) {}
    uint4(uint s) : x(s), y(s), z(s), w(s) {}
    uint4(uint a, uint b, uint c, uint d) : x(a), y(b), z(c), w(d) {}
};
inline float2::float2(const int2& v) : x(float(v.x)), y(float(v.y)) {}
inline float2::float2(const uint2& v) : x(float(v.x)), y(float(v.y)) {}
inline float3::float3(const int3& v) : x(float(v.x)), y(float(v.y)), z(float(v.z)) {}
inline float3::float3(const uint3& v) : x(float(v.x)), y(float(v.y)), z(float(v.z)) {}
inline float4::float4(const int4& v) : x(float(v.x)), y(float(v.y)), z(float(v.z)), w(float(v.w)) {}
inline float4::float4(const uint4& v) : x(float(v.x)), y(float(v.y)), z(float(v.z)), w(float(v.w)) {}

V2_OPS(float2, float)
V3_OPS(float3, float)
V4_OPS(float4, float)
V2_OPS(int2, int)
V3_OPS(int3, int)
V4_OPS(int4, int)
V2_OPS(uint2, uint)
V3_OPS(uint3, uint)
V4_OPS(uint4, uint)

// bit operations on the unsigned vectors
inline uint4 operator>>(uint4 a, uint s) { return uint4(a.x >> s, a.y >> s, a.z >> s, a.w >> s); }
inline uint4 operator<<(uint4 a, uint s) { return uint4(a.x << s, a.y << s, a.z << s, a.w << s); }
inline uint4 operator^(uint4 a, uint4 b) { return uint4(a.x ^ b.x, a.y ^ b.y, a.z ^ b.z, a.w ^ b.w); }
inline uint4& operator^=(uint4& a, uint4 b) { a = a ^ b; return a; }
inline uint4 operator&(uint4 a, uint s) { return uint4(a.x & s, a.y & s, a.z & s, a.w & s); }
inline uint3 operator>>(uint3 a, uint s) { return uint3(a.x >> s, a.y >> s, a.z >> s); }
inline uint3 operator<<(uint3 a, uint s) { return uint3(a.x << s, a.y << s, a.z << s); }
inline uint3 operator^(uint3 a, uint3 b) { return uint3(a.x ^ b.x, a.y ^ b.y, a.z ^ b.z); }
inline uint3& operator^=(uint3& a, uint3 b) { a = a ^ b; return a; }
inline uint2 operator>>(uint2 a, uint s) { return uint2(a.x >> s, a.y >> s); }
inline uint2 operator<<(uint2 a, uint s) { return uint2(a.x << s, a.y << s); }
inline uint2 operator^(uint2 a, uint2 b) { return uint2(a.x ^ b.x, a.y ^ b.y); }
inline uint2& operator^=(uint2& a, uint2 b) { a = a ^ b; return a; }

// --- intrinsics, named h_ (the translation renames the shader's calls to them)
#define H_UNARY(name, fn)                                                                                    \
    inline float h_##name(float x) { return fn(x); }                                                         \
    inline float2 h_##name(float2 v) { return float2(fn(v.x), fn(v.y)); }                                    \
    inline float3 h_##name(float3 v) { return float3(fn(v.x), fn(v.y), fn(v.z)); }                           \
    inline float4 h_##name(float4 v) { return float4(fn(v.x), fn(v.y), fn(v.z), fn(v.w)); }
inline float f_frac(float x) { return x - std::floor(x); }
inline float f_saturate(float x) { return std::min(std::max(x, 0.0f), 1.0f); }
inline float f_rsqrt(float x) { return 1.0f / std::sqrt(x); }
inline float f_sign(float x) { return x > 0.0f ? 1.0f : (x < 0.0f ? -1.0f : 0.0f); }
inline float f_rcp(float x) { return 1.0f / x; }
inline float f_round(float x) { return std::floor(x + 0.5f); }
H_UNARY(frac, f_frac)
H_UNARY(saturate, f_saturate)
H_UNARY(rsqrt, f_rsqrt)
H_UNARY(sign, f_sign)
H_UNARY(rcp, f_rcp)
H_UNARY(round, f_round)
H_UNARY(abs, std::fabs)
H_UNARY(floor, std::floor)
H_UNARY(ceil, std::ceil)
H_UNARY(sqrt, std::sqrt)
H_UNARY(exp, std::exp)
H_UNARY(exp2, std::exp2)
H_UNARY(log, std::log)
H_UNARY(log2, std::log2)
H_UNARY(sin, std::sin)
H_UNARY(cos, std::cos)
H_UNARY(tan, std::tan)
H_UNARY(asin, std::asin)
H_UNARY(acos, std::acos)
H_UNARY(atan, std::atan)
inline int h_abs(int x) { return x < 0 ? -x : x; }

#define H_BINARY(name, fn)                                                                                   \
    inline float h_##name(float a, float b) { return fn(a, b); }                                             \
    inline float2 h_##name(float2 a, float2 b) { return float2(fn(a.x, b.x), fn(a.y, b.y)); }                \
    inline float3 h_##name(float3 a, float3 b) { return float3(fn(a.x, b.x), fn(a.y, b.y), fn(a.z, b.z)); }  \
    inline float4 h_##name(float4 a, float4 b)                                                               \
    { return float4(fn(a.x, b.x), fn(a.y, b.y), fn(a.z, b.z), fn(a.w, b.w)); }                               \
    inline float2 h_##name(float2 a, float b) { return h_##name(a, float2(b)); }                             \
    inline float3 h_##name(float3 a, float b) { return h_##name(a, float3(b)); }                             \
    inline float4 h_##name(float4 a, float b) { return h_##name(a, float4(b)); }                             \
    inline float2 h_##name(float a, float2 b) { return h_##name(float2(a), b); }                             \
    inline float3 h_##name(float a, float3 b) { return h_##name(float3(a), b); }                             \
    inline float4 h_##name(float a, float4 b) { return h_##name(float4(a), b); }
inline float f_min(float a, float b) { return a < b ? a : b; }
inline float f_max(float a, float b) { return a > b ? a : b; }
inline float f_pow(float a, float b) { return std::pow(a, b); }
inline float f_atan2(float a, float b) { return std::atan2(a, b); }
inline float f_fmod(float a, float b) { return std::fmod(a, b); }
inline float f_step(float edge, float x) { return x >= edge ? 1.0f : 0.0f; }
H_BINARY(min, f_min)
H_BINARY(max, f_max)
H_BINARY(pow, f_pow)
H_BINARY(atan2, f_atan2)
H_BINARY(fmod, f_fmod)
H_BINARY(step, f_step)
inline int h_min(int a, int b) { return a < b ? a : b; }
inline int h_max(int a, int b) { return a > b ? a : b; }

inline float h_clamp(float x, float lo, float hi) { return f_min(f_max(x, lo), hi); }
inline float2 h_clamp(float2 x, float lo, float hi) { return h_min(h_max(x, lo), hi); }
inline float3 h_clamp(float3 x, float lo, float hi) { return h_min(h_max(x, lo), hi); }
inline float4 h_clamp(float4 x, float lo, float hi) { return h_min(h_max(x, lo), hi); }
inline float3 h_clamp(float3 x, float3 lo, float3 hi) { return h_min(h_max(x, lo), hi); }
inline int h_clamp(int x, int lo, int hi) { return x < lo ? lo : (x > hi ? hi : x); }

inline float f_lerp(float a, float b, float t) { return a + (b - a) * t; }
inline float h_lerp(float a, float b, float t) { return f_lerp(a, b, t); }
inline float2 h_lerp(float2 a, float2 b, float t) { return a + (b - a) * t; }
inline float3 h_lerp(float3 a, float3 b, float t) { return a + (b - a) * t; }
inline float4 h_lerp(float4 a, float4 b, float t) { return a + (b - a) * t; }
inline float2 h_lerp(float2 a, float2 b, float2 t) { return a + (b - a) * t; }
inline float3 h_lerp(float3 a, float3 b, float3 t) { return a + (b - a) * t; }
inline float4 h_lerp(float4 a, float4 b, float4 t) { return a + (b - a) * t; }

inline float f_smoothstep(float a, float b, float x)
{
    float t = f_saturate((x - a) / (b - a));
    return t * t * (3.0f - 2.0f * t);
}
inline float h_smoothstep(float a, float b, float x) { return f_smoothstep(a, b, x); }
inline float2 h_smoothstep(float a, float b, float2 x) { return float2(f_smoothstep(a, b, x.x), f_smoothstep(a, b, x.y)); }
inline float3 h_smoothstep(float a, float b, float3 x)
{
    return float3(f_smoothstep(a, b, x.x), f_smoothstep(a, b, x.y), f_smoothstep(a, b, x.z));
}

inline float h_dot(float2 a, float2 b) { return a.x * b.x + a.y * b.y; }
inline float h_dot(float3 a, float3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline float h_dot(float4 a, float4 b) { return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; }
inline float h_length(float2 a) { return std::sqrt(h_dot(a, a)); }
inline float h_length(float3 a) { return std::sqrt(h_dot(a, a)); }
inline float h_length(float4 a) { return std::sqrt(h_dot(a, a)); }
inline float h_length(float a) { return std::fabs(a); }
inline float h_distance(float3 a, float3 b) { return h_length(a - b); }
inline float h_distance(float2 a, float2 b) { return h_length(a - b); }
inline float2 h_normalize(float2 a) { return a / h_length(a); }
inline float3 h_normalize(float3 a) { return a / h_length(a); }
inline float4 h_normalize(float4 a) { return a / h_length(a); }
inline float3 h_cross(float3 a, float3 b)
{
    return float3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}
inline float3 h_reflect(float3 i, float3 n) { return i - n * (2.0f * h_dot(i, n)); }
inline float3 h_refract(float3 i, float3 n, float eta)
{
    float k = 1.0f - eta * eta * (1.0f - h_dot(n, i) * h_dot(n, i));
    return k < 0.0f ? float3(0.0f) : i * eta - n * (eta * h_dot(n, i) + std::sqrt(k));
}
inline bool h_any(float x) { return x != 0.0f; }
inline float h_mad(float a, float b, float c) { return a * b + c; }
inline float3 h_mad(float3 a, float3 b, float3 c) { return a * b + c; }
inline bool h_isnan(float x) { return std::isnan(x); }

// --- textures and samplers (a frame and a depth buffer the preview fills)
struct SamplerState
{
    bool linear = false;
};
struct Texture2D
{
    // level 0 is the picture, the others are made by halving it (box filter) when mips are built
    struct Level
    {
        std::vector<float> rgba;
        int w = 0, h = 0;
    };
    std::vector<Level> levels;
    const float* rgba = nullptr;  // level 0, when it is not in levels
    int w = 0, h = 0;
    void buildMips()
    {
        levels.clear();
        Level base;
        base.w = w;
        base.h = h;
        base.rgba.assign(rgba, rgba + size_t(w) * h * 4);
        levels.push_back(std::move(base));
        while (levels.back().w > 1 || levels.back().h > 1)
        {
            const Level& up = levels.back();
            Level next;
            next.w = std::max(1, up.w / 2);
            next.h = std::max(1, up.h / 2);
            next.rgba.assign(size_t(next.w) * next.h * 4, 0.0f);
            for (int y = 0; y < next.h; ++y)
                for (int x = 0; x < next.w; ++x)
                    for (int c = 0; c < 4; ++c)
                    {
                        float sum = 0.0f;
                        for (int dy = 0; dy < 2; ++dy)
                            for (int dx = 0; dx < 2; ++dx)
                            {
                                const int sx = std::min(x * 2 + dx, up.w - 1), sy = std::min(y * 2 + dy, up.h - 1);
                                sum += up.rgba[(size_t(sy) * up.w + sx) * 4 + c];
                            }
                        next.rgba[(size_t(y) * next.w + x) * 4 + c] = sum * 0.25f;
                    }
            levels.push_back(std::move(next));
        }
    }
    float4 texel(int level, int x, int y) const
    {
        const float* data = levels.empty() ? rgba : levels[level].rgba.data();
        const int lw = levels.empty() ? w : levels[level].w, lh = levels.empty() ? h : levels[level].h;
        x = std::min(std::max(x, 0), lw - 1);
        y = std::min(std::max(y, 0), lh - 1);
        const float* p = data + (size_t(y) * lw + x) * 4;
        return float4(p[0], p[1], p[2], p[3]);
    }
    float4 sampleAt(const SamplerState& s, float2 uv, int level) const
    {
        const int lw = levels.empty() ? w : levels[level].w, lh = levels.empty() ? h : levels[level].h;
        if (!s.linear)
            return texel(level, int(std::floor(uv.x * lw)), int(std::floor(uv.y * lh)));
        const float fx = uv.x * lw - 0.5f, fy = uv.y * lh - 0.5f;
        const int x0 = int(std::floor(fx)), y0 = int(std::floor(fy));
        const float tx = fx - x0, ty = fy - y0;
        return h_lerp(h_lerp(texel(level, x0, y0), texel(level, x0 + 1, y0), tx),
                      h_lerp(texel(level, x0, y0 + 1), texel(level, x0 + 1, y0 + 1), tx), ty);
    }
    float4 SampleLevel(const SamplerState& s, float2 uv, float lod) const
    {
        if (levels.size() < 2 || lod <= 0.0f)
            return sampleAt(s, uv, 0);
        const float l = std::min(lod, float(levels.size() - 1));
        const int l0 = int(std::floor(l)), l1 = std::min(l0 + 1, int(levels.size() - 1));
        return h_lerp(sampleAt(s, uv, l0), sampleAt(s, uv, l1), l - l0);
    }
};
struct Texture2DF
{
    const float* r = nullptr;
    int w = 0, h = 0;
    float SampleLevel(const SamplerState&, float2 uv, float) const
    {
        int x = std::min(std::max(int(std::floor(uv.x * w)), 0), w - 1);
        int y = std::min(std::max(int(std::floor(uv.y * h)), 0), h - 1);
        return r[size_t(y) * w + x];
    }
};
