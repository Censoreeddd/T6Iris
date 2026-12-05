#pragma once
#include "AnimationFrame.h"
#include "IrisTimeline.h"
#include <filesystem>
#include <fstream>
#include <map>
#include <stdexcept>
#include <limits>
#include <set>

namespace workbench::capture
{
    // Writes frames to disk as they arrive. Finalization streams the spool into
    // the container after its dictionaries. Only the small cue clock stays in RAM.
    class AnimationWriter
    {
    public:
        void Open(const std::filesystem::path& directory, int fps, ActorCues cues = {})
        {
            if (spool_.is_open()) throw std::logic_error("A take is already open.");
            if (fps < 1 || fps > 1000) throw std::invalid_argument("Invalid capture FPS.");
            directory_ = directory;
            fps_ = fps;
            frames_ = 0;
            committedBytes_ = 0;
            failed_ = false;
            models_.clear();
            bones_.clear();
            timeline_.Open(std::move(cues));
            const auto path = directory_ / "animation.frames.partial";
            if (std::filesystem::exists(path) || std::filesystem::exists(directory_ / "animation.t6gr"))
                throw std::runtime_error("Take directory already contains animation data.");
            spool_.exceptions(std::ios::goodbit);
            spool_.clear();
            spool_.exceptions(std::ios::badbit | std::ios::failbit);
            spool_.open(path, std::ios::binary | std::ios::trunc);
        }

        void Append(const AnimationFrame& frame)
        {
            if (!spool_.is_open()) throw std::logic_error("No recording is open.");
            if (failed_) throw std::logic_error("Recording stopped after an output failure.");
            if (!frame.projection.Valid() || frame.camera[0] <= 0 || frame.camera[0] >= 180)
                throw std::runtime_error("Invalid camera projection.");
            for (float value : frame.camera) RequireFinite(value);
            if (frame.entities.size() > 2049) throw std::runtime_error("Entity limit exceeded.");
            // Validate the entire sample before writing any of its bytes.
            std::set<std::string> newBoneNames;
            std::set<std::pair<std::uint8_t,std::int32_t>> entityIds;
            for (const auto& entity : frame.entities)
            {
                if (!entityIds.emplace(entity.category,entity.id).second)
                    throw std::runtime_error("Duplicate entity ID "+std::to_string(entity.id)+" in category "+std::to_string(entity.category)+" within a frame.");
                if (entity.category > 5 || entity.models.size() > 255)
                    throw std::runtime_error("Invalid entity category or model count.");
                for (const auto& model : entity.models)
                {
                    RequireName(model.name);
                    if (model.bones.size() > 255) throw std::runtime_error("Bone limit exceeded.");
                    std::map<std::string, bool> seen;
                    for (const auto& bone : model.bones)
                    {
                        RequireName(bone.name);
                        if (!bones_.count(bone.name)) newBoneNames.insert(bone.name);
                        if (!seen.emplace(bone.name, true).second)
                            throw std::runtime_error("Duplicate bone name within a model.");
                        for (float value : bone.pose) RequireFinite(value);
                    }
                }
            }
            if (bones_.size() + newBoneNames.size() > 32767)
                throw std::runtime_error("Bone dictionary is full.");
            if (frames_ == (std::numeric_limits<std::int32_t>::max)())
                throw std::runtime_error("Take frame limit reached.");
            try
            {
                timeline_.Prepare(frame);
                for (float value : frame.camera) Write(spool_, value);
                Write(spool_, static_cast<std::int32_t>(frame.entities.size()));
                for (const auto& entity : frame.entities)
                {
                    Write(spool_, entity.id);
                    Write(spool_, entity.category);
                    Write(spool_, static_cast<std::int32_t>(entity.models.size()));
                    for (const auto& model : entity.models)
                    {
                        Write(spool_, ModelId(model.name));
                        Write(spool_, static_cast<std::uint8_t>(model.bones.size()));
                        for (const auto& bone : model.bones)
                        {
                            Write(spool_, BoneId(bone.name));
                            for (float value : bone.pose) Write(spool_, value);
                        }
                    }
                }
                spool_.flush();
                committedBytes_ = static_cast<std::uint64_t>(spool_.tellp());
                ++frames_;
            }
            catch (...)
            {
                failed_ = true;
                throw;
            }
        }

