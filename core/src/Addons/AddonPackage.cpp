// Not compiled with the precompiled header (it brings in miniz, which is plain C and wants none): everything it needs is
// included here.
#include "Addons/AddonPackage.hpp"

#include <algorithm>
#include <cstring>
#include <format>
#include <utility>
#include <vector>

#include <miniz.h>

namespace IWXMVM::Addons
{
    struct Package::Impl
    {
        mz_zip_archive zip;
        bool open = false;
        Logic::Manifest manifest;
        std::string manifestText;
        // the zip's entries by their lower-case names (a name is there once: Logic::CheckEntries sees to that)
        std::vector<std::pair<std::string, mz_uint>> index;

        Impl()
        {
            std::memset(&zip, 0, sizeof(zip));
        }

        ~Impl()
        {
            if (open)
                mz_zip_reader_end(&zip);
        }

        std::string LastError()
        {
            return mz_zip_get_error_string(mz_zip_get_last_error(&zip));
        }

        std::optional<mz_uint> Find(std::string_view name) const
        {
            const auto lower = Logic::Lower(name);
            const auto found = std::ranges::find_if(index, [&](const auto& item) { return item.first == lower; });
            if (found == index.end())
                return std::nullopt;
            return found->second;
        }
    };

    Package::Package() : impl(std::make_unique<Impl>())
    {
    }

    Package::~Package() = default;

    const Logic::Manifest& Package::GetManifest() const
    {
        return impl->manifest;
    }

    const std::string& Package::GetManifestText() const
    {
        return impl->manifestText;
    }

    Logic::Result<std::unique_ptr<Package>> Package::Open(std::span<const std::uint8_t> zip)
    {
        using Fail = Logic::Result<std::unique_ptr<Package>>;
        const auto fail = [](std::string why) { return Fail{std::nullopt, std::move(why)}; };

        if (zip.empty())
            return fail("the file is empty");
        if (zip.size() > Logic::MAX_PACKAGE_BYTES)
            return fail(std::format("the file is more than a package may be ({})", Logic::FormatBytes(Logic::MAX_PACKAGE_BYTES)));

        auto package = std::unique_ptr<Package>(new Package());
        auto& impl = *package->impl;
        if (!mz_zip_reader_init_mem(&impl.zip, zip.data(), zip.size(), 0))
        {
            // (a failed init has closed the reader itself)
            return fail(std::format("it isn't a zip file that can be read ({})", impl.LastError()));
        }
        impl.open = true;

        const auto count = mz_zip_reader_get_num_files(&impl.zip);
        if (count == 0 || count > Logic::MAX_PACKAGE_FILES + 1)
            return fail(count == 0 ? "the zip is empty" : std::format("the zip has {} entries, too many for a package", count));

        std::vector<Logic::Entry> entries;
        entries.reserve(count);
        std::uint64_t total = 0;
        for (mz_uint i = 0; i < count; ++i)
        {
            mz_zip_archive_file_stat stat;
            if (!mz_zip_reader_file_stat(&impl.zip, i, &stat))
                return fail(std::format("an entry of the zip can't be read ({})", impl.LastError()));
            const auto name = Logic::NormalizeEntryName(stat.m_filename);
            if (stat.m_is_directory || (!name.empty() && name.back() == '/'))
                return fail(std::format("\"{}\" is a folder: a package's files go at its top level", name.substr(0, 40)));
            if (stat.m_is_encrypted)
                return fail(std::format("{} is encrypted, which a package may not be", name.substr(0, 40)));
            if (!stat.m_is_supported)
                return fail(std::format("{} is packed in a way this plugin doesn't read", name.substr(0, 40)));
            if (stat.m_uncomp_size > Logic::MAX_FILE_BYTES)
                return fail(std::format("{} is too big for a package ({})", name.substr(0, 40),
                                        Logic::FormatBytes(stat.m_uncomp_size)));
            total += stat.m_uncomp_size;
            if (total > Logic::MAX_PACKAGE_BYTES)
                return fail("what the package holds adds up to more than a package may");
            entries.push_back({name, stat.m_uncomp_size});
            impl.index.emplace_back(Logic::Lower(name), i);
        }

        // the manifest first: what the rest is checked against
        const auto manifestAt = impl.Find(Logic::MANIFEST_NAME);
        if (!manifestAt)
            return fail(std::format("it has no {}", Logic::MANIFEST_NAME));
        const auto manifestEntry = std::ranges::find_if(entries, [](const Logic::Entry& entry) {
            return Logic::Lower(entry.name) == Logic::MANIFEST_NAME;
        });
        if (manifestEntry->size == 0 || manifestEntry->size > Logic::MAX_MANIFEST_BYTES)
            return fail(std::format("{} is empty or too big", Logic::MANIFEST_NAME));
        std::string text(static_cast<std::size_t>(manifestEntry->size), '\0');
        if (!mz_zip_reader_extract_to_mem(&impl.zip, *manifestAt, text.data(), text.size(), 0))
            return fail(std::format("{} can't be unpacked ({})", Logic::MANIFEST_NAME, impl.LastError()));
        auto manifest = Logic::ParseManifest(text);
        if (!manifest)
            return fail(manifest.error);
        if (const auto wrong = Logic::CheckEntries(*manifest.value, entries))
            return fail(*wrong);

        impl.manifest = std::move(*manifest.value);
        impl.manifestText = std::move(text);
        return {std::move(package), {}};
    }

    std::optional<std::string> Package::Extract(const Sink& sink)
    {
        for (const auto& file : impl->manifest.files)
        {
            const auto at = impl->Find(file.name);
            if (!at)
                return std::format("{} is missing from the package", file.name);
            std::vector<std::uint8_t> data(static_cast<std::size_t>(file.size));
            // (miniz checks the CRC-32 as well, and won't write past the size the entry was found to have)
            if (!data.empty() && !mz_zip_reader_extract_to_mem(&impl->zip, *at, data.data(), data.size(), 0))
                return std::format("{} can't be unpacked ({})", file.name, impl->LastError());
            if (const auto wrong = Logic::CheckContent(file, data))
                return wrong;
            if (const auto refused = sink(file, data))
                return refused;
        }
        return std::nullopt;
    }
}  // namespace IWXMVM::Addons
