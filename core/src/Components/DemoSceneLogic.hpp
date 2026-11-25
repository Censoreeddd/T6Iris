#pragma once

namespace IWXMVM::DemoSceneLogic
{
    // A scene inside BO2's film file (.demo), so that anyone with the mod who plays the film sees its actors.
    //
    // A film is chunks of a u32 compressed size, a u32 size and a bare deflate stream, the last of them the film's
    // summary, then a trailer: a u32 the summary chunk's size with its header, and a u32 the film format's version
    // (13). The game finds the summary from the file's end by the trailer (0x4E7EE0: from the end, 8 back for the
    // trailer, then that size back again), and plays the chunks before it from the start.
    //
    // The scene goes between the summary and the trailer, which then counts it into the summary's size: the game finds
    // the same summary and plays the same chunks, and a walk of the chunks from the start stops at it, its first four
    // bytes as a chunk's size running far past the file's end. It's "T6IRISSC", a u32 its format's version (1), a u32
    // the size of its JSON, a u32 the size of that as zlib, then the zlib. Without it, the film is as the game wrote it.
    struct Layout
    {
        std::size_t summaryStart = 0;  // the summary chunk, from its header
        std::size_t summaryEnd = 0;    // where it ends: a scene or the trailer starts there
        std::uint32_t version = 0;     // the film format's, as the trailer has it
        bool scene = false;            // a scene is between the summary and the trailer
        bool foreign = false;          // something that isn't one is
    };
    // a film's layout: none for a file that isn't a film as above (a BO1 film, one cut short), its chunks from the
    // start not ending where its trailer says the summary starts
    std::optional<Layout> ReadLayout(std::span<const std::uint8_t> film);

    // the JSON of the scene a film carries; none without one, or with one that doesn't read
    std::optional<std::string> ReadScene(std::span<const std::uint8_t> film);

    // the film with a scene in place of any it had (an empty one: without, as the game wrote it); none for a file that
    // isn't a film as above, or has something else after its summary
    std::optional<std::vector<std::uint8_t>> WithScene(std::span<const std::uint8_t> film, std::string_view json);
}  // namespace IWXMVM::DemoSceneLogic
