#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <numeric>
#include <utility>
#include <vector>

namespace glassNormals {
using Vec = std::array<float, 3>;

inline Vec difference(Vec a, Vec b) { return {a[0]-b[0], a[1]-b[1], a[2]-b[2]}; }
inline float dot(Vec a, Vec b) { return a[0]*b[0] + a[1]*b[1] + a[2]*b[2]; }
inline Vec cross(Vec a, Vec b) { return {a[1]*b[2]-a[2]*b[1], a[2]*b[0]-a[0]*b[2], a[0]*b[1]-a[1]*b[0]}; }
inline Vec unit(Vec v) {
    const float lengthSquared = dot(v, v);
    if (!(lengthSquared > 1e-12f)) return {};
    const float scale = 1.0f / std::sqrt(lengthSquared);
    return {v[0]*scale, v[1]*scale, v[2]*scale};
}

inline std::vector<std::uint32_t> build(const std::vector<char>& positions) {
    static_assert(sizeof(Vec) == 12);
    std::vector<Vec> vertices(positions.size() / sizeof(Vec));
    std::memcpy(vertices.data(), positions.data(), positions.size());
    const std::size_t count = vertices.size();
    const std::size_t triangles = count / 3;
    std::vector<Vec> faces(triangles);
    std::vector<std::uint32_t> welded(count), parent(count);
    std::iota(parent.begin(), parent.end(), 0u);

    // Weld nearby exporter duplicates for connectivity. Corner normals only cross shared edges.
    std::map<std::array<long, 3>, std::uint32_t> points;
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto& p = vertices[i];
        const std::array key{std::lround(p[0]*128), std::lround(p[1]*128), std::lround(p[2]*128)};
        welded[i] = points.try_emplace(key, i).first->second;
    }
    auto root = [&](std::uint32_t corner) {
        while (corner != parent[corner]) {
            parent[corner] = parent[parent[corner]];
            corner = parent[corner];
        }
        return corner;
    };
    struct Edge { std::uint32_t low, high, firstCorner, secondCorner; };
    std::vector<Edge> edges;
    edges.reserve(count);
    for (std::uint32_t i = 0; i < count; i += 3) {
        faces[i/3] = unit(cross(difference(vertices[i+1], vertices[i]), difference(vertices[i+2], vertices[i])));
        for (std::uint32_t k = 0; k < 3; ++k) {
            auto a = i+k, b = i+(k+1)%3;
            if (welded[a] == welded[b]) continue;
            if (welded[a] > welded[b]) std::swap(a,b);
            edges.push_back({welded[a],welded[b],a,b});
        }
    }
    std::sort(edges.begin(),edges.end(),[](const Edge& a,const Edge& b) {
        return std::pair{a.low,a.high} < std::pair{b.low,b.high};
    });
    for (std::size_t start=0; start<edges.size();) {
        std::size_t end=start+1;
        while (end<edges.size() && edges[end].low==edges[start].low && edges[end].high==edges[start].high) ++end;
        // Preserve creases and avoid joining overlapping shells at non-manifold edges.
        if (end-start==2) {
            const auto& a=edges[start];
            const auto& b=edges[start+1];
            if (dot(faces[a.firstCorner/3],faces[b.firstCorner/3])>=0.8660254f) {
                parent[root(a.firstCorner)]=root(b.firstCorner);
                parent[root(a.secondCorner)]=root(b.secondCorner);
            }
        }
        start=end;
    }

    // Angle weighting keeps extra triangles on one side from tilting a shared normal.
    std::vector<Vec> totals(count);
    for (std::uint32_t i=0; i<count; ++i) {
        const auto begin=i-i%3;
        const auto a=unit(difference(vertices[begin+(i+1)%3],vertices[i]));
        const auto b=unit(difference(vertices[begin+(i+2)%3],vertices[i]));
        const float angle=std::acos(std::clamp(dot(a,b),-1.0f,1.0f));
        auto& sum=totals[root(i)];
        for (int axis=0; axis<3; ++axis) sum[axis]+=angle*faces[begin/3][axis];
    }

    std::vector<std::uint32_t> packed(count);
    for (std::uint32_t i=0; i<count; ++i) {
        const auto n=unit(totals[root(i)]);
        if (dot(n,n)<0.5f) continue;
        for (int axis=0; axis<3; ++axis) {
            const auto value=static_cast<std::uint32_t>(std::lround((std::clamp(n[axis],-1.0f,1.0f)+1.0f)*511.5f));
            packed[i]|=value<<(axis*10);
        }
        packed[i]|=1u<<30;
    }
    return packed;
}
}
