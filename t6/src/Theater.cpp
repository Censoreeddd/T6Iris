#include "StdInclude.hpp"
#include "Theater.hpp"
#include "Components/DemoSceneLogic.hpp"
#include "Components/FilmSummaryLogic.hpp"
#include "Components/AddressSpaceLogic.hpp"

#include <bitset>
#include <set>
#include <sstream>
#include <intrin.h>
#include <tlhelp32.h>
#include "Lights.hpp"
#include "Props.hpp"
#include "Components/CaptureManager.hpp"
#include "UI/UIManager.hpp"

#include "Addresses.hpp"
#include "SeekPlan.hpp"
#include "Events.hpp"
#include "Functions.hpp"
#include "Structures.hpp"
#include "Components/Playback.hpp"
#include "Utilities/Inflate.hpp"
#include "Utilities/Faults.hpp"
#include "Utilities/HookManager.hpp"

// The party's auto start (0x7F8EE0; the session in eax, one argument on the stack, the caller pops it): a lobby with
// party_minplayers counts down (AutoStart_LOBBY_FLAG_WAITING, session + 0x9620 4, then 0x10) and then loads the
// party's map (0x66AEE0), which in the lobby the Demo tab opened began a match under the film and crashed the game
// (0x626C88, 9 s into it). The hook returns at once while t6irisHoldAutoStart is set (Theater::OnFrame), and is
// written in assembly for the register argument.
extern "C"
{
    volatile unsigned char t6irisHoldAutoStart = 0;
    std::uintptr_t t6irisAutoStartTrampoline = 0;
}
#if defined(_MSC_VER)
static __declspec(naked) void PartyAutoStart_Hook()
{
    __asm {
        cmp byte ptr [t6irisHoldAutoStart], 0
        jne hold
        jmp dword ptr [t6irisAutoStartTrampoline]
    hold:
        ret
    }
}
#else
// (only for syntax checks with other compilers; the plugin is built with MSVC)
static void PartyAutoStart_Hook()
{
}
#endif

// The client's freeing of an entity's node's two lists (Signatures' freeNodeLists), done here as the game does it but
// stopping at an element it has already put back (a list that comes back on itself) or one outside its pool, where
// the game's loop never ended. The jump at freeNodeLists + 1 comes here with ebp pushed; back at + 0x60 with ecx
// 0xFFFF, as the game's loop leaves it.
extern "C"
{
    std::uintptr_t t6irisFreeNodeListsReturn = 0;
    volatile long t6irisFreeNodeListsBroken = 0;  // lists that came back on themselves or left their pool
    volatile long t6irisFreeNodeListsEmpty = 0;   // empty lists (0xFFFF first), which the game's loop freed anyway

    void __cdecl T6irisFreeNodeLists(std::uint8_t* client, const std::uint8_t* node)
    {
        // (pool at, its bytes, the free list's head at, the next's offset at, the node's first at)
        struct Pool
        {
            std::uintptr_t at, size, head, next, first;
        };
        constexpr Pool POOLS[] = {{0x6000, 0x6000, 0x26610, 0x14, 0x34}, {0xC000, 0x19800, 0x26614, 0x40, 0x38}};
        static std::bitset<0x19800 / 4> seen;  // (under the game's lock, 0x57A430, as it frees)
        for (const auto& pool : POOLS)
        {
            seen.reset();
            auto offset = *reinterpret_cast<const std::uint32_t*>(node + pool.first);
            // (an empty one: the game's loop put an element 0xFFFF past its pool's start on the free list, a bad
            // pointer the pool handed out again later, over others)
            if (offset == 0xFFFF)
            {
                _InterlockedIncrement(&t6irisFreeNodeListsEmpty);
                continue;
            }
            for (;;)
            {
                if (offset >= pool.size || seen[offset / 4])
                {
                    _InterlockedIncrement(&t6irisFreeNodeListsBroken);
                    break;
                }
                seen.set(offset / 4);
                const auto element = client + pool.at + offset;
                const auto next = *reinterpret_cast<const std::uint32_t*>(element + pool.next);
                auto& head = *reinterpret_cast<std::uint8_t**>(client + pool.head);
                *reinterpret_cast<std::uint8_t**>(element) = head;
                head = element;
                if (next == 0xFFFF)
                    break;
                offset = next;
            }
        }
    }
}
#if defined(_MSC_VER)
static __declspec(naked) void FreeNodeLists_Hook()
{
    __asm {
        pushad
        push edi
        push esi
        call T6irisFreeNodeLists
        add esp, 8
        popad
        mov ecx, 0xFFFF
        jmp dword ptr [t6irisFreeNodeListsReturn]
    }
}
#else
static void FreeNodeLists_Hook()
{
}
#endif

namespace IWXMVM::T6::Theater
{
    namespace
    {
        // ---- Weapons as the film numbers them ----------------------------------------------------------------------
        //
        // The client numbers its weapons as it loads them, defaultweapon_mp and then the item table's rows in order
        // (CG_SetupWeaponConfigString), and a film (or server) has its numbers in config strings the client checks
        // them against. A game with more weapons in its table than the film's (Redacted's AdvancedMods adds the
        // patch_redacted ones, the ppsh, ak47 and others) numbered the same weapons higher: "Weapon index mismatch",
        // and before that check, a film's players holding the wrong guns. So while the client loads its weapons, the
        // table's rows whose weapon the film's config strings don't have are passed over: the rest load in the same
        // order, numbered as the film has them. A film that has them all (recorded with the same table) is as before.
        constexpr std::int32_t WEAPON_CONFIG_STRINGS = 0x92A;
        constexpr std::int32_t WEAPON_CONFIG_STRING_COUNT = 256;
        std::set<std::string, std::less<>> filmWeapons;  // while the client loads its weapons, those of the film
        std::atomic<DWORD> loadingWeaponsThread = 0;
        std::vector<std::string> passedOver;

        typedef void(__cdecl * CG_SetupWeaponConfigString_t)();
        CG_SetupWeaponConfigString_t CG_SetupWeaponConfigString_Trampoline = nullptr;
        typedef const char*(__cdecl * ItemTableWeaponName_t)(std::int32_t row);
        ItemTableWeaponName_t ItemTableWeaponName_Trampoline = nullptr;

        const char* __cdecl ItemTableWeaponName_Hook(std::int32_t row)
        {
            const auto name = ItemTableWeaponName_Trampoline(row);
            if (loadingWeaponsThread.load() != GetCurrentThreadId() || !name || !*name || filmWeapons.empty())
                return name;
            if (filmWeapons.contains(std::string(name) + "_mp"))
                return name;
            passedOver.emplace_back(name);
            return "";
        }

        void __cdecl CG_SetupWeaponConfigString_Hook()
        {
            typedef const char*(__cdecl * CG_GetConfigString_t)(std::int32_t index);
            const auto getConfigString =
                reinterpret_cast<CG_GetConfigString_t>(GetGameAddresses().CG_GetConfigString());
            filmWeapons.clear();
            passedOver.clear();
            for (std::int32_t i = 0; i < WEAPON_CONFIG_STRING_COUNT; ++i)
            {
                const auto text = getConfigString(WEAPON_CONFIG_STRINGS + i);
                if (!text || !*text)
                    continue;
                // ("index name variants")
                std::istringstream fields(text);
                std::string index, name;
                if (fields >> index >> name)
                    filmWeapons.insert(name);
            }
            loadingWeaponsThread = GetCurrentThreadId();
            CG_SetupWeaponConfigString_Trampoline();
            loadingWeaponsThread = 0;
            if (!passedOver.empty())
            {
                std::string names;
                for (const auto& name : passedOver)
                    names += " " + name;
                LOG_INFO("T6: weapons numbered as the film has them ({} of its): the item table's{} passed over",
                         filmWeapons.size(), names);
            }
        }

        constexpr std::int32_t DEMO_STATE_PLAYING = 2;
        // the snapshot's time, in the structure at 0x11C7D74: it moves in steps of 100 ms (10 snapshots a second)
        constexpr std::uintptr_t CG_TIME = 0x58;
        // cg->time in the client game's cg ([0x113F18C]): the time each frame is drawn at, between snapshots, which
        // CG_CalcViewValues stamps on the refdef (cg+0x4D8FC)
        constexpr std::uintptr_t CG_VIEW_TIME = 0x4808C;
        constexpr std::size_t FILM_NAME_SIZE = 256;
        // the theater's snapshot table (RE-NOTES.md): entries of 0x30 bytes, +0x04 the offset in the .demo file
        constexpr std::uintptr_t SNAPSHOTS = 0x60580;
        constexpr std::uintptr_t SNAPSHOT_SIZE = 0x30;
        constexpr std::uintptr_t SNAPSHOT_FILE_OFFSET = 0x04;
        constexpr std::uintptr_t SNAPSHOT_COUNT = 0x63490;

        template <typename T>
        T ReadGlobal(std::uintptr_t address)
        {
            return *reinterpret_cast<const volatile T*>(address);
        }

        std::uintptr_t GetCg()
        {
            return ReadGlobal<std::uintptr_t>(GetGameAddresses().cgPointer());
        }

        std::filesystem::path GetFilmFolder()
        {
            char exePath[MAX_PATH]{};
            GetModuleFileNameA(nullptr, exePath, MAX_PATH);
            return std::filesystem::path(exePath).parent_path() / "Plugins" / "OpenNetStorage" / "Cloud" / "FILM_MP";
        }

        // the film's times and summary (its players and bookmarks), read once per file
        std::mutex timesMutex;
        std::filesystem::path timesPath;
        std::optional<FilmTimes> times;
        std::shared_ptr<const FilmSummaryLogic::Summary> summary;

        // the film's file, found once per film (see FindFilmFile)
        std::mutex fileMutex;
        std::filesystem::path filmFile;
        struct SelectedFilm
        {
            std::filesystem::path path;
            const void* data;
        };
        std::optional<SelectedFilm> selectedFilm;
        bool filmFileSearched = false;
        // when the film's file was last looked for without being found, and whether that was said
        std::uint64_t filmFileSearchedAt = 0;
        bool filmFileMissLogged = false;

        constexpr std::uintptr_t SNAPSHOT_TIME = 0x08;

