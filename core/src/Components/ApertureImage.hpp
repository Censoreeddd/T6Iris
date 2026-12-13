#pragma once
#include "StdInclude.hpp"

// The lens blur's aperture as a picture (Features_LensBlur): with the depth of field's Bokeh Shape set to Image, each
// out of focus light is blurred into the shape of this picture instead of a disc or a polygon: a heart, a star, a
// logo, a picture of the blades of a lens. What lets light through is the picture's brightness (a light shape on
// black), or its opacity where it has transparency; Invert takes the shape from the dark instead. The renderer
// (D3D11) reads the picture and makes the shape of it (see ApertureSamples), and says here why it couldn't.
namespace IWXMVM::Components::ApertureImage
{
    struct Settings
    {
        std::string imagePath;
        float rotation = 0.0f;  // degrees, counter-clockwise as it is seen, about the picture's middle
        bool invert = false;    // the dark of the picture is the shape (a dark shape on light)
    };
    Settings GetSettings();
    void SetSettings(const Settings& settings);
    // Why the picture at `path` couldn't be made an aperture (from the renderer): empty while it's fine or not tried yet
    void SetImageError(const std::string& path, const std::string& error);
    std::string GetImageError(const std::string& path);
}  // namespace IWXMVM::Components::ApertureImage
