#pragma once

namespace IWXMVM::DemoSceneLogic
{
    // A demo's actors and keys inside BO2's film file (.demo), so that anyone with the mod who plays it sees them.
    //
    // A film is chunks of a u32 compressed size, a u32 size and a bare deflate stream, the last of them the film's
    // summary, then a trailer: a u32 the summary chunk's size with its header, and a u32 the film format's version
    // (13). The game finds the summary from the file's end by the trailer (0x4E7EE0: from the end, 8 back for the
    // trailer, then that size back again), and plays the chunks before it from the start.
    //
    // They go between the summary and the trailer, which then counts them into the summary's size: the game finds the
    // same summary and plays the same chunks, and a walk of the chunks from the start stops at them, their first four
    // bytes as a chunk's size running far past the file's end. It's "T6IRISSC", a u32 its format's version (2), a u32
    // the size of its JSON, a u32 the size of that as zlib, then the zlib. The JSON is the parts by name, each its own
    // JSON as a string: SCENE the actors (ActorLogic::SceneToJson), KEYFRAMES the keys, the campath among them (as
    // KeyframeSerializer writes them). Version 1's JSON was the scene's alone, read as that part. Without any, the film
    // is as the game wrote it.
    constexpr std::string_view SCENE = "scene";
    constexpr std::string_view KEYFRAMES = "keyframes";

    struct Layout
    {
        std::size_t summaryStart = 0;  // the summary chunk, from its header
        std::size_t summaryEnd = 0;    // where it ends: the parts or the trailer start there
        std::uint32_t version = 0;     // the film format's, as the trailer has it
        bool carries = false;          // parts are between the summary and the trailer
        bool foreign = false;          // something that isn't them is (or a later format of them)
    };
    // a film's layout: none for a file that isn't a film as above (a BO1 film, one cut short), its chunks from the
    // start not ending where its trailer says the summary starts
    std::optional<Layout> ReadLayout(std::span<const std::uint8_t> film);

    using Parts = std::map<std::string, std::string, std::less<>>;
    // the parts a film carries; none without, or with ones that don't read
    Parts ReadParts(std::span<const std::uint8_t> film);
    std::optional<std::string> ReadPart(std::span<const std::uint8_t> film, std::string_view name);

    // the film carrying these parts in place of any it had (none, or only empty ones: as the game wrote it); none for a
    // file that isn't a film as above, or has something else after its summary
    std::optional<std::vector<std::uint8_t>> WithParts(std::span<const std::uint8_t> film, const Parts& parts);
    // the film with one part in place of its own (an empty one: taken out), its others kept
    std::optional<std::vector<std::uint8_t>> WithPart(std::span<const std::uint8_t> film, std::string_view name,
                                                      std::string_view json);

    // Whose a part is: each PC puts its own id ("by", made once for it) in what it puts in a film, and keeps with its
    // own copy of a demo's actors or keys the hash of the last part another PC made that it read for the demo
    // ("carriedRead"). A part's hash is its JSON's (FNV-1a, 64 bits, as 16 hex digits).
    std::string Hash(std::string_view part);

    // What a PC has of its own for a demo (its file of the demo's actors, or of its keys), and what the demo's file
    // carries
    struct Own
    {
        bool exists = false;      // the file
        bool content = false;     // actors or keys in it
        std::string carriedRead;  // the hash of the part another PC made that it read last, if any
    };
    struct Carried
    {
        bool content = false;     // actors or keys in it (without, it's as if there were none)
        std::string by;           // the PC that put it there; none for one from before this was kept
        std::string hash;         // its JSON's
    };
    // Whether what the file carries is read rather than this PC's own: where this PC has no file of its own for the
    // demo, or one without any (and didn't put it there itself: its own then are none, as it took them out), or where
    // another PC put it there and this one hasn't read it before (a later one of theirs, as a file shared again is);
    // this PC's where it put it there itself, read it before (and maybe changed it since), or it's from before parts
    // were marked
    bool ReadsCarried(const Own& own, const Carried& carried, std::string_view self);
}  // namespace IWXMVM::DemoSceneLogic