        // Seeking (SeekTo): demo_back restores the last snapshot at or before a time, but not the first snapshot
        // (demo_back 660 and 400 did nothing, while 15300 went to the second's 10601), for which demo_jumptostart is
        // there; demo_forward with a time does nothing (all seen in the game). So a seek goes back with
        // demo_back when it has to, then plays forward at a raised timescale, slowing as it nears the time, and puts
        // the speed and the pause back once there.
        enum class SeekState
        {
            Idle,
            Jumping,     // demo_back sent, waiting for the film to go back
            Forwarding,  // playing on to the time
        };
        constexpr std::uint64_t SEEK_INTERVAL_MS = 80;    // how often a dragged timeline sends demo_back
        constexpr std::uint64_t JUMP_TIMEOUT_MS = 1500;   // a demo_back that didn't go back
        bool retriedJump = false;                         // the jump back was tried with the other command too
        // The game's demo_back goes to a snapshot and plays on from it to the time asked, which it can land some way
        // past (a few hundred milliseconds, more some times); that is a jump that worked, not one to answer with a
        // restart of the whole film. Where the film was when the jump was sent, the earliest it has been since, and how
        // many times the jump was sent again a little earlier
        std::int32_t seekFromTime = 0;
        std::int32_t seekLowest = 0;
        // the film's time the frame before (it only goes up while it plays, so any step down is a jump), and whether
        // a step down was seen since the jump was sent (a snapshot just behind the film is a step of 100 ms or less,
        // which the film's then playing on for the wait of the jump would otherwise pass for a jump that didn't go)
        std::int32_t seekPrevTime = 0;
        bool jumpWent = false;
        int lowerRetries = 0;
        constexpr std::int32_t LANDING_SLACK_MS = 400;   // a landing this far past the time is taken as there
        // a jump that landed further past is sent again this many times, earlier each time, before the landing is taken
        // as it is (a restart of the film, with its Preparing screen, is for a time near its start only)
        constexpr int MAX_LOWER_RETRIES = 5;
        // the film's time below which a seek may be answered with a restart (demo_jumptostart) when a jump back didn't
        // go: demo_back goes to a snapshot, and before the second there is none to go to
        constexpr std::int32_t RESTART_MAX_MS = SeekPlan::RESTART_MAX_MS;
        constexpr std::uint64_t STALL_TIMEOUT_MS = 2000;  // forwarding that doesn't move (the film's end)
        // (the editor's game view keeps its frame while it plays on fast, Renderer.cpp; the seek's speed is SeekPlan's)
        // A seek forward jumps to a snapshot already recorded on the way to the target when it's this far ahead (the
        // film played there before), instead of playing all of it fast; given up for the film if demo_back doesn't go
        // forward
        constexpr std::int32_t FORWARD_JUMP_MIN_MS = 3000;
        constexpr std::uint64_t FORWARD_JUMP_TIMEOUT_MS = 500;
        bool forwardJumpsWork = true;
        bool jumpingForward = false;
        constexpr std::int32_t SEEK_TOLERANCE_MS = 10;
        // An engine jump can land after its argument when it restores a nearby snapshot.
        constexpr std::int32_t BACKWARD_PREROLL_MS = 1000;

        std::atomic<std::int32_t> pendingSeek = -1;
        SeekState seekState = SeekState::Idle;
        std::int32_t seekTarget = 0;
        std::int32_t backwardJump = 0;
        std::uint64_t seekStepStarted = 0;  // when the jump was sent, or when the film last moved while forwarding
        std::int32_t seekLastTime = 0;
        // the timescale forwarding set last, and the film's milliseconds a frame moves at a timescale of 1 (measured
        // as it plays on), so the last step lands on the target's millisecond rather than up to a frame past it
        float seekScale = 1.0f;
        float msPerFrame = 16.0f;
        std::uint64_t lastJumpSent = 0;
        // the last jump went to the film's start (demo_jumptostart), which may be after the target
        bool jumpedToStart = false;
        // Whether demo_back goes to the film's first snapshot when that is all there is before the time (seen in the
        // game's log, SeekPlan.hpp); false once one didn't, and a jump back to there is a restart again. And whether
        // the jump sent now relies on it
        bool firstSnapshotJumps = true;
        bool jumpsToFirst = false;
        // how long the slowest of the last frames took, by the wall clock, and when the last frame was: the seek's
        // speed is held so that a long frame doesn't pass much of the film at once (SeekPlan::ForwardScale)
        std::uint64_t seekFrameAt = 0;
        float seekSlowFrameMs = 40.0f;
        // the target while a seek runs, for GetSeekTarget (read by the UI thread)
        std::atomic<std::int32_t> activeTarget = -1;
        // what the seek changed, put back at its end
        float savedTimescale = 1.0f;
        bool savedPause = false;

        bool wasPlaying = false;
        // a film that started and isn't told to core yet, while its file is looked for (as long as FILM_START_WAIT_MS)
        bool startPending = false;
        std::uint64_t startPendingSince = 0;
        constexpr std::uint64_t FILM_START_WAIT_MS = 5000;
        // whether core was given the film's length (OnDemoBoundsDetermined)
        bool boundsTold = false;
        // demo_pause as it was last seen, to tell which side changed it
        bool lastGamePause = false;
    }  // namespace

    bool IsFilmPlaying()
    {
        const auto& addresses = GetGameAddresses();
        return ReadGlobal<std::int32_t>(addresses.demoState()) == DEMO_STATE_PLAYING &&
               ReadGlobal<std::uintptr_t>(addresses.theater()) != 0 && GetCg() != 0;
    }

    std::int32_t GetSnapshotTime()
    {
        if (!IsFilmPlaying())
            return 0;
        return ReadGlobal<std::int32_t>(GetCg() + CG_TIME);
    }

    // The frame's time, so the timeline and the dolly camera move every frame, not 10 times a second. It's taken only
    // while it's within a second of the snapshot's, the time everything else here was seen to use.
    std::int32_t GetFilmTime()
    {
        const auto snapshot = GetSnapshotTime();
        if (!snapshot)
            return 0;
        const auto viewCg = ReadGlobal<std::uintptr_t>(GetGameAddresses().cgViewPointer());
        if (!viewCg)
            return snapshot;
        const auto time = ReadGlobal<std::int32_t>(viewCg + CG_VIEW_TIME);
        return std::abs(time - snapshot) <= 1000 ? time : snapshot;
    }

    namespace
    {
        // the offsets in the .demo file of the chunks the theater's snapshots so far start at (the first is the second
        // chunk's, 8 + the size of the first)
        std::vector<std::uint32_t> GetSnapshotFileOffsets()
        {
            std::vector<std::uint32_t> offsets;
            const auto theater = ReadGlobal<std::uintptr_t>(GetGameAddresses().theater());
            if (!theater)
                return offsets;
            const auto count = ReadGlobal<std::int32_t>(theater + SNAPSHOT_COUNT);
            // the first is there from the start, before the count says so
            for (std::int32_t i = 0; i < std::clamp(count, 1, 64); ++i)
            {
                // (an entry not filled yet, or cleared as the film starts again, has 0)
                const auto offset =
                    ReadGlobal<std::uint32_t>(theater + SNAPSHOTS + i * SNAPSHOT_SIZE + SNAPSHOT_FILE_OFFSET);
                if (offset != 0)
                    offsets.push_back(offset);
            }
            return offsets;
        }

        // whether a chunk of the file starts at each offset: walking its chunk headers lands on every one of them
        // (checked on the test film: its snapshots' 5224, 13490, 25851, 50847 and 66278 are all chunk starts)
        bool FileHasChunksAt(const std::filesystem::path& path, const std::vector<std::uint32_t>& offsets)
        {
            std::ifstream file(path, std::ios::binary);
            if (!file)
                return false;
            file.seekg(0, std::ios::end);
            const auto size = static_cast<std::uint64_t>(file.tellg());

            std::vector<std::uint32_t> wanted(offsets);
            std::sort(wanted.begin(), wanted.end());
            std::size_t next = 0;
            std::uint64_t offset = 0;
            while (next < wanted.size() && offset + 8 <= size)
            {
                if (offset == wanted[next])
                    ++next;
                else if (offset > wanted[next])
                    return false;

                std::uint32_t header[2]{};
                file.seekg(static_cast<std::streamoff>(offset));
                if (!file.read(reinterpret_cast<char*>(header), sizeof(header)) || header[0] == 0)
                    return false;
                offset += 8 + header[0];
            }
            return next == wanted.size();
        }

        // Redacted doesn't give the theater the file's name (its name buffer holds the film's title, "Film"), so the
        // file is the one in the film folder whose chunks start where the theater's snapshots do. With several that
        // fit, the newest.
        // The film's bytes are in the theater's film buffer from the start (0x3205678: the lobby's download, or the
        // Demo tab), so the file is the one in the film folder with the same bytes: at once, and exact even when
        // several films start alike (the snapshots told them apart only as the film played on)
        std::filesystem::path FindFilmFileByBuffer()
        {
            const auto film = GetGameAddresses().filmBuffer();
            const auto data = *reinterpret_cast<const char* const*>(film);
            const auto size = *reinterpret_cast<const std::uint32_t*>(film + 4);
            if (!data || size < 16)
                return {};

            std::error_code error;
            for (const auto& entry : std::filesystem::directory_iterator(GetFilmFolder(), error))
            {
                if (!entry.is_regular_file(error) || _stricmp(entry.path().extension().string().c_str(), ".demo") != 0)
                    continue;
                if (entry.file_size(error) != size)
                    continue;
                std::ifstream file(entry.path(), std::ios::binary);
                std::vector<char> bytes(size);
                if (file.read(bytes.data(), size) && std::memcmp(bytes.data(), data, size) == 0)
                    return entry.path();
            }
            return {};
        }

        std::filesystem::path FindFilmFile()
        {
            // The editor supplied this exact buffer. Keep its path even when the Theater folder contains
            // a byte-identical copy with a different name, which may have its own scene and keyframes.
            if (selectedFilm &&
                ReadGlobal<std::uintptr_t>(GetGameAddresses().filmBuffer()) ==
                    reinterpret_cast<std::uintptr_t>(selectedFilm->data))
                return selectedFilm->path;

            if (auto byBuffer = FindFilmFileByBuffer(); !byBuffer.empty())
                return byBuffer;

            const auto offsets = GetSnapshotFileOffsets();
            if (offsets.empty())
                return {};

            std::error_code error;
            std::filesystem::path best;
            std::filesystem::file_time_type bestTime{};
            std::size_t matches = 0;
            for (const auto& entry : std::filesystem::directory_iterator(GetFilmFolder(), error))
            {
                if (!entry.is_regular_file(error) || _stricmp(entry.path().extension().string().c_str(), ".demo") != 0)
                    continue;
                if (!FileHasChunksAt(entry.path(), offsets))
                    continue;
                ++matches;
                const auto time = entry.last_write_time(error);
                if (best.empty() || time > bestTime)
                {
                    best = entry.path();
                    bestTime = time;
                }
            }
            if (matches > 1)
                LOG_WARN("T6: {} films fit the theater's snapshots; taking the newest, {}", matches,
                         best.filename().string());
            return best;
        }
    }  // namespace

    std::string GetFilmTitle()
    {
        const auto buffer = reinterpret_cast<const char*>(GetGameAddresses().filmName());
        std::string name(buffer, strnlen(buffer, FILM_NAME_SIZE));
        if (name.size() > 5 && _stricmp(name.c_str() + name.size() - 5, ".demo") == 0)
            name.resize(name.size() - 5);
        return name;
    }

    std::filesystem::path GetFilmPath()
    {
        if (!IsFilmPlaying())
            return {};
        std::lock_guard lock(fileMutex);
        // Looked for again twice a second until it's found: as the film starts, the theater's snapshots can still be
        // the last film's or half cleared, which no file fits
        const auto now = GetTickCount64();
        if (!filmFileSearched || (filmFile.empty() && now - filmFileSearchedAt >= 500))
        {
            filmFileSearched = true;
            filmFileSearchedAt = now;
            filmFile = FindFilmFile();
            if (!filmFile.empty())
                LOG_INFO("T6: the film's file is {}", filmFile.filename().string());
            else if (!filmFileMissLogged)
            {
                filmFileMissLogged = true;
                LOG_WARN("T6: no film in {} fits the theater's snapshots (yet)", GetFilmFolder().string());
            }
        }
        return filmFile;
    }

    std::string GetFilmName()
    {
        const auto path = GetFilmPath();
        return path.empty() ? GetFilmTitle() : path.stem().string();
    }

    namespace
    {
        // the party session (0x12A7000) and the session mode mask (0x2560890), read out of xpartyplaydemo's code:
        // 6A 05 E8 <Com_SessionMode_IsMode> ... 68 <session>; Com_SessionMode_IsMode is 8B 4C 24 04 B8 01 00 00 00
        // D3 E0 85 05 <mask>
        struct LobbyAddresses
        {
            std::uintptr_t session = 0;
            std::uintptr_t modeMask = 0;
        };