        void Finish()
        {
            if (!spool_.is_open()) return;
            // A failed write can leave an incomplete sample at the end. Keep
            // the successfully committed prefix, never publish that tail.
            spool_.exceptions(std::ios::goodbit);
            spool_.clear();
            spool_.close();
            if (frames_ == 0)
            {
                std::filesystem::remove(directory_ / "animation.frames.partial");
                return;
            }
            const auto temporary = directory_ / "animation.t6gr.partial";
            std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
            output.exceptions(std::ios::badbit | std::ios::failbit);
            Write(output, std::uint32_t{0x101});
            Dictionary(output, models_);
            Dictionary(output, bones_);
            Write(output, fps_);
            Write(output, frames_);
            std::ifstream input(directory_ / "animation.frames.partial", std::ios::binary);
            input.exceptions(std::ios::badbit);
            if (!input) throw std::runtime_error("Animation spool could not be reopened.");
            std::array<char, 65536> buffer{};
            auto remaining = committedBytes_;
            while (remaining)
            {
                const auto count = static_cast<std::streamsize>((std::min)(remaining, static_cast<std::uint64_t>(buffer.size())));
                input.read(buffer.data(), count);
                if (input.gcount() != count) throw std::runtime_error("Animation spool is truncated.");
                output.write(buffer.data(), count);
                remaining -= static_cast<std::uint64_t>(count);
            }
            input.close();
            const auto metadata = timeline_.Encode(frames_);
            output.write("IRIS", 4);
            Write(output, static_cast<std::uint32_t>(metadata.size()));
            output.write(metadata.data(), metadata.size());
            output.flush();
            output.close();
            std::filesystem::rename(temporary, directory_ / "animation.t6gr");
            std::error_code ignored;
            std::filesystem::remove(directory_ / "animation.frames.partial", ignored);
        }

        int FrameCount() const { return frames_; }
        const auto& Models() const { return models_; }

    private:
        template<class T> static void Write(std::ostream& file, const T& value)
        {
            // Redacted's supported Windows x86 host is little-endian.
            file.write(reinterpret_cast<const char*>(&value), sizeof(value));
        }
        template<class T> static void Dictionary(std::ostream& file, const std::map<std::string, T>& entries)
        {
            Write(file, static_cast<std::int32_t>(entries.size()));
            for (const auto& entry : entries)
            {
                Write(file, entry.second);
                file.write(entry.first.c_str(), entry.first.size() + 1);
            }
        }
        static void RequireFinite(float value)
        {
            if (!std::isfinite(value)) throw std::runtime_error("Non-finite animation sample.");
        }
        static void RequireName(const std::string& name)
        {
            if (name.empty() || name.size() > 4096 || name.find('\0') != std::string::npos)
                throw std::runtime_error("Invalid model or bone name.");
        }
        std::uint32_t ModelId(const std::string& name)
        {
            return models_.emplace(name, static_cast<std::uint32_t>(models_.size() + 1)).first->second;
        }
        std::int16_t BoneId(const std::string& name)
        {
            const auto found = bones_.find(name);
            if (found != bones_.end()) return found->second;
            if (bones_.size() >= 32767) throw std::runtime_error("Bone dictionary is full.");
            return bones_.emplace(name, static_cast<std::int16_t>(bones_.size() + 1)).first->second;
        }
        std::filesystem::path directory_;
        IrisTimeline timeline_;
        std::ofstream spool_;
        std::map<std::string, std::uint32_t> models_;
        std::map<std::string, std::int16_t> bones_;
        std::int32_t fps_ = 60;
        std::int32_t frames_ = 0;
        std::uint64_t committedBytes_ = 0;
        bool failed_ = false;
    };
}
