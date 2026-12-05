#pragma once

#include "Mod.hpp"
#include "Components/Actors.hpp"
#include "Components/CaptureManager.hpp"
#include "Components/ExternalPropSnapshot.hpp"
#include "Components/ExternalPropMotion.hpp"
#include "Components/Playback.hpp"
#include "Components/Props.hpp"
#include "Configuration/PreferencesConfiguration.hpp"
#include "UI/Toasts.hpp"
#include "Utilities/AtomicJsonFile.hpp"
#include "Utilities/MathUtils.hpp"
#include "Utilities/PathUtils.hpp"

namespace IWXMVM::UI
{
    inline void ExportExternalPropSnapshot()
    {
        using namespace Components;
        const auto& capture = CaptureManager::Get();
        if (Mod::GetGameInterface()->GetGameState() != Types::GameState::InDemo || Actors::IsSceneLoadPending() ||
            capture.IsCapturing() || capture.IsRestarting())
        {
            Toasts::Show("Open a film and finish recording before exporting prop placements.");
            return;
        }
        try
        {
            const auto demo = Mod::GetGameInterface()->GetDemoInfo();
            const auto actorTick = Playback::GetActorTick();
            const auto timelineTick = Playback::GetTimelineTick();
            const auto instances = ExternalPropSnapshot::Collect(Actors::GetActors(), demo.path, actorTick, timelineTick,
                                                                  Props::WithKeyedPlacementNow, MathUtils::AnglesToAxis);
            if (instances.empty())
            {
                Toasts::Show("No visible external OBJ props at this frame.");
                return;
            }
            const auto path = PathUtils::OpenFileDialogWide(true, OFN_EXPLORER | OFN_PATHMUSTEXIST |
                OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR, L"OBJ placements (*.json)\0*.json\0", L"json",
                PreferencesConfiguration::Get().captureOutputDirectory);
            if (path)
            {
                AtomicJsonFile::Write(*path, ExternalPropSnapshot::Serialize(demo.name, actorTick, timelineTick,
                                                                            instances, *path));
                Toasts::Show(std::format("Exported {} OBJ placements at tick {}", instances.size(), timelineTick));
            }
        }
        catch (const std::exception& error)
        {
            LOG_ERROR("OBJ placement export failed: {}", error.what());
            Toasts::Show(std::string("OBJ placement export failed: ") + error.what());
        }
    }

    inline void ExportExternalPropMotion()
    {
        auto& manager = Components::CaptureManager::Get();
        if (Mod::GetGameInterface()->GetGameState() != Types::GameState::InDemo ||
            Components::Actors::IsSceneLoadPending() || manager.IsCapturing() || manager.IsRestarting()) return;
        try
        {
            const auto demo = Mod::GetGameInterface()->GetDemoInfo();
            const auto& range = manager.GetCaptureSettings();
            const auto directory = PreferencesConfiguration::Get().captureOutputDirectory;
            const auto take = PathUtils::OpenFileDialogWide(false, OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR,
                L"T6GR recording (*.t6gr)\0*.t6gr\0", L"t6gr", directory);
            if (!take) return;
            const auto out = PathUtils::OpenFileDialogWide(true, OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR,
                L"Animated OBJ props (*.json)\0*.json\0", L"json", take->parent_path());
            if (!out) return;
            if (out->extension() != L".json") throw std::runtime_error("Choose a .json file for animated OBJ props.");
            const auto tracks = Components::Props::GetKeys();
            const auto spans = Components::Playback::GetFrozenSpans();
            const auto count = Components::ExternalPropMotion::Write(*out, demo.name, demo.path,
                Components::Actors::GetActors(), tracks ? *tracks : Components::Props::AllKeys{},
                spans ? std::span<const Types::FrozenSpan>(*spans) : std::span<const Types::FrozenSpan>{},
                range.startTick, range.endTick, *take, MathUtils::AnglesToAxis);
            Toasts::Show(std::format("Exported {} animated OBJ props", count));
        }
        catch (const std::exception& error) { Toasts::Show(error.what()); }
    }
}
