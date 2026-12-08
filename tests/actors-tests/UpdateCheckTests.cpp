#include "StdInclude.hpp"
#include "Test.hpp"

#include "Components/UpdateCheckLogic.hpp"

using namespace IWXMVM;
using namespace IWXMVM::Components::UpdateCheckLogic;

namespace
{
    // What GitHub answers `releases/latest` with (trimmed to the fields around the ones the check reads): this
    // repository's v1.4.1
    constexpr std::string_view LATEST = R"({
  "url": "https://api.github.com/repos/Censoreeddd/T6Iris/releases/100000001",
  "assets_url": "https://api.github.com/repos/Censoreeddd/T6Iris/releases/100000001/assets",
  "html_url": "https://github.com/Censoreeddd/T6Iris/releases/tag/v1.4.1",
  "id": 100000001,
  "author": {"login": "Censoreeddd", "id": 1, "type": "User", "site_admin": false},
  "tag_name": "v1.4.1",
  "target_commitish": "t6-phase2",
  "name": "T6Iris 1.4.1",
  "draft": false,
  "prerelease": false,
  "created_at": "2026-12-02T19:20:00Z",
  "published_at": "2026-12-02T19:30:00Z",
  "assets": [
    {"name": "T6iris-1.4.1.zip", "size": 73584287, "download_count": 7,
     "browser_download_url": "https://github.com/Censoreeddd/T6Iris/releases/download/v1.4.1/T6iris-1.4.1.zip"}
  ],
  "body": "# T6Iris 1.4.1\n\nA movie-making editor for **Black Ops II** films, \"theater\" demos.\r\né—"
})";

    constexpr Version V(std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d = 0)
    {
        return Version{a, b, c, d};
    }
}

TEST("the update check reads a version out of a tag or a title")
{
    CHECK(ParseVersion("v1.4.2") == V(1, 4, 2));
    CHECK(ParseVersion("1.4.2") == V(1, 4, 2));
    CHECK(ParseVersion("V1.4.2") == V(1, 4, 2));
    CHECK(ParseVersion("T6Iris 1.4.3") == V(1, 4, 3));
    CHECK(ParseVersion("v1.13.0") == V(1, 13, 0));
    CHECK(ParseVersion("v1.4") == V(1, 4, 0));
    CHECK(ParseVersion("v1.4.2.7") == V(1, 4, 2, 7));
    // the 6 of a name is no version
    CHECK(ParseVersion("T6Iris 1.4.3-rc1") == V(1, 4, 3));
    CHECK(ParseVersion("T6iris-1.4.2.zip") == V(1, 4, 2));
    CHECK(ParseVersion("built 2026-12-07, T6 v1.4.2") == V(1, 4, 2));
    // what follows the numbers is left out
    CHECK(ParseVersion("v1.4.2-rc1") == V(1, 4, 2));
    CHECK(ParseVersion("1.4.2.") == V(1, 4, 2));
    CHECK(ParseVersion("1.4.2 (test release)") == V(1, 4, 2));
    // a fifth number is too many: the first four are the version
    CHECK(ParseVersion("1.2.3.4.5") == V(1, 2, 3, 4));
    // none
    CHECK(!ParseVersion(""));
    CHECK(!ParseVersion("latest"));
    CHECK(!ParseVersion("v"));
    // (one number is no version: it is the 6 of T6Iris, or a build's number)
    CHECK(!ParseVersion("2"));
    CHECK(!ParseVersion("v2"));
    CHECK(!ParseVersion("T6Iris"));
    CHECK(!ParseVersion("1234567890.1"));
    CHECK(!ParseVersion("1.99999999999"));
}

TEST("a release is an update when its version is higher, compared as numbers")
{
    CHECK(IsNewer(V(1, 4, 3), V(1, 4, 2)));
    CHECK(IsNewer(V(1, 5, 0), V(1, 4, 9)));
    CHECK(IsNewer(V(2, 0, 0), V(1, 99, 99)));
    // a number is compared as a number, not as text
    CHECK(IsNewer(V(1, 13, 0), V(1, 4, 0)));
    CHECK(IsNewer(V(1, 4, 10), V(1, 4, 9)));
    CHECK(IsNewer(V(1, 4, 2, 1), V(1, 4, 2)));
    // the same or older is not an update
    CHECK(!IsNewer(V(1, 4, 2), V(1, 4, 2)));
    CHECK(!IsNewer(V(1, 4, 1), V(1, 4, 2)));
    CHECK(!IsNewer(V(1, 3, 13), V(1, 4, 0)));
    CHECK(!IsNewer(V(1, 4, 0), V(1, 4, 0, 0)));
}

TEST("a version is written as three numbers, four when the last isn't 0")
{
    CHECK(FormatVersion(V(1, 4, 2)) == "1.4.2");
    CHECK(FormatVersion(V(1, 4, 0)) == "1.4.0");
    CHECK(FormatVersion(V(2, 0, 0)) == "2.0.0");
    CHECK(FormatVersion(V(1, 4, 2, 7)) == "1.4.2.7");
    // what a tag says and what the running version's string says come out the same
    CHECK(FormatVersion(*ParseVersion("v1.4.2")) == "1.4.2");
    CHECK(FormatVersion(*ParseVersion("1.4")) == "1.4.0");
}

