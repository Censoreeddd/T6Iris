#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>
#include "Projection.h"

namespace workbench::capture
{
    struct BoneSample
    {
        std::string name;
        // World position, followed by the three orientation axes, in game units.
        std::array<float, 12> pose{};
    };
    struct ModelSample
    {
        std::string name;
        std::vector<BoneSample> bones;
        std::vector<std::string> hiddenBones;
    };
    struct EntitySample
    {
        std::int32_t id = 0;
        std::uint8_t category = 0;
        std::vector<ModelSample> models;
        bool cameraHidden = false;
    };
    struct AnimationFrame
    {
        std::array<float, 7> camera{};
        Projection projection{};
        std::array<float, 9> cameraAxes{};
        std::uint32_t demoTick = 0;
        std::int32_t povClient = -1;
        std::uint32_t actorTick = 0;
        std::vector<EntitySample> entities;
        std::vector<std::string> shotRecords;  // JSON shot records observed before this sample was accepted.
        std::vector<std::string> engineRecords;
    };
}
