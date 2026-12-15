#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>

#include "Addons/AddonsLogic.hpp"

// An addon's package: a zip (see AddonsLogic.hpp) read from memory. It is checked before anything is unpacked (the
// manifest, the names, the sizes), and each file is checked when it is unpacked (its size and SHA-256), so nothing a
// package holds reaches the disk unless it is what the package says it is. No file is made here, and no Windows
// function is called: the files go where the caller puts them.
namespace IWXMVM::Addons
{
    class Package
    {
       public:
        // Reads the zip's list of entries and its manifest, and checks one against the other. The bytes must stay where
        // they are for as long as the Package is used.
        static Logic::Result<std::unique_ptr<Package>> Open(std::span<const std::uint8_t> zip);

        ~Package();
        Package(const Package&) = delete;
        Package& operator=(const Package&) = delete;

        const Logic::Manifest& GetManifest() const;
        // the manifest as the package has it (it is kept beside the files that were installed, for the check that follows)
        const std::string& GetManifestText() const;

        // gets the file (as unpacked and checked) and gives back the reason it can't be used, or nothing
        using Sink = std::function<std::optional<std::string>(const Logic::PackageFile&, std::span<const std::uint8_t>)>;

        // Unpacks the manifest's files, one at a time (so no more than the biggest of them is in memory), in the
        // manifest's order, checks each and passes it to the sink. The first that fails its check, or that the sink
        // refuses, stops it: that is the answer. Nothing when every file went through.
        std::optional<std::string> Extract(const Sink& sink);

       private:
        Package();
        struct Impl;
        std::unique_ptr<Impl> impl;
    };
}  // namespace IWXMVM::Addons