TEST("GitHub's answer for the latest release gives its tag, title and version")
{
    const auto release = ParseLatestRelease(LATEST);
    CHECK(release.has_value());
    if (!release)
        return;
    CHECK(release->tag == "v1.4.1");
    CHECK(release->name == "T6Iris 1.4.1");
    CHECK(release->version == V(1, 4, 1));
    // and it is older than what this build runs
    CHECK(!IsNewer(release->version, *ParseVersion("1.4.2")));
    CHECK(IsNewer(release->version, *ParseVersion("1.3.13")));
}

TEST("a tag with no number leaves the version to the title")
{
    const auto release = ParseLatestRelease(R"({"tag_name": "latest", "name": "T6Iris 1.5.0"})");
    CHECK(release.has_value());
    if (release)
    {
        CHECK(release->tag == "latest");
        CHECK(release->version == V(1, 5, 0));
    }
    // a tag only
    const auto tagOnly = ParseLatestRelease(R"({"tag_name": "v2.0.0"})");
    CHECK(tagOnly.has_value());
    if (tagOnly)
        CHECK(tagOnly->name.empty() && tagOnly->version == V(2, 0, 0));
}

TEST("an answer that isn't a release, or is a draft or a pre-release, is refused")
{
    // not JSON, a different shape, nothing to read
    CHECK(!ParseLatestRelease(""));
    CHECK(!ParseLatestRelease("<html>rate limited</html>"));
    CHECK(!ParseLatestRelease("[]"));
    CHECK(!ParseLatestRelease("null"));
    CHECK(!ParseLatestRelease("{}"));
    CHECK(!ParseLatestRelease(R"({"message": "Not Found", "documentation_url": "https://docs.github.com"})"));
    CHECK(!ParseLatestRelease(R"({"tag_name": "nightly", "name": "Nightly"})"));
    // the wrong types
    CHECK(!ParseLatestRelease(R"({"tag_name": 142})"));
    CHECK(!ParseLatestRelease(R"({"tag_name": ["v1.4.2"]})"));
    // a draft or a pre-release is not what people are told to download
    CHECK(!ParseLatestRelease(R"({"tag_name": "v1.4.3", "draft": true})"));
    CHECK(!ParseLatestRelease(R"({"tag_name": "v1.4.3", "prerelease": true})"));
    // a flag of the wrong type is no flag
    CHECK(ParseLatestRelease(R"({"tag_name": "v1.4.3", "prerelease": "no"})").has_value());
    // cut short in the middle
    CHECK(!ParseLatestRelease(std::string_view(LATEST).substr(0, 200)));
}

TEST("a long or deeply nested answer is read or refused, never a crash")
{
    // a long body (the notes) and a deep one must neither fail nor crash
    std::string body = R"({"tag_name": "v1.4.9", "name": "T6Iris 1.4.9", "body": ")";
    body.append(300000, 'x');
    body += R"(", "assets": [)";
    for (int i = 0; i < 2000; ++i)
        body += (i ? R"(,{"name":"a"})" : R"({"name":"a"})");
    body += "]}";
    const auto release = ParseLatestRelease(body);
    CHECK(release.has_value());
    if (release)
        CHECK(release->version == V(1, 4, 9));
    // a hundred thousand arrays deep: refused, never a crash
    std::string deep(100000, '[');
    CHECK(!ParseLatestRelease(deep));
}

TEST("a repository is two names of letters, digits, dashes, underscores and dots")
{
    CHECK(IsValidRepository("Censoreeddd/T6Iris"));
    CHECK(IsValidRepository("a/b"));
    CHECK(IsValidRepository("some-owner_1/repo.name-2"));
    CHECK(!IsValidRepository(""));
    CHECK(!IsValidRepository("T6Iris"));
    CHECK(!IsValidRepository("/T6Iris"));
    CHECK(!IsValidRepository("Censoreeddd/"));
    CHECK(!IsValidRepository("a/b/c"));
    CHECK(!IsValidRepository("a b/c"));
    CHECK(!IsValidRepository("a/b?x=1"));
    CHECK(!IsValidRepository("a/b#c"));
    CHECK(!IsValidRepository("a/b\r\nHost: evil"));
    CHECK(!IsValidRepository("../b"));
    CHECK(!IsValidRepository("a/.."));
    CHECK(!IsValidRepository("./."));
    CHECK(IsValidRepository("a/.github"));
}

TEST("the check's addresses are built from the repository")
{
    CHECK(LatestReleasePath("Censoreeddd/T6Iris") == "/repos/Censoreeddd/T6Iris/releases/latest");
    CHECK(ReleasesPage("Censoreeddd/T6Iris") == "https://github.com/Censoreeddd/T6Iris/releases/latest");
}
