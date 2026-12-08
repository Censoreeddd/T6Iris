#pragma once

// The logo animation the plugin plays once as the game starts: frames of an animation with transparency, packed in
// the plugin's resources (T6IRIS_LOGO, see t6/res), drawn over the whole window and faded out when a key or button is
// pressed. A plugin without the resource plays nothing.
namespace IWXMVM::UI::IntroLogo
{
    // each frame, in the ImGui frame after the rest is drawn
    void Draw();

    // whether it is over (or won't play: switched off, or no logo in the plugin), for what waits for it
    bool IsDone();
}
