#pragma once

namespace IWXMVM::Components
{
    namespace KeyframeSerializer
    {
        void Write(std::filesystem::path path);
        void Read(std::filesystem::path path, bool requireDemoMatch = false);

        // the keyframes of this demo, for the next session
        void WriteRecent();
        void ReadRecent();
        // Saves them for the next session half a second after the last change, so a drag doesn't write the file every
        // frame: WriteRecentIfChanged writes them once that long has passed, or at once with now
        void WriteRecentSoon();
        void WriteRecentIfChanged(bool now = false);

        // In BO2, the keys go inside the demo's file too, for anyone with the mod who plays it (DemoFile): those it
        // carries are read once it's known (ReadRecent, or this, each frame, for a file found after the demo started:
        // returns whether keys were read then), and this PC's put in it only then
        bool LookAtFilm();
    }  // namespace KeyframeSerializer
}  // namespace IWXMVM::Components