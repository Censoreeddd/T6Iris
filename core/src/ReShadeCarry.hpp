#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>

#include "ReShade.hpp"

// What ReShade's menu leaves unsaved through a reload of its effects, and how the mod tells the end of one of ReShade's
// loads from a switch of preset. No ReShade runtime in it (ReShade.cpp calls it on the render thread), so the order
// of ReShade's events can be run in tests/actors-tests/ReShadeTests.cpp.
//
// ReShade loads the preset's file into its effects again after a reset of the device (a capture's render size) and
// after a reload of one effect, so what its menu set and didn't save (Auto Save off) goes back to the file's. The mod
// takes those values each frame (ReShade::Values), carries them over the load and gives them back once the new
// effects are listed, unless the preset was switched in the meantime, whose own values are the ones to have.
namespace IWXMVM::ReShade::Carrying
{
    // What the menu left unsaved, by id (the effects' handles change with each load)
    struct Carry
    {
        std::string preset;
        std::unordered_map<std::string, Value> uniforms;
        std::unordered_map<std::string, bool> techniques;

        bool Empty() const
        {
            return uniforms.empty() && techniques.empty();
        }
    };

    // Takes the frame before's values into the carry: those of the effects listed then (`before`, nothing before the
    // first read), when `last` is theirs. A load that hasn't made the effects yet lists none, and what the read
    // before it took stays for the one after.
    inline void Take(Carry& carry, const Effects* before, const Values& last)
    {
        if (!before || last.generation != before->generation || (before->uniforms.empty() && before->techniques.empty()))
            return;
        carry = {};
        carry.preset = before->presetPath;
        for (std::size_t i = 0; i < before->uniforms.size() && i < last.preset.size(); ++i)
            carry.uniforms[before->uniforms[i].id] = last.preset[i];
        for (std::size_t i = 0; i < before->techniques.size() && i < last.presetOn.size(); ++i)
            carry.techniques[before->techniques[i].id] = last.presetOn[i];
    }

    // What a read of the effects does with the carry: another preset's own values are the ones to have
    inline void Read(Carry& carry, bool presetSwitched, const Effects* before, const Values& last)
    {
        if (presetSwitched)
            carry = {};
        else
            Take(carry, before, last);
    }

    enum class Use
    {
        None,  // nothing carried
        Wait,  // the load hasn't made the effects yet
        Drop,  // they're another preset's
        Give,
    };

    // What to do with the carry once the effects are read: they're the same preset's, or not
    inline Use Check(const Carry& carry, const Effects& now)
    {
        if (carry.Empty())
            return Use::None;
        if (now.uniforms.empty() && now.techniques.empty())
            return Use::Wait;
        return carry.preset == now.presetPath ? Use::Give : Use::Drop;
    }

    // ReShade says reshade_set_current_preset_path for a switch of preset (its menu's list, "Reset all effects") and
    // also at the end of each load of its effects, once it has applied the preset's file to them. The event alone
    // doesn't tell which, so the mod follows the loads. ReShade's own order (update_effects) is:
    //   a load of all its effects: reshade_reloaded_effects with none listed, the files read over some frames, the
    //   preset applied (the values go back to the file's) and reshade_set_current_preset_path, the effects made one
    //   a frame, reshade_reloaded_effects again;
    //   a load of one effect: reshade_reloaded_effects, the preset applied and reshade_set_current_preset_path in the
    //   same present, the same two after it;
    //   a click in its menu: reshade_set_current_preset_path in the present's overlay, after the effects are drawn.
    struct PresetEvents
    {
        std::uint64_t present = 0;
        // a load of all its effects began (reshade_reloaded_effects with none listed) and hasn't applied the preset
        bool loadStarted = false;
        std::optional<std::uint64_t> reloaded;  // the present reshade_reloaded_effects came in last
        std::optional<std::uint64_t> drawn;     // the present ReShade drew its effects in last (reshade_begin_effects)
    };

    // A frame's EndScene, before ReShade's present: the events until the next come in that present
    inline void NextPresent(PresetEvents& events)
    {
        ++events.present;
    }

    // reshade_reloaded_effects; `ended` when it's the load's last (a technique is listed), not its start
    inline void Reloaded(PresetEvents& events, bool ended)
    {
        events.reloaded = events.present;
        events.loadStarted = !ended;
    }

    inline void Drawn(PresetEvents& events)
    {
        events.drawn = events.present;
    }

    // reshade_set_current_preset_path: whether it's the end of a load of the effects, which applied the preset's
    // file to them (a click comes after the effects were drawn, in the overlay)
    inline bool EndsLoad(PresetEvents& events)
    {
        const bool started = std::exchange(events.loadStarted, false);
        return started || (events.reloaded == events.present && events.drawn != events.present);
    }

    // Whether the values the menu left unsaved are still the ones to have after reshade_set_current_preset_path: at
    // the end of a load of the preset that was read, not a switch to another or a reset of its effects
    inline bool KeepsUnsaved(bool endsLoad, const std::string& known, const std::string& applied)
    {
        return endsLoad && (known.empty() || applied.empty() || known == applied);
    }
}  // namespace IWXMVM::ReShade::Carrying
