// A grid over the map that gives every point its own most important glowing surfaces, whatever the camera looks at.
// The plugin publishes all light groups with their live colour ("Local\BO2RT_AllLights", 16 floats each); a worker thread
// ranks them for every grid cell now and then, and the shader (helper.hlsl, lightsAt / lightAt) reads the cell's list.
#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <thread>
#include <utility>
#include <vector>

namespace lightgrid {

constexpr uint32_t MAX_LIGHTS = 8192;
constexpr uint32_t MAX_CELLS = 8192;
constexpr uint32_t PER_CELL = 128;     // the shader's loop limit
constexpr uint32_t FADE_FROM = 96;     // in a full list the last ranks fade out, so neighbouring cells differ only faintly
constexpr uint32_t HEADER = 32;        // origin xyz, cell size | cells x, y, z, ready
constexpr uint64_t BYTES = HEADER + (uint64_t)MAX_CELLS * 8 + (uint64_t)MAX_CELLS * PER_CELL * 4;

struct Shared { uint32_t seq, count, pad[2]; float data[MAX_LIGHTS * 16]; };

struct Builder {
    std::thread worker;
    std::atomic<bool> done{false};
    bool busy = false;
    std::vector<float> input;       // snapshot of the lights the worker ranks
    std::vector<float> brightness;  // each light's brightness, eased over rebuilds: animated screens must not reshuffle the lists
    std::vector<uint32_t> output;

    ~Builder() { if (worker.joinable()) worker.join(); }

    void start(const float* lights, uint32_t count) {
        if (busy || !count) return;
        input.assign(lights, lights + (size_t)count * 16);
        busy = true; done = false;
        worker = std::thread([this] { build(); done = true; });
    }
    // true once, when a new grid is ready in 'output'
    bool finished() {
        if (!busy || !done) return false;
        worker.join(); busy = false;
        return true;
    }
    void build() {
        const uint32_t count = (uint32_t)(input.size() / 16);
        const bool fresh = brightness.size() != count;
        brightness.resize(count);
        float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
        for (uint32_t i = 0; i < count; ++i) {
            const float* l = input.data() + (size_t)i * 16;
            for (int k = 0; k < 3; ++k) { lo[k] = (std::min)(lo[k], l[k]); hi[k] = (std::max)(hi[k], l[k]); }
            const float now = 0.299f * l[8] + 0.587f * l[9] + 0.114f * l[10];
            brightness[i] = fresh ? now : brightness[i] + (now - brightness[i]) * 0.25f;
        }
        for (int k = 0; k < 3; ++k) { lo[k] -= 256.0f; hi[k] += 256.0f; }
        float size = 160.0f;
        uint32_t dims[3];
        for (;;) {
            for (int k = 0; k < 3; ++k) dims[k] = (std::max)(1u, (uint32_t)std::ceil((hi[k] - lo[k]) / size));
            if ((uint64_t)dims[0] * dims[1] * dims[2] <= MAX_CELLS) break;
            size *= 1.15f;
        }
        const uint32_t cells = dims[0] * dims[1] * dims[2];
        std::vector<std::vector<uint32_t>> lists(cells);
        std::atomic<uint32_t> next{0};
        auto rank = [&] {
            std::vector<std::pair<float, uint32_t>> scores;
            for (uint32_t cell = next++; cell < cells; cell = next++) {
                const uint32_t at[3] = {cell % dims[0], (cell / dims[0]) % dims[1], cell / (dims[0] * dims[1])};
                float low[3], middle[3];
                for (int k = 0; k < 3; ++k) { low[k] = lo[k] + at[k] * size; middle[k] = low[k] + size * 0.5f; }
                scores.clear();
                for (uint32_t i = 0; i < count; ++i) {
                    const float* l = input.data() + (size_t)i * 16;
                    const float area = l[7];
                    float far2 = 0;   // from the light to the nearest point of the cell
                    for (int k = 0; k < 3; ++k) { const float d = (std::max)({low[k] - l[k], l[k] - low[k] - size, 0.0f}); far2 += d * d; }
                    if (area < 0) {
                        const float fade=(std::max)(0.0f,1.0f-std::sqrt(far2)/-area);
                        if(fade>0) scores.emplace_back(brightness[i]*fade*fade/(1.0f+far2*0.00006f),i);
                        continue;
                    }
                    float score = area * (0.002f + brightness[i]) / (far2 + area + size * size * 0.25f);
                    if(l[11]<0) score*=0.12f;  // paired meshes only supply a mirror image
                    // a light that faces well away from the whole cell gives it nothing
                    const float facing = std::sqrt(l[4] * l[4] + l[5] * l[5] + l[6] * l[6]);
                    if (facing > 0.5f * (std::max)(area, 1e-3f) || facing > 0.5f) {
                        const float to[3] = {middle[0] - l[0], middle[1] - l[1], middle[2] - l[2]};
                        const float along = (to[0] * l[4] + to[1] * l[5] + to[2] * l[6]) / facing;
                        if (along < -size) score *= 0.1f;
                    }
                    scores.emplace_back(score, i);
                }
                const uint32_t keep = std::min<uint32_t>(PER_CELL, (uint32_t)scores.size());
                std::partial_sort(scores.begin(), scores.begin() + keep, scores.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
                auto& list = lists[cell];
                list.resize(keep);
                for (uint32_t k = 0; k < keep; ++k) {
                    const float fade = scores.size() > PER_CELL && k >= FADE_FROM ? (float)(PER_CELL - k) / (PER_CELL - FADE_FROM + 1) : 1.0f;
                    list[k] = scores[k].second | ((uint32_t)(fade * 65535.0f + 0.5f) << 16);
                }
            }
        };
        {   // a few threads: the map has thousands of cells and lights
            const unsigned threads = (std::clamp)(std::thread::hardware_concurrency() / 2, 1u, 6u);
            std::vector<std::thread> team;
            for (unsigned t = 1; t < threads; ++t) team.emplace_back(rank);
            rank();
            for (auto& t : team) t.join();
        }
        size_t entries = 0;
        for (const auto& list : lists) entries += list.size();
        output.assign((HEADER + (size_t)cells * 8) / 4 + entries, 0);
        const float origin[4] = {lo[0], lo[1], lo[2], size};
        std::memcpy(output.data(), origin, 16);
        output[4] = dims[0]; output[5] = dims[1]; output[6] = dims[2]; output[7] = 1;
        size_t word = (HEADER + (size_t)cells * 8) / 4;
        for (uint32_t cell = 0; cell < cells; ++cell) {
            output[HEADER / 4 + cell * 2] = (uint32_t)(word * 4);
            output[HEADER / 4 + cell * 2 + 1] = (uint32_t)lists[cell].size();
            if (!lists[cell].empty()) std::memcpy(output.data() + word, lists[cell].data(), lists[cell].size() * 4);
            word += lists[cell].size();
        }
    }
};

}  // namespace lightgrid
