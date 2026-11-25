// OpenAssetTools' table of zone loaders with only Call of Duty 4's and Modern Warfare 2's: the others read nothing
#include "Loading/IZoneLoaderFactory.h"

#include "Game/IW3/ZoneLoaderFactoryIW3.h"
#include "Game/IW4/ZoneLoaderFactoryIW4.h"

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
    static const NoZoneLoaderFactory none;
    if (game == GameId::IW3)
        return &iw3;
    if (game == GameId::IW4)
        return &iw4;
    return &none;
}
