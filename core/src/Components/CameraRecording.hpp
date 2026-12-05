#pragma once
#include "Utilities/AtomicJsonFile.hpp"
#include <array>
#include <map>
#include <memory>
#include <set>
#include <optional>
#include <cmath>
#include <vector>

namespace IWXMVM::Components
{
    struct RecordingRig
    {
        std::string model;
        std::vector<std::string> bones;
    };
    struct RecordedCharacter
    {
        std::uint32_t id;
        std::shared_ptr<const RecordingRig> rig;
        std::vector<std::array<float,12>> worldBones;
    };
    struct RecordedCameraFrame
    {
        std::array<float,7> camera; // 4:3 horizontal field of view, position, pitch/yaw/roll
        std::uint32_t actorTick;
        std::vector<RecordedCharacter> characters;
        std::optional<std::uint32_t> timelineTick;
    };

    inline std::size_t WriteCameraRecording(const std::filesystem::path& file, int fps,
                                     const std::vector<RecordedCameraFrame>& frames)
    {
        if (frames.empty() || frames.size() > 1000000 || fps <= 0)
            throw std::runtime_error("Invalid T6GR frame count or sample rate.");
        std::set<std::uint32_t> writtenCharacters;
        AtomicJsonFile::WriteStream(file, [&](std::ostream& out) {
            auto word = [&](std::uint32_t value) { out.write(reinterpret_cast<const char*>(&value), 4); };
            std::map<std::string, std::uint32_t> models;
            std::map<std::string, std::int16_t> bones;
            std::set<const RecordingRig*> rigs;
            for (const auto& frame : frames)
                for (const auto& character : frame.characters)
                {
                    if (!character.rig || character.worldBones.size() != character.rig->bones.size() ||
                        character.worldBones.empty() || character.worldBones.size() > 255)
                        throw std::runtime_error("Unrepresentable T6GR character rig.");
                    if (!rigs.insert(character.rig.get()).second) continue;
                    const auto& rig = *character.rig;
                    if (rig.model.empty() || rig.model.find_first_of("/\\") != std::string::npos || rig.model.find(char(0)) != std::string::npos)
                        throw std::runtime_error("Invalid T6GR model name.");
                    models.try_emplace(rig.model, static_cast<std::uint32_t>(models.size()));
                    std::set<std::string> unique;
                    for (const auto& name : rig.bones)
                    {
                        if (name.empty() || name.find(char(0)) != std::string::npos || !unique.insert(name).second)
                            throw std::runtime_error("Missing or duplicate T6GR bone name.");
                        if (!bones.contains(name) && bones.size() >= 32768)
                            throw std::runtime_error("T6GR bone dictionary is full.");
                        bones.try_emplace(name, static_cast<std::int16_t>(bones.size()));
                    }
                }
            auto dictionary = [&](const auto& names) {
                word(static_cast<std::uint32_t>(names.size()));
                for (const auto& [name, id] : names)
                {
                    out.write(reinterpret_cast<const char*>(&id), sizeof(id));
                    out.write(name.c_str(), name.size()+1);
                }
            };
            word(0x101); dictionary(models); dictionary(bones); word(fps); word(static_cast<std::uint32_t>(frames.size()));
            std::vector<std::uint32_t> ticks;
            ticks.reserve(frames.size());
            for (const auto& frame : frames)
            {
                for (float value : frame.camera)
                    if (!std::isfinite(value)) throw std::runtime_error("Non-finite recorded camera sample.");
                if (!(frame.camera[0] > 0 && frame.camera[0] < 180))
                    throw std::runtime_error("Invalid recorded field of view.");
                out.write(reinterpret_cast<const char*>(frame.camera.data()), 7 * sizeof(float));
                word(static_cast<std::uint32_t>(frame.characters.size()));
                for (const auto& character : frame.characters)
                {
                    writtenCharacters.insert(character.id);
                    word(character.id);
                    out.put(0); // T6GR player/character track
                    word(1); word(models.at(character.rig->model));
                    out.put(static_cast<char>(character.worldBones.size()));
                    for (std::size_t j = 0; j < character.worldBones.size(); ++j)
                    {
                        const auto bone = bones.at(character.rig->bones[j]);
                        out.write(reinterpret_cast<const char*>(&bone), sizeof(bone));
                        const auto& transform = character.worldBones[j];
                        for (float v : transform)
                            if (!std::isfinite(v)) throw std::runtime_error("Non-finite recorded bone transform.");
                        out.write(reinterpret_cast<const char*>(transform.data()), 12*sizeof(float));
                    }
                }
                ticks.push_back(frame.actorTick);
            }
            auto document = nlohmann::json{{"schema",1},{"actors",nlohmann::json::array()},
                                                  {"frame_ticks",std::move(ticks)}};
            if (frames.front().timelineTick)
            {
                auto& timeline = document["timeline_ticks"] = nlohmann::json::array();
                for (const auto& frame : frames) timeline.push_back(frame.timelineTick.value());
            }
            const auto metadata = document.dump();
            out.write("IRIS",4); word(static_cast<std::uint32_t>(metadata.size()));
            out.write(metadata.data(),metadata.size());
        });
        return writtenCharacters.size();
    }
}
