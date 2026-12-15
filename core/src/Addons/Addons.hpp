#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "Addons/AddonsLogic.hpp"

// The Addons tab's side of things: which addons this build of the plugin has the code for, which of them are installed
// (in the game's Plugins\T6iris\addons\<id>), whether each is still what it was installed as, which are switched on, and
// what it takes to download, install, update and remove one.
//
// An addon is a feature too big or too particular for the plugin's own download. Its part that runs in the game is in
// the plugin and does nothing until the addon is on; what is downloaded is the rest (the Ray Tracing addon's: the helper
// program that traces the rays on the graphics card, and its shaders), as a zip that is checked against its own list
// (SHA-256 of every file) and against the list of addons (see AddonsLogic.hpp) before any of it is used.
//
// Nothing here touches the network until the person clicks: a download is two clicks (the click, and the yes to a
// popup that says where from, how big and what it is). Everything slow runs on a thread of its own, one job at a time;
// the interface reads a copy of the state each frame.
namespace IWXMVM::Addons
{
    enum class Status : std::uint8_t
    {
        NotInstalled,
        Checking,   // the installed files are being checked (at the start)
        Installed,  // checked: each file is what the package's list says
        Damaged,    // there, but a file is missing or changed, or the package doesn't fit this plugin
    };

    // what the tab shows of one addon
    struct View
    {
        std::string id;
        std::string name;
        std::string summary;
        Status status = Status::NotInstalled;
        std::string version;  // the installed one
        std::string problem;  // what is wrong, when it is Damaged
        bool enabled = false;  // the person's switch, kept between runs
        bool running = false;  // it is on in the game now (the switch is on, and the game has taken it up)
        bool usable = true;    // this game and this renderer can run it
        std::string unusable;  // why not
        // the list's entry for it, once the list was looked at (the newest that fits this plugin)
        std::optional<Logic::CatalogEntry> available;
        bool updateAvailable = false;
    };

    enum class Work : std::uint8_t
    {
        None,
        Checking,     // the installed files
        Listing,      // the list of addons, on GitHub
        Downloading,  // a package
        Installing,   // unpacking and putting it in place
        Removing,
    };

    // a download or an install that waits for the person's yes
    struct Question
    {
        std::string id;
        std::string name;
        std::string version;
        std::string source;  // "github.com/owner/name", or the file chosen
        std::uint64_t size = 0;
        bool fromFile = false;
        bool update = false;  // it replaces the installed one
    };

    // what the manager is doing, and what the last thing came to
    struct Activity
    {
        Work work = Work::None;
        std::string id;    // the addon it is for
        std::string text;  // what it is doing, in words
        std::uint64_t done = 0;
        std::uint64_t total = 0;  // bytes of a download; 0 when not known
        std::optional<Question> question;
        std::string message;  // how the last job ended (until the next starts, or it is dismissed)
        bool failed = false;
        std::string listed;  // when the list of addons was looked at, and what it had
    };

    class Manager
    {
       public:
        static Manager& Get();

        // Once the interface is up: reads what is kept, checks the addons that are installed, and switches on those that
        // were on. (Nothing is downloaded.)
        void Initialize();

        // ---- what the tab shows (a copy: any thread) ----
        std::vector<View> Views();
        Activity GetActivity();
        std::string Repository();                // "owner/name" the list of addons is looked for in
        std::filesystem::path Folder() const;    // Plugins\T6iris\addons

        // ---- the person's clicks (each starts a job on a thread of its own, or does nothing while one is under way) ----
        void CheckForUpdates();                       // looks at the list of addons
        void Download(const std::string& id);         // looks the addon up in the list, then asks
        void InstallFromFile(const std::filesystem::path& zip);
        void Confirm();                               // the yes to the question
        void Decline();                               // the no
        void Cancel();                                // a download under way
        void SetEnabled(const std::string& id, bool enabled);
        void Remove(const std::string& id);
        void DismissMessage();

        // the addon's own controls (its panels), drawn by the tab while it is running; the render thread
        void DrawControls(const std::string& id);

       private:
        Manager() = default;
    };
}  // namespace IWXMVM::Addons