        std::optional<LobbyAddresses> GetLobbyAddresses()
        {
            static const std::optional<LobbyAddresses> lobby = []() -> std::optional<LobbyAddresses> {
                const auto handler = GetGameAddresses().xpartyPlayDemo();
                const auto code = reinterpret_cast<const std::uint8_t*>(handler);
                if (code[0] != 0x6A || code[1] != 0x05 || code[2] != 0xE8 || code[14] != 0x68)
                {
                    LOG_ERROR("T6: xpartyplaydemo at {:#x} isn't as expected", handler);
                    return std::nullopt;
                }
                const auto isMode = handler + 7 + *reinterpret_cast<const std::int32_t*>(handler + 3);
                static constexpr std::uint8_t IS_MODE[] = {0x8B, 0x4C, 0x24, 0x04, 0xB8, 0x01, 0x00,
                                                           0x00, 0x00, 0xD3, 0xE0, 0x85, 0x05};
                if (std::memcmp(reinterpret_cast<const void*>(isMode), IS_MODE, sizeof(IS_MODE)) != 0)
                {
                    LOG_ERROR("T6: Com_SessionMode_IsMode at {:#x} isn't as expected", isMode);
                    return std::nullopt;
                }
                LobbyAddresses result{*reinterpret_cast<const std::uintptr_t*>(handler + 15),
                                      *reinterpret_cast<const std::uintptr_t*>(isMode + 13)};
                LOG_DEBUG("T6: the party session at {:#x}, the session mode at {:#x}", result.session,
                          result.modeMask);
                return result;
            }();
            return lobby;
        }

        // the session's fields that 0x675E90 checks before it sets up the players: +0x9590 1 (running), +0x958C and
        // +0x9584 set (0x6985E0, 0x5C8570, 0x6D2880)
        constexpr std::uintptr_t SESSION_STATE = 0x9590;
        constexpr std::uintptr_t SESSION_HOSTING = 0x958C;
        constexpr std::uintptr_t SESSION_READY = 0x9584;
        // SESSIONMODE_THEATER, the bit xpartyplaydemo tests first
        constexpr std::uint32_t SESSION_MODE_THEATER = 5;
    }  // namespace

    namespace
    {
        // A diagnostic for the game's start and for films: for a while after the mod loads and after a film starts,
        // the first few crashing exceptions are logged (where, the registers, the return addresses on the stack in the
        // game and in its plugins) before the game's own handler sees them. Nothing is handled here.
        std::atomic<std::uint64_t> crashWatchUntil = 0;
        std::atomic<int> crashesLogged = 0;
        // (reading the stack can raise an exception of its own, which comes back here)
        thread_local bool inCrashLog = false;

        bool IsGameCode(std::uintptr_t address)
        {
            static const auto range = []() {
                const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleA(nullptr));
                const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
                const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
                return std::pair(base, base + nt->OptionalHeader.SizeOfImage);
            }();
            return address >= range.first && address < range.second;
        }

        std::string Lower(std::string text)
        {
            for (auto& c : text)
                if (c >= 'A' && c <= 'Z')
                    c = static_cast<char>(c + ('a' - 'A'));
            return text;
        }

