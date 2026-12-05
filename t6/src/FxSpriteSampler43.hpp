#pragma once

#include "SceneSampler43.hpp"
#include "Utilities/HookManager.hpp"

namespace IWXMVM::T6::GR::FxSprites
{
    // MP43's quad builder, independently verified by the native FX quad recorder.
    // Only primitives containing final CPU positions are suitable for this exporter.
    using Build = std::uint32_t(__cdecl*)(void*, void*, std::uint32_t, void*, const float*, const float*, const float*);
    inline Build original = nullptr;

    struct RawQuad
    {
        std::uint32_t sourceType;
        const char* material;
        std::uint32_t vertices[4][8];
        std::uint16_t indices[6];
    };

    inline bool ReadQuad(RawQuad* sample, const void* context, std::uint32_t index, const void* indices)
    {
        __try
        {
            const auto bytes = static_cast<const std::uint8_t*>(context);
            const auto definition = *reinterpret_cast<const std::uint8_t* const*>(bytes + 0x30);
            const auto type = definition[0xB8];
            if ((type > 2 && type != 4) || (*reinterpret_cast<const std::uint32_t*>(definition) & 0x10000))
                return false;
            sample->sourceType = type;
            sample->material = nullptr;
            if (definition[0xB9] == 1)
            {
                const auto material = *reinterpret_cast<const std::uint8_t* const*>(definition + 0xC4);
                if (material)
                    sample->material = *reinterpret_cast<const char* const*>(material);
            }
            const auto backend = *reinterpret_cast<const std::uint8_t* const*>(0x341D400);
            const auto mesh = *reinterpret_cast<const std::uint8_t* const*>(backend + 0xDEC00);
            const auto vertices = *reinterpret_cast<const std::uint8_t* const*>(mesh + 0x20);
            const auto base = index & 0xFFFF;
            if (!vertices || base > 65532 || *reinterpret_cast<const std::uint32_t*>(mesh + 0x24) != 32)
                return false;
            std::memcpy(sample->vertices, vertices + base * 32, sizeof(sample->vertices));
            std::memcpy(sample->indices, indices, sizeof(sample->indices));
            for (auto& vertex : sample->indices)
            {
                if (vertex < base || vertex >= base + 4)
                    return false;
                vertex = static_cast<std::uint16_t>(vertex - base);
            }
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    inline std::uint32_t __cdecl Capture(void* context, void* cache, std::uint32_t index, void* indices,
                                        const float* a, const float* b, const float* c)
    {
        auto& capture = Components::SceneExport::Get();
        const auto frame = capture.SpriteFrame();
        const auto result = original(context, cache, index, indices, a, b, c);
        RawQuad raw{};
        if (frame && frame == capture.SpriteFrame() && ReadQuad(&raw, context, index, indices))
        {
            try
            {
                Components::SceneExport::Sprite sprite;
                sprite.sourceType = raw.sourceType;
                for (unsigned i = 0; i < sprite.vertices.size(); ++i)
                    std::copy_n(raw.vertices[i], sprite.vertices[i].size(), sprite.vertices[i].begin());
                std::copy_n(raw.indices, sprite.indices.size(), sprite.indices.begin());
                if (raw.material)
                {
                    try { sprite.material = Name(raw.material); }
                    catch (const std::exception&) {}
                }
                capture.ObserveSprite(frame, std::move(sprite));
            }
            catch (const std::exception&)
            {
                // The optional exporter must not interrupt rendering.
            }
        }
        return result;
    }

    inline void Install()
    {
        constexpr std::array<std::uint8_t, 16> expected{
            0x83, 0xEC, 0x44, 0x8B, 0x44, 0x24, 0x50, 0x53, 0x56, 0x57, 0x50, 0xE8, 0x40, 0x5E, 0xF4, 0xFF};
        const auto base = SceneSampler43::GameBase();
        const auto address = base + 0x40C8C0;
        const auto* entry = reinterpret_cast<const void*>(address);
        if (base != 0x400000 || !Readable(entry, expected.size()) ||
            std::memcmp(entry, expected.data(), expected.size()) != 0)
            return;
        try
        {
            HookManager::CreateHook(address, reinterpret_cast<std::uintptr_t>(&Capture),
                                    reinterpret_cast<std::uintptr_t*>(&original));
            LOG_INFO("T6GR draw sprite capture is available.");
        }
        catch (const std::exception& error)
        {
            LOG_WARN("T6GR draw sprite capture is unavailable: {}", error.what());
        }
    }
}
