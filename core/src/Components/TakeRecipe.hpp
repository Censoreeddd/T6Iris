#pragma once

#include "Components/CaptureManager.hpp"

namespace IWXMVM::Components
{
    // Recording inputs for one completed take. Runtime pipe handles never leave CaptureManager.
    struct TakeRecipe
    {
        std::string filmName;
        std::uint32_t filmEndTick{};
        Camera::Mode camera{};
        Resolution actualRender{};
        CaptureSettings settings{};
        std::string sceneRevision;

        static TakeRecipe Make(const CaptureSettings& settings, Resolution actualRender,
                               const std::filesystem::path& film, std::uint32_t filmEndTick,
                               Camera::Mode camera, std::string sceneRevision = {});
        static TakeRecipe Read(const std::filesystem::path& path);
        void Write(const std::filesystem::path& path) const;

        bool MatchesFilm(const std::filesystem::path& film, std::uint32_t endTick) const;
        std::size_t StreamCount() const;
        std::string StreamName(std::size_t index) const;
        std::string StreamId(std::size_t index) const;
        CaptureSettings Select(std::size_t index) const;

        // Called when the user loads or starts a take, never once per UI or recorded frame.
        static std::string CurrentSceneRevision();

      private:
        std::string filmDigest;
        std::uintmax_t filmBytes{};
        void Validate() const;
    };
}