        // a module in the game's folder or below it (the game, its plugins, ReShade's dll), not Windows'
        bool IsGameFolderModule(std::uintptr_t address)
        {
            static const auto folder = [] {
                char path[MAX_PATH]{};
                GetModuleFileNameA(nullptr, path, MAX_PATH);
                return Lower(std::filesystem::path(path).parent_path().string());
            }();
            HMODULE module = nullptr;
            char name[MAX_PATH]{};
            if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                    reinterpret_cast<LPCSTR>(address), &module) ||
                !GetModuleFileNameA(module, name, MAX_PATH))
                return false;
            return Lower(name).starts_with(folder);
        }

        std::string DescribeAddress(std::uintptr_t address)
        {
            HMODULE module = nullptr;
            char name[MAX_PATH]{};
            if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   reinterpret_cast<LPCSTR>(address), &module) &&
                GetModuleFileNameA(module, name, MAX_PATH))
                return std::format("{:#x} ({}+{:#x})", address, std::filesystem::path(name).filename().string(),
                                   address - reinterpret_cast<std::uintptr_t>(module));
            return std::format("{:#x}", address);
        }

        // What an exception was, for the log: where, the registers, the game's code addresses on the stack (most of
        // them return addresses) and its plugins' (by module), and the memory left (a 32-bit game short of it fails its
        // allocations, and goes on with null pointers)
        void LogException(const EXCEPTION_POINTERS* info, const char* what)
        {
            const auto code = info->ExceptionRecord->ExceptionCode;
            const auto* c = info->ContextRecord;
            std::string line = std::format("T6: {} {:#x} at {}", what, static_cast<std::uint32_t>(code),
                                           DescribeAddress(reinterpret_cast<std::uintptr_t>(
                                               info->ExceptionRecord->ExceptionAddress)));
            if (code == EXCEPTION_ACCESS_VIOLATION && info->ExceptionRecord->NumberParameters >= 2)
                line += std::format(" ({} {:#x})", info->ExceptionRecord->ExceptionInformation[0] ? "writing" : "reading",
                                    info->ExceptionRecord->ExceptionInformation[1]);
            // (a C++ exception's own address is where the runtime raised it: its type and message say more)
            if (const auto cpp = Faults::DescribeCpp(info->ExceptionRecord); !cpp.empty())
                line += ", a C++ exception: " + cpp;
            line += std::format("; eax={:#x} ebx={:#x} ecx={:#x} edx={:#x} esi={:#x} edi={:#x} ebp={:#x} esp={:#x}",
                                c->Eax, c->Ebx, c->Ecx, c->Edx, c->Esi, c->Edi, c->Ebp, c->Esp);
            LOG_ERROR("{}", line);

            std::string stack;
            std::string plugins;
            int found = 0;
            int foundInPlugins = 0;
            for (std::uintptr_t p = c->Esp; p < c->Esp + 0x1000 && (found < 24 || foundInPlugins < 12); p += 4)
            {
                std::uintptr_t value = 0;
                if (IsBadReadPtr(reinterpret_cast<const void*>(p), 4))
                    break;
                value = *reinterpret_cast<const std::uintptr_t*>(p);
                if (IsGameCode(value))
                {
                    if (found < 24)
                        stack += std::format(" {:#x}", value);
                    ++found;
                }
                else if (value > 0x10000 && foundInPlugins < 12 && IsGameFolderModule(value))
                {
                    plugins += " " + DescribeAddress(value);
                    ++foundInPlugins;
                }
            }
            LOG_ERROR("T6: the game's addresses on the stack:{}", stack);
            if (!plugins.empty())
                LOG_ERROR("T6: plugins' addresses on the stack:{}", plugins);
            LOG_ERROR("T6: memory: {}", Faults::DescribeMemory());
        }

        LONG CALLBACK LogCrash(EXCEPTION_POINTERS* info)
        {
            const auto code = info->ExceptionRecord->ExceptionCode;
            const bool crash = code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_ILLEGAL_INSTRUCTION ||
                               code == EXCEPTION_INT_DIVIDE_BY_ZERO || code == EXCEPTION_STACK_OVERFLOW ||
                               code == EXCEPTION_PRIV_INSTRUCTION || code == 0xC0000374;  // STATUS_HEAP_CORRUPTION
            if (!crash || inCrashLog || GetTickCount64() > crashWatchUntil || crashesLogged.fetch_add(1) >= 4)
                return EXCEPTION_CONTINUE_SEARCH;
            inCrashLog = true;
            LogException(info, "exception");
            inCrashLog = false;
            return EXCEPTION_CONTINUE_SEARCH;
        }

        // ---- Freezes: when the game's frames stop for FREEZE_MS, what each of its threads is doing (where it is and
        // the game's code addresses on its stack), once per freeze and again if it's still frozen after another
        // FREEZE_AGAIN_MS: a film the game hangs on says where in the log
        constexpr std::uint64_t FREEZE_MS = 8000, FREEZE_AGAIN_MS = 20000;
        std::atomic<std::uint64_t> lastFrameAt = 0;
        std::atomic<DWORD> mainThreadId = 0;
        // the largest free block of the address space as the watchdog last measured it (GetLargestFreeBlock)
        constexpr std::uint64_t NOT_MEASURED = ~0ull;
        std::atomic<std::uint64_t> largestFreeBlock = NOT_MEASURED;

        // a thread's line for the log (empty for one with nothing of the game's), and whether it runs the game's code
        std::pair<std::string, bool> DescribeThread(DWORD id, bool main)
        {
            const auto thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE,
                                           id);
            if (!thread)
                return {};
            // (nothing allocated, logged or asked of the loader while it's suspended: it may hold the heap's, the
            // log's or the loader's lock; the game folder's modules found before)
            IsGameCode(0);
            std::vector<std::pair<std::uintptr_t, std::uintptr_t>> modules;
            {
                std::array<HMODULE, 512> handles{};
                DWORD needed = 0;
                if (EnumProcessModules(GetCurrentProcess(), handles.data(), sizeof(handles), &needed))
                    for (std::size_t i = 0; i < std::min<std::size_t>(needed / sizeof(HMODULE), handles.size()); ++i)
                    {
                        MODULEINFO info{};
                        const auto base = reinterpret_cast<std::uintptr_t>(handles[i]);
                        if (GetModuleInformation(GetCurrentProcess(), handles[i], &info, sizeof(info)) &&
                            IsGameFolderModule(base) && !IsGameCode(base))
                            modules.emplace_back(base, base + info.SizeOfImage);
                    }
            }
            const auto inModule = [&](std::uintptr_t value) {
                for (const auto& [from, to] : modules)
                    if (value >= from && value < to)
                        return true;
                return false;
            };
            std::array<std::uintptr_t, 32> values{};
            std::size_t count = 0;
            std::uintptr_t eip = 0;
            bool read = false;
            const std::size_t most = main ? values.size() : 12;
            if (SuspendThread(thread) != static_cast<DWORD>(-1))
            {
                CONTEXT context{};
                context.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
                if (GetThreadContext(thread, &context))
                {
                    read = true;
                    eip = context.Eip;
                    // (as far as its stack's committed memory goes: no reads that fault)
                    MEMORY_BASIC_INFORMATION region{};
                    std::uintptr_t end = context.Esp;
                    if (VirtualQuery(reinterpret_cast<const void*>(context.Esp), &region, sizeof(region)) ==
                            sizeof(region) &&
                        region.State == MEM_COMMIT && (region.Protect & (PAGE_READWRITE | PAGE_READONLY)))
                        end = std::min<std::uintptr_t>(context.Esp + 0x2000,
                                                       reinterpret_cast<std::uintptr_t>(region.BaseAddress) +
                                                           region.RegionSize);
                    for (std::uintptr_t p = context.Esp; p + 4 <= end && count < most; p += 4)
                    {
                        const auto value = *reinterpret_cast<const std::uintptr_t*>(p);
                        if (IsGameCode(value) || inModule(value))
                            values[count++] = value;
                    }
                }
                ResumeThread(thread);
            }
            CloseHandle(thread);
            if (!read || (!main && count == 0 && !IsGameCode(eip)))
                return {};
            std::string stack;
            for (std::size_t i = 0; i < count; ++i)
                stack += " " + (IsGameCode(values[i]) ? std::format("{:#x}", values[i]) : DescribeAddress(values[i]));
            return {std::format("T6: {}thread {} at {}; on its stack:{}", main ? "the game's main " : "", id,
                                DescribeAddress(eip), stack.empty() ? " nothing of the game's" : stack),
                    IsGameCode(eip)};
        }

        // The memory left, measured every MEMORY_READ_MS (the editor's note that the game is nearly out of memory is made
        // from it, see GetLargestFreeBlock) and as a line in the log every MEMORY_LOG_MS: how a game that ran out of it
        // got there (a 32-bit game fails what it allocates, and goes on or ends as that falls out). A warning when it is
        // nearly gone, and a line as soon as its largest block falls below the editor's note's line: the next one may
        // come after the crash.
        constexpr std::uint64_t MEMORY_READ_MS = 5000, MEMORY_LOG_MS = 30000;
        void LogMemory(const Faults::MemoryStats& stats)
        {
            // (what the address space is made of, and its largest pieces and whose: where it went is the question)
            if (stats.freeAddressSpace < (384ull << 20) || stats.largestFreeBlock < (96ull << 20))
                LOG_WARN("T6: the game is nearly out of memory: {}; {}; its largest pieces: {}",
                         Faults::DescribeMemory(stats), Faults::DescribeUse(stats), Faults::DescribeBiggestRegions(6));
            else
                LOG_INFO("T6: memory: {}; {}; its largest pieces: {}", Faults::DescribeMemory(stats),
                         Faults::DescribeUse(stats), Faults::DescribeBiggestRegions(6));
#ifdef IRIS_RT
            LOG_INFO("T6: memory, reserved: {}", Faults::DescribeReserved(5));
#endif
        }

        // The game's error as Com_Error puts it in these dvars for its popup, read from the watching thread: the frame
        // loop's own note of them (see the diagnostic there) isn't reached once the game is frozen, and a film the game
        // drops freezes it, as the teardown after Com_Error waits for drawing that never finishes. Empty when none.
        std::string DescribeGameError()
        {
            constexpr std::array<const char*, 4> NAMES = {"ui_errorTitle", "ui_errorMessage", "ui_errorMessageDebug",
                                                          "com_errorMessage"};
            std::string text;
            for (const auto* name : NAMES)
            {
                const auto dvar = Functions::FindDvar(name);
                if (!dvar || IsBadReadPtr(dvar, sizeof(*dvar)) || dvar->type != Structures::DVAR_TYPE_STRING)
                    continue;
                const char* value = dvar->current.string;
                if (!value || IsBadReadPtr(value, 1) || !*value)
                    continue;
                std::string copy(value, strnlen(value, 400));
                std::ranges::replace(copy, '\n', ' ');
                text += std::format("{}{} '{}'", text.empty() ? "" : ", ", name, copy);
            }
            return text;
        }

        void WatchForFreezes()
        {
            static std::once_flag started;
            std::call_once(started, []() {
                std::thread([]() {
                    std::uint64_t reportedAt = 0;
                    std::uint64_t lastMemoryReadAt = 0;
                    std::uint64_t lastMemoryLogAt = 0;
                    bool nearlyOut = false;
                    for (;;)
                    {
                        Sleep(1000);
                        if (const auto tick = GetTickCount64(); tick - lastMemoryReadAt >= MEMORY_READ_MS)
                        {
                            lastMemoryReadAt = tick;
                            const auto stats = Faults::ReadMemory();
                            largestFreeBlock = stats.largestFreeBlock;
                            // (the lines of the note: below the first, and not again until it has been over the second)
                            const bool wasNearlyOut = nearlyOut;
                            if (stats.largestFreeBlock < Components::AddressSpaceLogic::NEARLY_OUT_BLOCK)
                                nearlyOut = true;
                            else if (stats.largestFreeBlock >= Components::AddressSpaceLogic::RECOVERED_BLOCK)
                                nearlyOut = false;
                            if (tick - lastMemoryLogAt >= MEMORY_LOG_MS || (nearlyOut && !wasNearlyOut))
                            {
                                lastMemoryLogAt = tick;
                                LogMemory(stats);
                            }
                        }
                        const auto last = lastFrameAt.load();
                        const auto now = GetTickCount64();
                        if (last == 0 || now - last < FREEZE_MS)
                        {
                            reportedAt = 0;
                            continue;
                        }
                        if (reportedAt != 0 && now - reportedAt < FREEZE_AGAIN_MS)
                            continue;
                        reportedAt = now;
                        LOG_WARN("T6: the game hasn't drawn a frame for {} s; memory: {}; what its threads are doing:",
                                 (now - last) / 1000, Faults::DescribeMemory());
                        if (const auto error = DescribeGameError(); !error.empty())
                            LOG_WARN("T6: the game's last error, if it stopped on one: {}", error);
                        // (all read first, then logged: those running the game's code first, as a busy one is
                        // likely what it's stuck in, then the drawing thread, then the rest)
                        const auto mainId = mainThreadId.load();
                        std::vector<std::pair<std::string, bool>> lines;
                        if (mainId)
                            lines.push_back(DescribeThread(mainId, true));
                        const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
                        if (snapshot != INVALID_HANDLE_VALUE)
                        {
                            THREADENTRY32 entry{.dwSize = sizeof(THREADENTRY32)};
                            for (auto more = Thread32First(snapshot, &entry); more;
                                 more = Thread32Next(snapshot, &entry))
                                if (entry.th32OwnerProcessID == GetCurrentProcessId() &&
                                    entry.th32ThreadID != GetCurrentThreadId() && entry.th32ThreadID != mainId)
                                    lines.push_back(DescribeThread(entry.th32ThreadID, false));
                            CloseHandle(snapshot);
                        }
                        std::ranges::stable_partition(lines, [](const auto& line) { return line.second; });
                        for (const auto& [line, busy] : lines)
                            if (!line.empty())
                                LOG_WARN("{}{}", line, busy ? " (running the game's code)" : "");
                    }
                }).detach();
            });
        }

        void WatchForCrash(std::uint32_t milliseconds = 60000)
        {
            static const auto handler = AddVectoredExceptionHandler(1, LogCrash);
            (void)handler;
            crashesLogged = 0;
            crashWatchUntil = GetTickCount64() + milliseconds;
            LOG_DEBUG("T6: watching for crashes for {} s; memory: {}", milliseconds / 1000, Faults::DescribeMemory());
        }

        // ---- The game's last-chance exception filter (0x68B930): ReportFault, then Com_Error(0, "Unhandled exception
        // caught\n"). With a film playing that ends the film (0x67B870, 0x66DDA0) and then waits for good on an event its
        // own teardown never sets: both crashes of 2026-12-04 left the game frozen for minutes, until it was killed, and
        // said nothing of what had crashed it. So a crash that gets this far is logged in full, whatever it is and
        // whenever it comes (the watch above is for the first ones, which the game may handle itself), and a film that
        // was playing ends the game here, as the crash would have.
        // (the filter is the game's, which returns with a plain ret, so this does: the same convention)
        LONG(__cdecl* UnhandledFilter_Trampoline)(EXCEPTION_POINTERS*) = nullptr;

        LONG __cdecl UnhandledFilter_Hook(EXCEPTION_POINTERS* info)
        {
            static std::atomic<bool> entered = false;
            if (info && !entered.exchange(true))
            {
                bool film = false;
                try
                {
                    film = IsFilmPlaying();
                }
                catch (...)
                {
                }
                // (logged by another thread, and waited for a few seconds only: a crash inside the log's own lock, or
                // the loader's, would hang here for good otherwise, which is what this is to keep from)
                const auto thread = GetCurrentThreadId();
                const auto done = std::make_shared<std::atomic<bool>>(false);
                try
                {
                    std::thread([info, film, thread, done]() {
                        try
                        {
                            LOG_ERROR("T6: the game crashed (its last-chance exception filter ran), on thread {}, {}",
                                      thread,
                                      thread == mainThreadId.load() ? "the game's main thread"
                                                                    : "not the game's main thread");
                            LogException(info, "exception");
                            LOG_ERROR("T6: {}",
                                      film ? "a film was playing: the game ends here (the game's own handling of this "
                                             "would wait for good on the film's teardown)"
                                           : "the game's own handling of it follows");
                        }
                        catch (...)
                        {
                            // (the log was all this was for)
                        }
                        done->store(true);
                    }).detach();
                    for (int waited = 0; waited < 3000 && !done->load(); waited += 10)
                        Sleep(10);
                }
                catch (...)
                {
                }
                if (film)
                    TerminateProcess(GetCurrentProcess(), info->ExceptionRecord->ExceptionCode);
            }
            return UnhandledFilter_Trampoline(info);
        }

        // the lobby's chosen film (SetTheaterFileInfo, 0x977330, copies it to 0x3208198 through 0x585130)
        void LogLobbyFilm()
        {
            const auto text = [](std::uintptr_t address, std::size_t size) {
                const auto chars = reinterpret_cast<const char*>(address);
                return std::string(chars, strnlen(chars, size));
            };
            LOG_DEBUG("T6: the lobby's film: name '{}', description '{}', category '{}', duration {}, pooled {}, "
                      "match {:#x}, file {:#x}; ui_demoname was '{}'",
                      text(0x3208198, 0x40), text(0x32081D8, 0x40), text(0x3208218, 0x20),
                      ReadGlobal<std::int32_t>(0x3208238), ReadGlobal<std::uint8_t>(0x320823C),
                      ReadGlobal<std::uint64_t>(0x3208240), ReadGlobal<std::uint64_t>(0x3208248),
                      [] {
                          const auto dvar = Functions::FindDvar("ui_demoname");
                          return dvar && dvar->current.string ? std::string(dvar->current.string) : std::string();
                      }());
        }
    }  // namespace

    namespace
    {
        // The party of a lobby searches for players (0x6AA860, every party_searchInterval) while it has fewer than
        // party_minplayers, and merges with others once it has party_dedicatedMergeMinPlayers (party_minplayers when
        // that's 0). The lobby the Demo tab opens did both: the search crashed in the LUI's missing
        // SetupMatchmakingQuery (0x6E6A61), and with party_minplayers 1 the merge restarted the client game, which
        // crashed as it began again (0x626C88, 9 s into the film). So neither: a minimum of 1 and a merge at 32.
        // a film the Demo tab started, whose party is kept from searching while it plays (see OnFrame)
        std::atomic<bool> editorFilm = false;

        // The theater records its snapshots (the points a film can go back to, 0x92C680) only while a match may be
        // recorded too (0x591C10): the session's modes with the online game (bit 2 of 0x2562AC4) and demo_enabled.
        // The game's own Theater button has them; the lobby the Demo tab opened from the main menu hadn't the online
        // game, so its films couldn't go back at all. So the Demo tab sets them, as the LUI's SessionModeSetOnlineGame
        // does.
        constexpr std::uint32_t SESSION_MODE_ONLINE = 2;
        void AllowSnapshots()
        {
            const auto modes = reinterpret_cast<volatile std::uint32_t*>(GetGameAddresses().sessionModes());
            const auto before = *modes;
            *modes = before | (1u << SESSION_MODE_ONLINE);
            Functions::SetDvarNumber("demo_enabled", 1.0f);
            if (before != *modes)
                LOG_INFO("T6: the session's modes {:#x} -> {:#x} (the online game), so the theater records snapshots",
                         before, static_cast<std::uint32_t>(*modes));
        }

        void KeepPartyFromSearching()
        {
            Functions::SetDvarNumber("party_minplayers", 1.0f);
            Functions::SetDvarNumber("party_dedicatedMergeMinPlayers", 32.0f);
        }

        bool InGame()
        {
            const auto cl_ingame = Functions::FindDvar("cl_ingame");
            return cl_ingame && cl_ingame->type == Structures::DVAR_TYPE_BOOL && cl_ingame->current.enabled;
        }

        // the party session up as a theater lobby: what xpartyplaydemo and 0x675E90 check
        bool IsTheaterLobbyUp()
        {
            const auto lobby = GetLobbyAddresses();
            if (!lobby || InGame() || IsFilmPlaying())
                return false;
            const auto session = lobby->session;
            const auto modes = ReadGlobal<std::uint32_t>(lobby->modeMask);
            return (modes & (1u << SESSION_MODE_THEATER)) != 0 &&
                   ReadGlobal<std::int32_t>(session + SESSION_STATE) == 1 &&
                   ReadGlobal<std::int32_t>(session + SESSION_HOSTING) != 0 &&
                   ReadGlobal<std::int32_t>(session + SESSION_READY) != 0;
        }

        // A film asked for from the main menu: the Theater's lobby is opened first (setactivemenu theater, 0x8A3CD0,
        // which takes the lobby to its TheaterLobby, 0x49BAA0 case 21), and the film starts once the lobby has been up
        // for LOBBY_SETTLE_MS, or not at all after LOBBY_WAIT_MS.
        struct PendingFilm
        {
            std::filesystem::path file;
            std::uint64_t since = 0;
            std::uint64_t upSince = 0;
            // the lobby's steps sent so far: the party hosted (xstartpartyhost), the theater menu again after it
            bool hostSent = false;
            bool menuAgainSent = false;
        };
        // milliseconds the lobby gets to host its party by itself before xstartpartyhost is sent
        constexpr std::uint64_t HOST_AFTER_MS = 2000;
        std::optional<PendingFilm> pendingFilm;

        // xpartygo, but not for the lobby the Demo tab opened: its party started a match there (the map loaded over
        // the film and the game crashed, 0x626C88, 9 s into it)
        typedef void(__cdecl* XPartyGo_t)();
        XPartyGo_t XPartyGo_Trampoline = nullptr;
        void __cdecl XPartyGo_Hook()
        {
            if (editorFilm || pendingFilm)
            {
                LOG_INFO("T6: not starting the party's match (xpartygo) in the Theater's lobby the editor opened");
                return;
            }
            XPartyGo_Trampoline();
        }

        constexpr std::uint64_t LOBBY_SETTLE_MS = 1500;
        constexpr std::uint64_t LOBBY_WAIT_MS = 30000;

        std::string StartFromLobby(const std::filesystem::path& file);

        void UpdatePendingFilm()
        {
            if (!pendingFilm)
                return;
            const auto now = GetTickCount64();
            // (what the lobby's fields are as it opens, each time they change)
            if (const auto lobby = GetLobbyAddresses())
            {
                const auto session = lobby->session;
                const auto seen = std::format("session state {} hosting {} ready {}, session modes {:#x}, in game {}",
                                              ReadGlobal<std::int32_t>(session + SESSION_STATE),
                                              ReadGlobal<std::int32_t>(session + SESSION_HOSTING),
                                              ReadGlobal<std::int32_t>(session + SESSION_READY),
                                              ReadGlobal<std::uint32_t>(lobby->modeMask), InGame());
                static std::string lastSeen;
                if (seen != lastSeen)
                {
                    lastSeen = seen;
                    LOG_DEBUG("T6: opening the Theater's lobby ({} ms): {}", now - pendingFilm->since, seen);
                }
            }
            const auto lobbyAddresses = GetLobbyAddresses();
            const bool theaterMode =
                lobbyAddresses &&
                (ReadGlobal<std::uint32_t>(lobbyAddresses->modeMask) & (1u << SESSION_MODE_THEATER)) != 0;
            if (!IsTheaterLobbyUp() || !theaterMode)
            {
                // setactivemenu theater opens the lobby's menu and its session (state 1, the theater's mode), but
                // its party isn't hosted (+0x958C, +0x9584 stay 0) as it is from the game's Theater button: so the
                // party is hosted as xstartpartyhost does (0x6BA0B0 on the party session), and the theater's menu
                // asked for again if that took the theater's mode away
                if (const auto lobby = GetLobbyAddresses())
                {
                    const auto session = lobby->session;
                    const bool hosted = ReadGlobal<std::int32_t>(session + SESSION_HOSTING) != 0;
                    const bool theater =
                        (ReadGlobal<std::uint32_t>(lobby->modeMask) & (1u << SESSION_MODE_THEATER)) != 0;
                    if (!hosted && !pendingFilm->hostSent && now - pendingFilm->since >= HOST_AFTER_MS)
                    {
                        KeepPartyFromSearching();
                        AllowSnapshots();
                        pendingFilm->hostSent = true;
                        LOG_INFO("T6: hosting the Theater's party");
                        Functions::Cbuf_AddText("xstartpartyhost");
                    }
                    else if (hosted && !theater && pendingFilm->hostSent && !pendingFilm->menuAgainSent)
                    {
                        pendingFilm->menuAgainSent = true;
                        LOG_INFO("T6: the party is hosted without the theater's mode; opening the Theater's menu again");
                        Functions::Cbuf_AddText("setactivemenu theater");
                    }
                }
                pendingFilm->upSince = 0;
                if (now - pendingFilm->since >= LOBBY_WAIT_MS)
                {
                    LOG_WARN("T6: the Theater's lobby didn't open within {} s; not playing {}", LOBBY_WAIT_MS / 1000,
                             pendingFilm->file.filename().string());
                    pendingFilm.reset();
                }
                return;
            }
            if (!pendingFilm->upSince)
            {
                pendingFilm->upSince = now;
                LOG_DEBUG("T6: the Theater's lobby is up, {} ms after it was opened", now - pendingFilm->since);
            }
            if (now - pendingFilm->upSince < LOBBY_SETTLE_MS)
                return;
            const auto file = std::move(pendingFilm->file);
            pendingFilm.reset();
            if (const auto error = StartFromLobby(file); !error.empty())
                LOG_WARN("T6: not playing {}: {}", file.filename().string(), error);
        }
    }  // namespace

    namespace
    {
        std::atomic<bool> popupsShown = true;
        typedef void(__cdecl* CG_UpdateVisibilityBits_t)(int localClientNum);
        CG_UpdateVisibilityBits_t CG_UpdateVisibilityBits_Trampoline = nullptr;

        // The match's flags without enable_popups while the popups are hidden, for as long as the game reads them
        // here (they are the film's own: put back after)
        void __cdecl CG_UpdateVisibilityBits_Hook(int localClientNum)
        {
            constexpr std::uintptr_t CG_MATCH_FLAGS = 0x68958;
            constexpr std::uint32_t ENABLE_POPUPS = 1u << (8 - 4);
            const auto cg = ReadGlobal<std::uintptr_t>(GetGameAddresses().cgArray());
            const auto flags = cg && !popupsShown ? reinterpret_cast<std::uint32_t*>(cg + CG_MATCH_FLAGS) : nullptr;
            const auto kept = flags ? *flags : 0;
            if (flags)
                *flags &= ~ENABLE_POPUPS;
            CG_UpdateVisibilityBits_Trampoline(localClientNum);
            if (flags)
                *flags = kept;
        }
    }  // namespace

    void SetPopupsShown(bool shown)
    {
        if (popupsShown.exchange(shown) != shown)
            LOG_DEBUG("T6: the HUD's popups {}", shown ? "shown" : "hidden");
    }

    void WatchForCrashes(std::uint32_t milliseconds)
    {
        WatchForCrash(milliseconds);
    }

    std::optional<std::uint64_t> GetLargestFreeBlock()
    {
        const auto block = largestFreeBlock.load();
        if (block == NOT_MEASURED)
            return std::nullopt;
        return block;
    }

    void InstallHooks()
    {
        // (the client's weapons numbered as the film has them: see CG_SetupWeaponConfigString_Hook)
        HookManager::CreateHook(GetGameAddresses().CG_SetupWeaponConfigString(),
                                reinterpret_cast<std::uintptr_t>(CG_SetupWeaponConfigString_Hook),
                                reinterpret_cast<std::uintptr_t*>(&CG_SetupWeaponConfigString_Trampoline));
        HookManager::CreateHook(GetGameAddresses().ItemTableWeaponName(),
                                reinterpret_cast<std::uintptr_t>(ItemTableWeaponName_Hook),
                                reinterpret_cast<std::uintptr_t*>(&ItemTableWeaponName_Trampoline));
        // (the game's freeing of a node's lists, which froze on a list that came back on itself: see above)
        {
            const auto loops = GetGameAddresses().freeNodeLists();
            t6irisFreeNodeListsReturn = loops + 0x60;
            HookManager::WriteJump(loops + 1, reinterpret_cast<std::uintptr_t>(&FreeNodeLists_Hook));
        }
        HookManager::CreateHook(GetGameAddresses().CG_UpdateVisibilityBits(),
                                reinterpret_cast<std::uintptr_t>(CG_UpdateVisibilityBits_Hook),
                                reinterpret_cast<std::uintptr_t*>(&CG_UpdateVisibilityBits_Trampoline));
        HookManager::CreateHook(GetGameAddresses().xpartyGo(), reinterpret_cast<std::uintptr_t>(XPartyGo_Hook),
                                reinterpret_cast<std::uintptr_t*>(&XPartyGo_Trampoline));
        HookManager::CreateHook(GetGameAddresses().partyAutoStart(),
                                reinterpret_cast<std::uintptr_t>(&PartyAutoStart_Hook), &t6irisAutoStartTrampoline);
        // (the game's last-chance exception filter: a crash is logged in full, and a film isn't left frozen: see above)
        try
        {
            HookManager::CreateHook(GetGameAddresses().unhandledFilter(),
                                    reinterpret_cast<std::uintptr_t>(UnhandledFilter_Hook),
                                    reinterpret_cast<std::uintptr_t*>(&UnhandledFilter_Trampoline));
        }
        catch (const std::exception& e)
        {
            LOG_WARN("T6: the game's last-chance exception filter couldn't be hooked ({}): a crash isn't logged here", e.what());
        }
    }

    std::string PlayFilmFromLobby(const std::filesystem::path& file)
    {
        if (pendingFilm)
            return "A film is waiting for the Theater's lobby to open.";
        if (IsFilmPlaying())
            return "A film is playing. Leave it for the Theater's lobby (Escape, then End Film), then play this one "
                   "from here.";
        if (!GetLobbyAddresses())
            return "This game's Theater code isn't the one T6iris knows, so films open from the Theater menu.";
        if (IsTheaterLobbyUp())
            return StartFromLobby(file);
        if (InGame())
            return "Leave this game first, then play the film from the main menu or the Theater's lobby.";

        const auto name = file.stem().string();
        if (name.empty() || name.find_first_of(" \";") != std::string::npos)
            return "The film's file name has a space, quote or semicolon, which the game's demo_play can't take. "
                   "Rename the file in Plugins\\OpenNetStorage\\Cloud\\FILM_MP.";
        LOG_INFO("T6: opening the Theater's lobby for {}", name);
        // The party of a lobby with fewer players than party_minplayers searches for more every party_searchInterval
        // (0x6AA860), which calls the LUI's SetupMatchmakingQuery: the Theater's menus haven't one, and the game crashed
        // reporting it (0x6E6A61, 12 to 16 s after PLAY). The game's own Theater lobby has a minimum of 1, as here.
        KeepPartyFromSearching();
        AllowSnapshots();
        Functions::Cbuf_AddText("setactivemenu theater");
        pendingFilm = PendingFilm{file, GetTickCount64()};
        return {};
    }

    namespace
    {
    std::string StartFromLobby(const std::filesystem::path& file)
    {
        const auto name = file.stem().string();
        if (IsFilmPlaying())
            return "A film is playing. Leave it for the Theater's lobby (Escape, then End Film), then play this one "
                   "from here.";

        const auto lobby = GetLobbyAddresses();
        if (!lobby)
            return "This game's Theater code isn't the one T6iris knows, so films open from the Theater menu.";

        const auto session = lobby->session;
        const auto state = ReadGlobal<std::int32_t>(session + SESSION_STATE);
        const auto hosting = ReadGlobal<std::int32_t>(session + SESSION_HOSTING);
        const auto ready = ReadGlobal<std::int32_t>(session + SESSION_READY);
        const auto modes = ReadGlobal<std::uint32_t>(lobby->modeMask);
        LOG_DEBUG("T6: playing {}: session state {} hosting {} ready {}, session modes {:#x}", name, state, hosting,
                  ready, modes);

        const auto cl_ingame = Functions::FindDvar("cl_ingame");
        const bool inGame = cl_ingame && cl_ingame->type == Structures::DVAR_TYPE_BOOL && cl_ingame->current.enabled;
        if (state != 1 || hosting == 0 || ready == 0 || inGame)
            return "The Theater's lobby isn't ready yet; try again in a moment.";
        if ((modes & (1u << SESSION_MODE_THEATER)) == 0)
            return "Open the game's Theater lobby before playing a film.";

        if (name.empty() || name.find_first_of(" \";") != std::string::npos)
            return "The film's file name has a space, quote or semicolon, which the game's demo_play can't take. "
                   "Rename the file in Plugins\\OpenNetStorage\\Cloud\\FILM_MP.";

        // The theater plays the film from memory (the buffer the lobby's download fills), not from the file: without
        // a film downloaded it read from null and crashed, and after one it played that one. So the file goes in
        // the buffer as the download would leave it: VirtualAlloc'd (the game frees it with VirtualFree), its size,
        // the read position 0.
        std::ifstream input(file, std::ios::binary | std::ios::ate);
        const std::streamoff length = input.tellg();
        if (length <= 0 || length > 0x40000000)
            return std::format("Couldn't read {}.", file.filename().string());
        const auto buffer = VirtualAlloc(nullptr, static_cast<std::size_t>(length), MEM_RESERVE | MEM_COMMIT,
                                         PAGE_READWRITE);
        if (!buffer)
            return "Couldn't get the memory for the film.";
        if (!input.seekg(0) || !input.read(static_cast<char*>(buffer), static_cast<std::streamsize>(length)))
        {
            VirtualFree(buffer, 0, MEM_RELEASE);
            return std::format("Couldn't read {}.", file.filename().string());
        }

        const auto film = GetGameAddresses().filmBuffer();
        auto& data = *reinterpret_cast<void* volatile*>(film);
        auto& size = *reinterpret_cast<volatile std::uint32_t*>(film + 4);
        auto& position = *reinterpret_cast<volatile std::uint32_t*>(film + 8);
        void* const previous = data;
        data = buffer;
        size = static_cast<std::uint32_t>(length);
        position = 0;
        if (previous)
            VirtualFree(previous, 0, MEM_RELEASE);
        {
            std::lock_guard lock(fileMutex);
            selectedFilm = SelectedFilm{file, buffer};
            filmFileSearched = false;
        }

        // Keep the local Theater session from searching or merging during playback.
        KeepPartyFromSearching();
        AllowSnapshots();
        editorFilm = true;
        LOG_INFO("T6: playing {} from the Theater's lobby ({} bytes in the theater's film buffer at {:#x})", name,
                 length, film);
        LogLobbyFilm();
        WatchForCrash();
        Functions::Cbuf_AddText(std::format("set ui_demoname {}", name));
        Functions::Cbuf_AddText("xpartyplaydemo");
        return {};
    }
    }  // namespace

    std::optional<std::vector<std::uint8_t>> ReadFilmSummary(const std::filesystem::path& path)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file)
            return std::nullopt;
        const std::vector<std::uint8_t> data((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());

        // chunks of u32 compressed size, u32 size, then a bare deflate stream; the last whole one is the metadata,
        // which the trailer finds as the game does (past a scene the film carries, see DemoSceneLogic)
        std::size_t offset = 0;
        std::optional<std::pair<std::size_t, std::uint32_t>> last;
        if (const auto layout = DemoSceneLogic::ReadLayout(data))
        {
            std::uint32_t compressed = 0;
            std::memcpy(&compressed, data.data() + layout->summaryStart, 4);
            last = {layout->summaryStart + 8, compressed};
            offset = data.size();
        }
        while (offset + 8 <= data.size())
        {
            std::uint32_t compressed = 0, size = 0;
            std::memcpy(&compressed, data.data() + offset, 4);
            std::memcpy(&size, data.data() + offset + 4, 4);
            if (compressed == 0 || offset + 8 + compressed > data.size())
                break;
            last = {offset + 8, compressed};
            offset += 8 + compressed;
        }
        if (!last)
            return std::nullopt;

        std::uint32_t size = 0;
        std::memcpy(&size, data.data() + last->first - 4, 4);
        auto metadata = Inflate::Raw(std::span(data.data() + last->first, last->second), size);
        if (!metadata || metadata->size() < 12)
            return std::nullopt;
        return metadata;
    }

    namespace
    {
        std::optional<FilmTimes> TimesOf(const std::vector<std::uint8_t>& metadata)
        {
            std::int32_t start = 0, end = 0;
            std::memcpy(&start, metadata.data() + 4, 4);
            std::memcpy(&end, metadata.data() + 8, 4);
            if (start < 0 || end <= start)
                return std::nullopt;
            return FilmTimes{start, end};
        }
    }  // namespace

    std::optional<FilmTimes> ReadFilmTimes(const std::filesystem::path& path)
    {
        const auto metadata = ReadFilmSummary(path);
        return metadata ? TimesOf(*metadata) : std::nullopt;
    }

    namespace
    {
        // reads the film's file when the film changed (the caller holds timesMutex)
        void RefreshFilm(const std::filesystem::path& path)
        {
            if (path == timesPath)
                return;
            timesPath = path;
            times = std::nullopt;
            summary.reset();
            if (path.empty())
                return;

            if (const auto metadata = ReadFilmSummary(path))
            {
                times = TimesOf(*metadata);
                if (auto read = FilmSummaryLogic::Read(*metadata))
                {
                    summary = std::make_shared<const FilmSummaryLogic::Summary>(std::move(*read));
                    std::size_t kills = 0;
                    for (const auto& bookmark : summary->bookmarks)
                        kills += bookmark.type == FilmSummaryLogic::BOOKMARK_KILL;
                    LOG_INFO("T6: film {} has {} players and {} bookmarks, {} of them kills", path.filename().string(),
                             summary->players.size(), summary->bookmarks.size(), kills);
                }
                else
                {
                    LOG_WARN("T6: couldn't read the players and bookmarks of {}, so its timeline shows no kills",
                             path.filename().string());
                }
            }

            if (times)
                LOG_INFO("T6: film {} runs from {} to {} ms", path.filename().string(), times->start, times->end);
            else
                LOG_WARN("T6: couldn't read the start and end of {}", path.string());
        }
    }  // namespace

    std::optional<FilmTimes> GetFilmTimes()
    {
        const auto path = GetFilmPath();
        std::lock_guard lock(timesMutex);
        RefreshFilm(path);
        return times;
    }

    std::shared_ptr<const FilmSummaryLogic::Summary> GetFilmSummary()
    {
        const auto path = GetFilmPath();
        std::lock_guard lock(timesMutex);
        RefreshFilm(path);
        return summary;
    }

    namespace
    {
        // Dragging the timeline asks for one seek after another: a second one within SCRUB_GAP_MS of the last makes
        // it a drag until SCRUB_GAP_MS after the last, during which the film is shown as it goes (IsScrubbing)
        constexpr std::uint64_t SCRUB_GAP_MS = 400;
        // while dragged, how far before the film's time a seek is before it goes back
        constexpr std::int32_t SCRUB_BACK_MS = 60;
        std::atomic<std::uint64_t> lastSeekAskedAt = 0;
        std::atomic<std::int32_t> lastSeekAsked = -1;
        std::atomic<std::uint64_t> scrubUntil = 0;
    }  // namespace

    void SeekTo(std::int32_t filmTime)
    {
        if (filmTime != pendingSeek.load())
            LOG_DEBUG("T6: seek asked for {} (film at {})", filmTime, GetFilmTime());
        const auto now = GetTickCount64();
        if (filmTime != lastSeekAsked.exchange(filmTime))
        {
            if (now - lastSeekAskedAt.load() < SCRUB_GAP_MS)
                scrubUntil = now + SCRUB_GAP_MS;
            lastSeekAskedAt = now;
        }
        pendingSeek = std::max(filmTime, 0);
    }

    bool IsScrubbing()
    {
        return IsSeeking() && GetTickCount64() < scrubUntil.load();
    }

    namespace
    {
        constexpr std::uintptr_t THEATER_HUD_HIDDEN = 0x63569;
        constexpr std::uintptr_t THEATER_CONTROLS_HIDDEN = 0x6356A;

        std::atomic<bool> hudShown = false;
        // the theater's own flags from before the editor took them, with the structure they're in
        struct SavedHud
        {
            std::uintptr_t theater;
            std::uint8_t hud;
            std::uint8_t controls;
        };
        std::optional<SavedHud> savedHud;

        void UpdateHud(bool playing)
        {
            const auto theater = playing ? ReadGlobal<std::uintptr_t>(GetGameAddresses().theater()) : 0;
            if (savedHud && savedHud->theater != theater)
                savedHud.reset();
            if (!theater)
                return;

            auto& hud = *reinterpret_cast<volatile std::uint8_t*>(theater + THEATER_HUD_HIDDEN);
            auto& controls = *reinterpret_cast<volatile std::uint8_t*>(theater + THEATER_CONTROLS_HIDDEN);
            const bool editorHasIt =
                !UI::UIManager::Get().IsOverlayHidden() || Components::CaptureManager::Get().IsCapturing();
            if (editorHasIt)
            {
                if (!savedHud)
                    savedHud = SavedHud{theater, hud, controls};
                hud = hudShown ? 0 : 1;
                controls = 1;
            }
            else if (savedHud)
            {
                hud = savedHud->hud;
                controls = savedHud->controls;
                savedHud.reset();
            }
        }
    }  // namespace

    void SetHudShown(bool shown)
    {
        hudShown = shown;
    }

    bool IsSeeking()
    {
        return pendingSeek.load() >= 0 || seekState != SeekState::Idle;
    }

    std::optional<std::int32_t> GetSeekTarget()
    {
        const auto pending = pendingSeek.load();
        if (pending >= 0)
            return pending;
        const auto active = activeTarget.load();
        return active >= 0 ? std::optional<std::int32_t>(active) : std::nullopt;
    }

    namespace
    {
        // the time of the earliest snapshot demo_back goes to (the second; entries 0 to the count are filled),
        // none before the theater has recorded it
        // The snapshots' times, as the theater has them: a ring of 250 (0x92C680 writes the next at +0x63490, the
        // count modulo 250, and marks the ones whose part of the film's stream was written over with the time -1),
        // so the valid ones can be anywhere in it, in time order or not
        constexpr std::size_t SNAPSHOT_RING = 250;
        std::vector<std::int32_t> GetSnapshotTimes()
        {
            std::vector<std::int32_t> times;
            const auto theater = ReadGlobal<std::uintptr_t>(GetGameAddresses().theater());
            if (!theater)
                return times;
            for (std::size_t i = 0; i < SNAPSHOT_RING; ++i)
            {
                const auto time = ReadGlobal<std::int32_t>(theater + SNAPSHOTS + i * SNAPSHOT_SIZE + SNAPSHOT_TIME);
                if (time > 0)
                    times.push_back(time);
            }
            std::sort(times.begin(), times.end());
            return times;
        }

        Structures::dvar_t* FindBool(const char* name)
        {
            const auto dvar = Functions::FindDvar(name);
            return dvar && dvar->type == Structures::DVAR_TYPE_BOOL ? dvar : nullptr;
        }

        Structures::dvar_t* FindFloat(const char* name)
        {
            const auto dvar = Functions::FindDvar(name);
            return dvar && dvar->type == Structures::DVAR_TYPE_FLOAT ? dvar : nullptr;
        }

        void SetPause(bool paused)
        {
            if (const auto demo_pause = FindBool("demo_pause"); demo_pause && demo_pause->current.enabled != paused)
            {
                demo_pause->current.enabled = paused;
                demo_pause->modified = true;
            }
        }

        void SetTimescale(float value)
        {
            if (const auto timescale = FindFloat("timescale"); timescale && timescale->current.value != value)
            {
                timescale->current.value = value;
                timescale->modified = true;
            }
        }

        void FinishSeek(const char* why)
        {
            SetTimescale(savedTimescale);
            SetPause(savedPause);
            lastGamePause = savedPause;
            LOG_DEBUG("T6: seek to {} ended at {} ({})", seekTarget, GetFilmTime(), why);
            jumpingForward = false;
            jumpsToFirst = false;
            seekState = SeekState::Idle;
            activeTarget = -1;
        }

        // Runs the seek once a frame; true while one is under way (and the pause isn't to be synced)
        bool UpdateSeek()
        {
            const auto now = GetTickCount64();
            const auto time = GetFilmTime();
            const auto previousTime = seekPrevTime;
            seekPrevTime = time;
            // (how long the frames take, for the speed of a seek forward)
            if (seekFrameAt != 0)
                seekSlowFrameMs = SeekPlan::SlowFrame(seekSlowFrameMs, static_cast<float>(now - seekFrameAt));
            seekFrameAt = now;
            if (seekState != SeekState::Idle)
            {
                seekLowest = std::min(seekLowest, time);
                if (seekState == SeekState::Jumping && !jumpingForward && time < previousTime - 10)
                    jumpWent = true;
            }

            const auto requested = pendingSeek.load();
            if (requested >= 0)
            {
                // a seek that goes back can only be sent every so often (dragging asks every frame); one that goes
                // forward just moves the target
                // (any time before the film's for a seek on its own: a node's or a key's exact millisecond is asked
                // for; while the timeline is dragged, only a time well before it, or each frame's few milliseconds
                // past the drag would send the film back, to its start when that's before its first snapshot)
                const bool dragged = now < scrubUntil.load();
                const bool back = requested < time - (dragged ? SCRUB_BACK_MS : 0);
                if (!back || now - lastJumpSent >= SEEK_INTERVAL_MS)
                {
                    pendingSeek = -1;
                    if (seekState == SeekState::Idle)
                    {
                        const auto timescale = FindFloat("timescale");
                        savedTimescale = timescale ? timescale->current.value : 1.0f;
                        savedPause = Components::Playback::IsPaused();
                    }

                    std::int32_t target = requested;
                    if (const auto times = GetFilmTimes())
                        target = std::clamp(target, times->start, times->end - 100);
                    seekTarget = target;
                    activeTarget = target;
                    backwardJump = std::max(target - BACKWARD_PREROLL_MS, 0);

                    if (back)
                    {
                        // before the second snapshot, the film's start; forwarding goes on from there
                        // (the snapshots unreadable for the moment: a time far into the film is gone to by demo_back, not
                        // by a restart of the film)
                        const auto snapshots = GetSnapshotTimes();
                        jumpedToStart = SeekPlan::NeedsRestart(snapshots, backwardJump, target, firstSnapshotJumps);
                        jumpsToFirst = !jumpedToStart && firstSnapshotJumps &&
                                       SeekPlan::RestoresFirstOnly(snapshots, backwardJump);
                        {
                            std::string list;
                            for (std::size_t i = 0; i < snapshots.size() && i < 24; ++i)
                                list += std::format(" {}", snapshots[i]);
                            const auto theater = ReadGlobal<std::uintptr_t>(GetGameAddresses().theater());
                            LOG_DEBUG("T6: seeking back from {} to {} (pre-roll {}), by {}; {} snapshots (next {}):{}",
                                      time, target, backwardJump,
                                      jumpedToStart   ? "demo_jumptostart"
                                      : jumpsToFirst ? "demo_back to the first snapshot"
                                                     : "demo_back",
                                      snapshots.size(),
                                      theater ? ReadGlobal<std::int32_t>(theater + SNAPSHOT_COUNT) : -1, list);
                        }
                        if (jumpedToStart)
                            Functions::Cbuf_AddText("demo_jumptostart");
                        else
                            Functions::Cbuf_AddText(std::format("demo_back {}", backwardJump));
                        lastJumpSent = now;
                        retriedJump = false;
                        lowerRetries = 0;
                        seekFromTime = time;
                        seekLowest = time;
                        jumpWent = false;
                        jumpingForward = false;
                        seekState = SeekState::Jumping;
                        seekStepStarted = now;
                        seekLastTime = time;
                        // (the first frames after a jump are long ones: the film's models and effects are made again)
                        seekSlowFrameMs = std::max(seekSlowFrameMs, SeekPlan::JUMP_FRAME_MS);
                    }
                    else if (seekState != SeekState::Jumping)
                    {
                        jumpedToStart = false;
                        // the last snapshot at or before the target, when it's well ahead: demo_back goes to it
                        std::optional<std::int32_t> ahead;
                        if (forwardJumpsWork)
                        {
                            for (const auto snapshot : GetSnapshotTimes())
                                if (snapshot <= target && snapshot > time + FORWARD_JUMP_MIN_MS)
                                    ahead = snapshot;
                        }
                        if (ahead)
                        {
                            LOG_DEBUG("T6: jumping forward to the snapshot at {} for {}", *ahead, target);
                            Functions::Cbuf_AddText(std::format("demo_back {}", target));
                            lastJumpSent = now;
                            retriedJump = true;
                            jumpingForward = true;
                            seekState = SeekState::Jumping;
                        }
                        else
                        {
                            seekState = SeekState::Forwarding;
                        }
                        seekStepStarted = now;
                        seekLastTime = time;
                    }
                }
            }

            switch (seekState)
            {
                case SeekState::Idle:
                    return false;

                case SeekState::Jumping:
                    // a jump forward that went, or didn't (then the film plays on to the target, and no more of them)
                    if (jumpingForward)
                    {
                        const bool went = time > seekLastTime + FORWARD_JUMP_MIN_MS / 2;
                        if (went || now - seekStepStarted >= FORWARD_JUMP_TIMEOUT_MS)
                        {
                            if (!went)
                            {
                                forwardJumpsWork = false;
                                LOG_WARN("T6: demo_back didn't jump forward (at {}); seeks forward play on instead",
                                         time);
                            }
                            jumpingForward = false;
                            seekState = SeekState::Forwarding;
                            seekStepStarted = now;
                            seekLastTime = time;
                        }
                        SetPause(false);
                        seekScale = 1.0f;
                        SetTimescale(1.0f);
                        return true;
                    }
                    // the theater went back (to the snapshot), or it didn't and the film is on from here
                    if (jumpWent || time < seekLastTime - SEEK_TOLERANCE_MS || now - seekStepStarted >= JUMP_TIMEOUT_MS)
                    {
                        if (time < seekLastTime - SEEK_TOLERANCE_MS)
                            jumpWent = true;
                        if (!jumpWent && jumpsToFirst)
                        {
                            // demo_back to the first snapshot didn't go back, so it can't be relied on: the film
                            // restarts for this jump, and for the ones after it
                            firstSnapshotJumps = false;
                            jumpsToFirst = false;
                            jumpedToStart = true;
                            retriedJump = true;
                            LOG_WARN("T6: demo_back to {} didn't restore the film's first snapshot; a jump back to it "
                                     "is the film's restart from now on",
                                     seekTarget);
                            Functions::Cbuf_AddText("demo_jumptostart");
                            lastJumpSent = now;
                            seekStepStarted = now;
                            seekLastTime = time;
                            seekSlowFrameMs = std::max(seekSlowFrameMs, SeekPlan::JUMP_FRAME_MS);
                        }
                        else
                        {
                            seekState = SeekState::Forwarding;
                            seekStepStarted = now;
                            seekLastTime = time;
                        }
                    }
                    SetPause(false);
                    seekScale = 1.0f;
                    SetTimescale(1.0f);
                    return true;

                case SeekState::Forwarding:
                {
                    const auto remaining = seekTarget - time;
                    // the start is where the film begins playing (~0.6 s), which can be after a target near 0
                    if (jumpedToStart && remaining < 0 && time < 2000)
                    {
                        FinishSeek("the film's start");
                        return false;
                    }
                    // demo_back that went back (the film was earlier at some point since it was sent) but landed past the
                    // time: a landing near enough is the seek's end, and one further is a jump sent again that much
                    // earlier, not the film restarted from its first frame
                    if (remaining < -SEEK_TOLERANCE_MS * 10 && !jumpedToStart && !jumpingForward && jumpWent)
                    {
                        const auto overshoot = -remaining;
                        if (overshoot <= LANDING_SLACK_MS)
                        {
                            FinishSeek("a little past, by the game's own playing on");
                            return false;
                        }
                        if (lowerRetries < MAX_LOWER_RETRIES)
                        {
                            ++lowerRetries;
                            const auto earlier = std::max(seekTarget - overshoot - 250 * lowerRetries, 0);
                            LOG_DEBUG("T6: demo_back to {} landed at {}, {} ms past; again, for {}", seekTarget, time,
                                      overshoot, earlier);
                            Functions::Cbuf_AddText(std::format("demo_back {}", earlier));
                            lastJumpSent = now;
                            seekFromTime = time;
                            seekLowest = time;
                            jumpWent = false;
                            jumpsToFirst = firstSnapshotJumps && SeekPlan::RestoresFirstOnly(GetSnapshotTimes(), earlier);
                            seekSlowFrameMs = std::max(seekSlowFrameMs, SeekPlan::JUMP_FRAME_MS);
                            seekState = SeekState::Jumping;
                            seekStepStarted = now;
                            seekLastTime = time;
                            return true;
                        }
                        // (sent again earlier each time and it still lands past: the film is as near as the game gets
                        // it, which is better than a restart of the film)
                        LOG_WARN("T6: demo_back to {} landed {} ms past after {} tries; taken as it is", seekTarget,
                                 overshoot, lowerRetries);
                        FinishSeek("past the time after the jumps were sent again");
                        return false;
                    }
                    if (remaining < -SEEK_TOLERANCE_MS * 10 && !retriedJump)
                    {
                        // once more, by the other command: demo_back for a demo_jumptostart that didn't go back; and
                        // the other way round, a demo_back that didn't go back is answered with a restart of the film
                        // only for a time near its start (else demo_back is sent again: a restart is the Preparing
                        // screen and all the film played on again)
                        retriedJump = true;
                        const bool toStart = !jumpedToStart && !jumpWent && seekTarget < RESTART_MAX_MS;
                        LOG_WARN("T6: the theater didn't go back to {} (at {}); trying {}", seekTarget, time,
                                 toStart ? "demo_jumptostart" : "demo_back");
                        jumpedToStart = toStart;
                        jumpsToFirst = false;
                        Functions::Cbuf_AddText(toStart ? std::string("demo_jumptostart")
                                                        : std::format("demo_back {}", backwardJump));
                        lastJumpSent = now;
                        seekSlowFrameMs = std::max(seekSlowFrameMs, SeekPlan::JUMP_FRAME_MS);
                        seekState = SeekState::Jumping;
                        seekStepStarted = now;
                        seekLastTime = time;
                        return true;
                    }
                    if (remaining < -SEEK_TOLERANCE_MS * 10)
                    {
                        LOG_WARN("T6: couldn't go back to {}: the film is still at {}", seekTarget, time);
                        FinishSeek("the theater didn't go back");
                        return false;
                    }
                    if (remaining <= 0)
                    {
                        FinishSeek(remaining == 0 ? "there" : "just past");
                        return false;
                    }
                    if (time != seekLastTime)
                    {
                        if (time > seekLastTime && seekScale > 0.0f)
                            msPerFrame = std::clamp(static_cast<float>(time - seekLastTime) / seekScale, 1.0f,
                                                    SeekPlan::MAX_FRAME_MS);
                        seekLastTime = time;
                        seekStepStarted = now;
                    }
                    else if (now - seekStepStarted >= STALL_TIMEOUT_MS)
                    {
                        FinishSeek("the film stopped moving");
                        return false;
                    }

                    // fast while far, then down to normal speed for the last of the film, and the last frame slowed to
                    // land on the target; a long frame at a high speed passes much of the film at once, so the speed is
                    // held by how long the frames have taken (the theater records a snapshot only as a frame ends 10 s
                    // or more of film past the last, and a step that skipped them all leaves nothing to jump back to)
                    SetPause(false);
                    seekScale = SeekPlan::ForwardScale(remaining, msPerFrame, seekSlowFrameMs);
                    SetTimescale(seekScale);
                    return true;
                }
            }
            return false;
        }
        // whether fixedtime is the capture's now, to put it back to 0 once
        bool recordingTime = false;

        // Records' time: see OnFrame in Theater.hpp. Returns whether the capture has the film's time and pause now.
        bool UpdateRecording(bool playing, bool seeking)
        {
            auto& capture = Components::CaptureManager::Get();
            const bool recording = playing && !seeking && capture.IsCapturing();
            const auto fixedtime = Functions::FindDvar("fixedtime");
            if (!fixedtime || fixedtime->type != Structures::DVAR_TYPE_INT)
            {
                if (recording && !recordingTime)
                    LOG_ERROR("T6: no fixedtime dvar, so the recording plays at the game's own speed");
                recordingTime = recording;
                return recording;
            }

            if (recording)
            {
                const auto framerate = std::max(capture.GetCaptureSettings().framerate, 1);
                const auto frameTime = std::clamp(1000 / framerate, 1, 1000);
                if (!recordingTime)
                    LOG_INFO("T6: recording, {} ms of the film a frame", frameTime);
                // (a multi-pass capture draws each recorded frame's passes, with their settle frames, at one moment
                // of the film: 1 ms each, fixedtime's least (0 is the game's own time), and the frame that moves the
                // film on that much less, so a recorded frame is still a frame's time)
                const auto setFrames = capture.GetPassSetFrames();
                if (setFrames > 1)
                    fixedtime->current.integer =
                        capture.PassTimeAdvances() ? std::max(frameTime - (setFrames - 1), 1) : 1;
                else
                    fixedtime->current.integer = frameTime;
                SetPause(false);
                lastGamePause = false;
            }
            else if (recordingTime)
            {
                fixedtime->current.integer = 0;
                LOG_INFO("T6: the film's time is the game's again");
            }
            recordingTime = recording;
            return recording;
        }
    }  // namespace

    void OnFrame()
    {
        // (lists the game would have frozen on, or freed wrongly, see T6irisFreeNodeLists)
        {
            static long logged = 0, loggedEmpty = 0;
            if (const auto broken = t6irisFreeNodeListsBroken; broken != logged)
            {
                LOG_WARN("T6: the game's freeing of a mark's lists stopped at a list that came back on itself or left "
                         "its pool ({} so far): the game would have frozen there",
                         broken);
                logged = broken;
            }
            if (const auto empty = t6irisFreeNodeListsEmpty; empty != loggedEmpty)
            {
                LOG_DEBUG("T6: {} empty lists of marks kept from the game's freeing so far (it freed a bad element for "
                          "each)",
                          empty);
                loggedEmpty = empty;
            }
        }
        // (the frames go on: see WatchForFreezes)
        lastFrameAt = GetTickCount64();
        if (!mainThreadId.load())
            mainThreadId = GetCurrentThreadId();
        WatchForFreezes();
        // (a diagnostic: the game's error each time it shows one, as Com_Error puts it in these dvars for its popup,
        // so a film the game drops, or anything else, says why in the log)
        {
            static std::array<std::string, 4> lastErrors;
            static std::uint64_t lastErrorCheck = 0;
            if (const auto now = GetTickCount64(); now - lastErrorCheck >= 250)
            {
                lastErrorCheck = now;
                constexpr std::array<const char*, 4> NAMES = {"ui_errorTitle", "ui_errorMessage", "ui_errorMessageDebug",
                                                              "com_errorMessage"};
                bool changed = false;
                std::array<std::string, 4> values;
                for (std::size_t i = 0; i < NAMES.size(); ++i)
                {
                    const auto dvar = Functions::FindDvar(NAMES[i]);
                    values[i] = dvar && dvar->type == Structures::DVAR_TYPE_STRING && dvar->current.string
                                    ? dvar->current.string
                                    : "";
                    changed |= values[i] != lastErrors[i];
                }
                if (changed)
                {
                    lastErrors = values;
                    if (std::ranges::any_of(values, [](const auto& value) { return !value.empty(); }))
                        LOG_WARN("T6: the game's error: title '{}', message '{}', debug '{}', com_errorMessage '{}'",
                                 values[0], values[1], values[2], values[3]);
                }
            }
        }
        // (a diagnostic: the lobby's film each time ui_demoname changes, as the Theater's Select Film sets it)
        {
            static std::string lastDemoName;
            static std::uint64_t lastCheck = 0;
            if (const auto now = GetTickCount64(); now - lastCheck >= 500)
            {
                lastCheck = now;
                const auto dvar = Functions::FindDvar("ui_demoname");
                const std::string value = dvar && dvar->current.string ? dvar->current.string : "";
                if (value != lastDemoName)
                {
                    lastDemoName = value;
                    LOG_DEBUG("T6: ui_demoname is '{}'", value);
                    LogLobbyFilm();
                }
            }
        }

        UpdatePendingFilm();

        const bool playing = IsFilmPlaying();
        // the lobby the editor opened doesn't count down to a match (see PartyAutoStart_Hook)
        {
            const bool hold = editorFilm || pendingFilm.has_value();
            if (hold != (t6irisHoldAutoStart != 0))
            {
                t6irisHoldAutoStart = hold ? 1 : 0;
                LOG_INFO("T6: the party's auto start {}", hold ? "held for the editor's lobby" : "let go");
            }
        }

        // (the lobby's menus can set the party's minimum again; once a second while the Demo tab's film plays)
        if (editorFilm)
        {
            static std::uint64_t lastKept = 0;
            if (GetTickCount64() - lastKept >= 1000)
            {
                lastKept = GetTickCount64();
                KeepPartyFromSearching();
                AllowSnapshots();
            }
            // (until the lobby is left: its party could start a match after the film too)
            static std::uint64_t goneSince = 0;
            if (!playing && !pendingFilm && !IsTheaterLobbyUp())
            {
                if (!goneSince)
                    goneSince = GetTickCount64();
                else if (GetTickCount64() - goneSince > 5000)
                {
                    editorFilm = false;
                    std::lock_guard lock(fileMutex);
                    selectedFilm.reset();
                    goneSince = 0;
                }
            }
            else
            {
                goneSince = 0;
            }
        }
        if (playing != wasPlaying)
        {
            wasPlaying = playing;
            if (playing)
            {
                forwardJumpsWork = true;
                {
                    std::lock_guard lock(fileMutex);
                    filmFileSearched = false;
                    filmFileMissLogged = false;
                    filmFile.clear();
                }
                startPending = true;
                startPendingSince = GetTickCount64();
            }
            else
            {
                startPending = false;
                std::lock_guard lock(fileMutex);
                selectedFilm.reset();
                LOG_INFO("T6: film stopped");
            }
        }

        // Core is told of the film once its file is known (the keyframes are kept by its name, and the timeline's view
        // and the capture range come from its length), or after FILM_START_WAIT_MS without it
        if (playing && startPending)
        {
            const bool found = !GetFilmPath().empty();
            if (!found && GetTickCount64() - startPendingSince < FILM_START_WAIT_MS)
                return;
            startPending = false;
            {
                LOG_INFO("T6: film '{}' started (file: {}; the session's modes {:#x})", GetFilmTitle(),
                         GetFilmPath().string(), ReadGlobal<std::uint32_t>(GetGameAddresses().sessionModes()));
                // (a crash in the film's first minute is logged too, however it was started)
                WatchForCrash();
                // the theater has loaded it by now, so both at once
                Events::Invoke(EventType::PreDemoLoad);
                Events::Invoke(EventType::PostDemoLoad);
                Lights::OnFilmStarted();
                Props::OnFilmStarted();
                // The timeline sets its view (what a click's x is a tick of) and the capture range their default from
                // the demo's length, on this event; T5's demo parser raises it. Without it the view stays 0 to 0 and
                // every click on the timeline is tick 0. The length is read from the file first.
                boundsTold = GetFilmTimes().has_value();
                if (boundsTold)
                    Events::Invoke(EventType::OnDemoBoundsDetermined);
                else
                    LOG_WARN("T6: the film's length isn't known yet, so the timeline has no view to click in");
                const auto demo_pause = Functions::FindDvar("demo_pause");
                lastGamePause = demo_pause && demo_pause->current.enabled;
                if (Components::Playback::IsPaused() != lastGamePause)
                    Components::Playback::TogglePaused();
            }
        }
        Props::Update();
        UpdateHud(playing);

        // (the file found after the wait: the length is told then)
        if (playing && !boundsTold && GetFilmTimes())
        {
            boundsTold = true;
            LOG_INFO("T6: the film's length is known now");
            Events::Invoke(EventType::OnDemoBoundsDetermined);
        }
        if (!playing)
        {
            UpdateRecording(false, false);
            pendingSeek = -1;
            // (the frames' own pace is measured again from the film that plays next)
            seekFrameAt = 0;
            seekSlowFrameMs = 40.0f;
            if (seekState != SeekState::Idle)
                FinishSeek("the film stopped");
            return;
        }

        if (UpdateSeek())
        {
            UpdateRecording(true, true);
            return;
        }
        // (the pause is the capture's while it records)
        if (UpdateRecording(true, IsSeeking()))
            return;

        const auto demo_pause = Functions::FindDvar("demo_pause");
        if (!demo_pause || demo_pause->type != Structures::DVAR_TYPE_BOOL)
            return;

        const bool gamePause = demo_pause->current.enabled;
        bool editorPause = Components::Playback::IsPaused();
        // (stopped a moment before its end, as it plays on: see END_MARGIN)
        if (const auto times = GetFilmTimes();
            times && times->end - times->start > END_MARGIN * 2 && !editorPause && !gamePause &&
            GetFilmTime() >= times->end - END_MARGIN)
        {
            LOG_DEBUG("T6: the film is stopped {} ms before its end", times->end - GetFilmTime());
            Components::Playback::TogglePaused();
            editorPause = true;
        }
        if (gamePause != lastGamePause)
        {
            // the theater changed it (its own pause, or the film's end): the editor follows
            lastGamePause = gamePause;
            if (editorPause != gamePause)
                Components::Playback::TogglePaused();
        }
        else if (editorPause != gamePause)
        {
            // the editor changed it: the theater follows
            demo_pause->current.enabled = editorPause;
            demo_pause->modified = true;
            lastGamePause = editorPause;
        }
    }
}  // namespace IWXMVM::T6::Theater
