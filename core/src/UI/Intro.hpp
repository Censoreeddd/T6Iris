#pragma once

// The T6Iris intro as the editor first shows: the title in glitching, kinetic type over black (fragments of its
// letters, a huge stretched flash of the word, the letters settling with a red 6 and the credit typed under it), then
// fading into the editor. A click or a key skips it; Preferences can turn it off (preferences.uiIntro).
namespace IWXMVM::UI::Intro
{
    // once a frame, after the editor's windows: draws it over them while it plays
    void Draw();
    // whether it is playing (it takes the clicks while it is)
    bool IsPlaying();
}  // namespace IWXMVM::UI::Intro
