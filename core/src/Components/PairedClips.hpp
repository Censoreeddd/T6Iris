#pragma once
#include "Types/Actor.hpp"
#include <algorithm>
#include <limits>

namespace IWXMVM::Components
{
    // Position an existing actor's partner clip on the same start tick. Keep both clips' authored speed.
    inline bool AlignPartnerClip(const Types::ActorClip& lead, Types::Actor& partner, std::uint32_t clipId)
    {
        auto clip = std::ranges::find(partner.clips, clipId, &Types::ActorClip::id);
        if (clip == partner.clips.end() || lead.anchor != Types::ActorAnchor::Time ||
            clip->anchor != Types::ActorAnchor::Time || lead.chain != Types::ActorChain::None ||
            clip->chain != Types::ActorChain::None || !clip->length ||
            clip->length > std::numeric_limits<std::uint32_t>::max() - lead.start) return false;
        const auto end = lead.start + clip->length;
        for (const auto& other : partner.clips)
            if (other.id != clipId && other.start < end && other.End() > lead.start) return false;
        clip->start = lead.start;
        std::ranges::stable_sort(partner.clips, {}, &Types::ActorClip::start);
        return true;
    }
}
