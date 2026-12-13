#pragma once

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>

// The name a person gives a capture's files (the Capture tab's Output > Name): made fit to be part of a file name, and
// joined with the name of the stream each file holds. Nothing here touches a file or the game.
namespace IWXMVM::Components
{
    // the most characters of a typed name that are kept: the folder, this, a pass's own name and the extension have to fit
    // in a path of 260
    inline constexpr std::size_t MAX_CAPTURE_FILE_NAME = 80;

    // Whether a character may be in the name: letters and digits, a space, and _ - . ( ) [ ] + , = # @ '. Left out are
    // what Windows doesn't allow in a file name (\ / : * ? " < > |), what the command that starts ffmpeg takes as its own
    // (% ^ & !), and what isn't ASCII, which that command carries in the system's code page and not in UTF-8.
    inline bool IsCaptureFileNameCharacter(unsigned int c)
    {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))
            return true;
        constexpr std::string_view others = " _-.()[]+,=#@'";
        return c < 0x80 && others.find(static_cast<char>(c)) != std::string_view::npos;
    }

    // What was typed, as a name Windows keeps as it is: the characters that can't be in one left out, one space at a time,
    // no spaces or dots at the ends (Windows takes them off, so the file would not be the one that was asked for), at
    // most MAX_CAPTURE_FILE_NAME long, and not one of the names it keeps for devices (CON, NUL, COM1...), which a file
    // can't have even with an extension. Nothing typed that is fit gives an empty name.
    inline std::string CleanCaptureFileName(std::string_view typed)
    {
        std::string name;
        for (const char c : typed)
        {
            const auto byte = static_cast<unsigned char>(c);
            if (!IsCaptureFileNameCharacter(byte))
                continue;
            if (byte == ' ' && (name.empty() || name.back() == ' '))
                continue;
            name += c;
        }
        const auto trim = [&] {
            while (!name.empty() && (name.back() == ' ' || name.back() == '.'))
                name.pop_back();
            const auto first = name.find_first_not_of(" .");
            name.erase(0, first == std::string::npos ? name.size() : first);
        };
        trim();
        if (name.size() > MAX_CAPTURE_FILE_NAME)
        {
            name.resize(MAX_CAPTURE_FILE_NAME);
            trim();
        }

        // its device name, if it has one: the part before the first dot, without the spaces at its end
        auto base = name.substr(0, name.find('.'));
        while (!base.empty() && base.back() == ' ')
            base.pop_back();
        for (auto& c : base)
            if (c >= 'a' && c <= 'z')
                c = static_cast<char>(c - 'a' + 'A');
        const bool numbered = base.size() == 4 && (base.starts_with("COM") || base.starts_with("LPT")) &&
                              base[3] >= '0' && base[3] <= '9';
        if (base == "CON" || base == "PRN" || base == "AUX" || base == "NUL" || numbered)
            name.insert(name.begin(), '_');
        if (name.size() > MAX_CAPTURE_FILE_NAME)
        {
            // (the one more character took it over)
            name.resize(MAX_CAPTURE_FILE_NAME);
            trim();
        }
        return name;
    }

    // The stem of the file a stream is written to (before ".mov", or before the frame's number): the name typed, made fit,
    // and the stream's own (streamStem: "Pass 2 - Green screen", or the image sequences' "pass2_green_screen").
    // Nothing typed: the stream's own, as the files were named before there was a name to type. One stream: the name
    // alone. Several: the name and then each stream's, so the files stay apart ("Kitchen - Pass 2 - Green screen"). With
    // underscores (the image sequences', whose names keep no spaces) the name's spaces are underscores, and it is
    // "Kitchen_pass2_green_screen".
    inline std::string CaptureFileStem(std::string_view typedName, std::string_view streamStem, bool severalStreams,
                                       bool underscores)
    {
        auto name = CleanCaptureFileName(typedName);
        if (name.empty())
            return std::string(streamStem);
        if (underscores)
            std::replace(name.begin(), name.end(), ' ', '_');
        if (!severalStreams)
            return name;
        name += underscores ? "_" : " - ";
        name += streamStem;
        return name;
    }
}  // namespace IWXMVM::Components
