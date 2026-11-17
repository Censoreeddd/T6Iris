#pragma once
#include "StdInclude.hpp"

// BO2's theater as core sees a demo: whether a film plays, its name, file, time and length, and its pause kept in step
// with the editor's. Addresses come from Signatures.hpp; what they hold is in RE-NOTES.md.
namespace IWXMVM::T6::Theater
{
    // a film plays and has loaded (the theater's structure and cg exist)
    bool IsFilmPlaying();

    // the film's time in ms: the frame's (cg->time), 0 while none plays
    std::int32_t GetFilmTime();

    // the time of the film's latest snapshot, which steps 10 times a second
    std::int32_t GetSnapshotTime();

    // the film's title as the theater has it ("Film" unless it was named)
    std::string GetFilmTitle();

    // the film's file's name without ".demo", or its title when the file wasn't found
    std::string GetFilmName();

    // the film's file in Redacted's film folder, empty when it isn't there
    std::filesystem::path GetFilmPath();

    // when the film starts and ends (ms, film time), from its file; none when it can't be read
    struct FilmTimes
    {
        std::int32_t start;
        std::int32_t end;
    };
    std::optional<FilmTimes> GetFilmTimes();

    // Moves the film to a time (ms, film time): back with the theater's demo_back when it's earlier (to the last
    // snapshot before it), then on at a raised timescale to the time itself; the speed and pause are put back after.
    // Asked for as often as every frame while the timeline is dragged; OnFrame carries it out.
    void SeekTo(std::int32_t filmTime);

    // the time a seek is going to, while one is asked for or under way: the timeline shows it, not the film's way there
    // (a jump to the start and the fast play on), so its playhead stays where it was put
    std::optional<std::int32_t> GetSeekTarget();

    // a seek is asked for or under way
    bool IsSeeking();

    // Once a frame: tells core when a film starts and stops (PreDemoLoad, PostDemoLoad) and keeps its pause and the
    // theater's demo_pause the same, whichever of them changed. While core records (CaptureManager), the film plays
    // (demo_pause off) and each frame is the capture's frame time with fixedtime (0x2562B40; Com_Frame, 0x88CBC0, then
    // uses it as the frame's msec in place of the real time and the timescale); during a seek fixedtime is 0 again, so
    // the seek's fast play works, and it's 0 once the capture ends.
    void OnFrame();

    // Reads a film's start and end from its file: the last chunk is the metadata, which starts u32 version,
    // u32 start, u32 end. Exposed for the probe and tests.
    std::optional<FilmTimes> ReadFilmTimes(const std::filesystem::path& path);
}  // namespace IWXMVM::T6::Theater
