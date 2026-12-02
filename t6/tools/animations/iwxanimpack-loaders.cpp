// OpenAssetTools' table of zone loaders with only Call of Duty 4's, Modern Warfare 2's and 3's and Black Ops': the others
// read nothing
#include "Loading/IZoneLoaderFactory.h"

#include "Game/IW3/ZoneLoaderFactoryIW3.h"
#include "Game/IW4/ZoneLoaderFactoryIW4.h"
#include "Game/IW5/ZoneLoaderFactoryIW5.h"
#include "Game/T5/ZoneLoaderFactoryT5.h"

namespace
{
    class NoZoneLoaderFactory final : public IZoneLoaderFactory
    {
    public:
        [[nodiscard]] std::optional<ZoneLoaderInspectionResult> InspectZoneHeader(ZoneDataPeeking&) const override
        {
            return std::nullopt;
        }
        [[nodiscard]] std::unique_ptr<ZoneLoader> CreateLoaderForHeader(
            ZoneDataPeeking&, const std::string&, std::optional<std::unique_ptr<ProgressCallback>>) const override
        {
            return nullptr;
        }
    };
}  // namespace

const IZoneLoaderFactory* IZoneLoaderFactory::GetZoneLoaderFactoryForGame(GameId game)
{
    static const IW3::ZoneLoaderFactory iw3;
    static const IW4::ZoneLoaderFactory iw4;
    static const IW5::ZoneLoaderFactory iw5;
    static const T5::ZoneLoaderFactory t5;
    static const NoZoneLoaderFactory none;
    if (game == GameId::IW3)
        return &iw3;
    if (game == GameId::IW4)
        return &iw4;
    if (game == GameId::IW5)
        return &iw5;
    if (game == GameId::T5)
        return &t5;
    return &none;
}
