#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <exception>
#include <format>
#include <string>
#include <vector>

#pragma comment(lib, "psapi.lib")

// What a crash, or a shortage of memory, looks like from inside the game, for its log: the address space left (a 32 bit
// game runs out of it long before the machine's memory), where an address is (a module and the offset in it), what the
// last exception raised on a thread was (its code and place, and for a C++ one its type and message), and how a C++
// exception is read. Nothing here handles an exception: it is all for saying what happened, and the reading of one
// guards itself.
namespace IWXMVM::Faults
{
    // ---- memory ----
    struct MemoryStats
    {
        std::uint64_t freeAddressSpace = 0;  // the address space that isn't in use
        std::uint64_t largestFreeBlock = 0;  // the largest piece of it in one block: what a big image or array needs
        std::uint64_t privateBytes = 0;      // what the game has committed of its own
        std::uint64_t workingSet = 0;        // of the game's memory, what is in RAM now
        std::uint64_t commitLeft = 0;        // what the system can still commit (RAM and the page file, all programs)
        // what the rest of the address space is (free and these make 4 GB): a game that has little left of it, with a
        // few hundred MB of its own, has the rest in one of these
        std::uint64_t committedBytes = 0;  // private memory in use (heaps, buffers)
        std::uint64_t reservedBytes = 0;   // set aside and not yet in use: nothing else can have it either
        std::uint64_t mappedBytes = 0;     // files and shared memory mapped in (the graphics driver's, for one)
        std::uint64_t imageBytes = 0;      // programs and libraries
    };

    // (the address space is walked: a few milliseconds, not for every frame)
    inline MemoryStats ReadMemory()
    {
        MemoryStats stats;
        SYSTEM_INFO system{};
        GetSystemInfo(&system);
        const auto end = reinterpret_cast<std::uintptr_t>(system.lpMaximumApplicationAddress);
        MEMORY_BASIC_INFORMATION region{};
        for (auto address = reinterpret_cast<std::uintptr_t>(system.lpMinimumApplicationAddress); address < end;)
        {
            if (VirtualQuery(reinterpret_cast<const void*>(address), &region, sizeof(region)) != sizeof(region))
                break;
            if (region.State == MEM_FREE)
            {
                stats.freeAddressSpace += region.RegionSize;
                stats.largestFreeBlock = std::max<std::uint64_t>(stats.largestFreeBlock, region.RegionSize);
            }
            else if (region.State == MEM_RESERVE)
                stats.reservedBytes += region.RegionSize;
            else if (region.Type == MEM_IMAGE)
                stats.imageBytes += region.RegionSize;
            else if (region.Type == MEM_MAPPED)
                stats.mappedBytes += region.RegionSize;
            else
                stats.committedBytes += region.RegionSize;
            const auto next = reinterpret_cast<std::uintptr_t>(region.BaseAddress) + region.RegionSize;
            if (next <= address)
                break;
            address = next;
        }
        PROCESS_MEMORY_COUNTERS_EX counters{};
        if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
                                 sizeof(counters)))
        {
            stats.privateBytes = counters.PrivateUsage;
            stats.workingSet = counters.WorkingSetSize;
        }
        MEMORYSTATUSEX status{};
        status.dwLength = sizeof(status);
        if (GlobalMemoryStatusEx(&status))
            stats.commitLeft = status.ullAvailPageFile;
        return stats;
    }

    inline std::string DescribeMemory(const MemoryStats& stats)
    {
        return std::format(
            "address space free {} MB (largest block {} MB), the game's memory {} MB (in RAM {} MB), the system can "
            "commit {} MB more",
            stats.freeAddressSpace >> 20, stats.largestFreeBlock >> 20, stats.privateBytes >> 20,
            stats.workingSet >> 20, stats.commitLeft >> 20);
    }

    inline std::string DescribeMemory()
    {
        return DescribeMemory(ReadMemory());
    }

    // What the address space is made of (see MemoryStats)
    inline std::string DescribeUse(const MemoryStats& stats)
    {
        return std::format("the address space is {} MB committed, {} MB reserved, {} MB mapped files, {} MB programs "
                           "and libraries, {} MB free",
                           stats.committedBytes >> 20, stats.reservedBytes >> 20, stats.mappedBytes >> 20,
                           stats.imageBytes >> 20, stats.freeAddressSpace >> 20);
    }

    // The largest pieces of the address space in use, and whose they are: "112 MB mapped at 0x2a000000 T6iris-x.bin,
    // 96 MB reserved at 0x1c000000". (Allocates: not for a crash's last words.)
    inline std::string DescribeBiggestRegions(std::size_t count)
    {
        struct Piece
        {
            std::uint64_t size;
            std::uintptr_t base;
            DWORD state;
            DWORD type;
        };
        constexpr std::uint64_t SMALLEST = 4ull << 20;
        std::vector<Piece> pieces;
        SYSTEM_INFO system{};
        GetSystemInfo(&system);
        const auto end = reinterpret_cast<std::uintptr_t>(system.lpMaximumApplicationAddress);
        MEMORY_BASIC_INFORMATION region{};
        for (auto address = reinterpret_cast<std::uintptr_t>(system.lpMinimumApplicationAddress); address < end;)
        {
            if (VirtualQuery(reinterpret_cast<const void*>(address), &region, sizeof(region)) != sizeof(region))
                break;
            if (region.State != MEM_FREE && region.RegionSize >= SMALLEST)
                pieces.push_back({region.RegionSize, reinterpret_cast<std::uintptr_t>(region.BaseAddress),
                                  region.State, region.Type});
            const auto next = reinterpret_cast<std::uintptr_t>(region.BaseAddress) + region.RegionSize;
            if (next <= address)
                break;
            address = next;
        }
        std::sort(pieces.begin(), pieces.end(), [](const Piece& a, const Piece& b) { return a.size > b.size; });
        std::string text;
        for (std::size_t i = 0; i < pieces.size() && i < count; ++i)
        {
            const auto& piece = pieces[i];
            const char* kind = piece.state == MEM_RESERVE  ? "reserved"
                               : piece.type == MEM_IMAGE   ? "library"
                               : piece.type == MEM_MAPPED  ? "mapped"
                                                           : "committed";
            std::string owner;
            if (piece.state != MEM_RESERVE && (piece.type == MEM_IMAGE || piece.type == MEM_MAPPED))
            {
                wchar_t wide[MAX_PATH]{};
                char narrow[MAX_PATH * 3]{};
                if (GetMappedFileNameW(GetCurrentProcess(), reinterpret_cast<LPVOID>(piece.base), wide, MAX_PATH) &&
                    WideCharToMultiByte(CP_UTF8, 0, wide, -1, narrow, static_cast<int>(sizeof(narrow)), nullptr,
                                        nullptr))
                {
                    const char* file = std::strrchr(narrow, '\\');
                    owner = std::string(" ") + (file ? file + 1 : narrow);
                }
            }
            text += std::format("{}{} MB {} at {:#x}{}", i ? ", " : "", piece.size >> 20, kind, piece.base, owner);
        }
        return text.empty() ? std::string("none over 4 MB") : text;
    }

#ifdef IRIS_RT
    // The reserved address space (set aside, nothing behind it) is what kept growing in a long ray-traced session while the committed memory
    // stayed flat: how many pieces of each size there are, and the largest few with their addresses, to see what it grows in.
    inline std::string DescribeReserved(std::size_t largest)
    {
        struct Piece
        {
            std::uint64_t size;
            std::uintptr_t base;
        };
        std::uint64_t counts[3]{}, bytes[3]{};
        std::vector<Piece> pieces;
        SYSTEM_INFO system{};
        GetSystemInfo(&system);
        const auto end = reinterpret_cast<std::uintptr_t>(system.lpMaximumApplicationAddress);
        MEMORY_BASIC_INFORMATION region{};
        for (auto address = reinterpret_cast<std::uintptr_t>(system.lpMinimumApplicationAddress); address < end;)
        {
            if (VirtualQuery(reinterpret_cast<const void*>(address), &region, sizeof(region)) != sizeof(region))
                break;
            if (region.State == MEM_RESERVE)
            {
                const std::uint64_t size = region.RegionSize;
                const int bucket = size < (1ull << 20) ? 0 : size < (4ull << 20) ? 1 : 2;
                ++counts[bucket];
                bytes[bucket] += size;
                if (size >= (1ull << 20))
                    pieces.push_back({size, reinterpret_cast<std::uintptr_t>(region.BaseAddress)});
            }
            const auto next = reinterpret_cast<std::uintptr_t>(region.BaseAddress) + region.RegionSize;
            if (next <= address)
                break;
            address = next;
        }
        std::sort(pieces.begin(), pieces.end(), [](const Piece& a, const Piece& b) { return a.size > b.size; });
        std::string text = std::format("{} pieces under 1 MB ({} MB), {} of 1-4 MB ({} MB), {} over 4 MB ({} MB)", counts[0],
                                       bytes[0] >> 20, counts[1], bytes[1] >> 20, counts[2], bytes[2] >> 20);
        for (std::size_t i = 0; i < pieces.size() && i < largest; ++i)
            text += std::format("{} {} MB at {:#x}", i ? "," : "; largest:", pieces[i].size >> 20, pieces[i].base);
        return text;
    }
#endif

    // ---- where an address is ----
    // "0x68f9a1b2 (T6iris.Red32n+0x1a1b2)", or the address alone outside every module
    inline std::string DescribeAddress(std::uintptr_t address)
    {
        HMODULE module = nullptr;
        char name[MAX_PATH]{};
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCSTR>(address), &module) &&
            GetModuleFileNameA(module, name, MAX_PATH))
        {
            const char* file = std::strrchr(name, '\\');
            return std::format("{:#x} ({}+{:#x})", address, file ? file + 1 : name,
                               address - reinterpret_cast<std::uintptr_t>(module));
        }
        return std::format("{:#x}", address);
    }

    // ---- C++ exceptions ----
    // The code the compiler's throw raises with (RaiseException)
    constexpr DWORD CPP_EXCEPTION = 0xE06D7363;

    // A C++ exception's type (as its decorated name, ".?AVbad_alloc@std@@") and, for one that is a std::exception, its
    // message, read from the exception record the way the runtime does (the layout of a 32 bit program's). Plain
    // buffers and no allocation, as it also runs where the heap may be locked; a read that faults leaves what it had.
    struct CppFacts
    {
        char type[96];
        char what[128];
    };

    inline void CopyText(char* to, std::size_t size, const char* from)
    {
        std::size_t i = 0;
        for (; from && from[i] && i + 1 < size; ++i)
            to[i] = from[i];
        to[i] = '\0';
    }

    inline void ReadCppFacts(const EXCEPTION_RECORD* record, CppFacts* facts)
    {
        facts->type[0] = '\0';
        facts->what[0] = '\0';
        __try
        {
            if (record->ExceptionCode != CPP_EXCEPTION || record->NumberParameters < 3)
                return;
            const auto object = reinterpret_cast<const char*>(record->ExceptionInformation[1]);
            // (ThrowInfo: attributes, unwinder, compatibility function, then the array of the types it can be caught
            // as: their count and pointers to each, whose second word points to the type's descriptor, with its name
            // after the table's and a spare pointer; the first is the type thrown)
            const auto throwInfo = reinterpret_cast<const std::uintptr_t*>(record->ExceptionInformation[2]);
            if (!object || !throwInfo)
                return;
            const auto types = reinterpret_cast<const std::uintptr_t*>(throwInfo[3]);
            const auto count = static_cast<std::int32_t>(types[0]);
            for (std::int32_t i = 0; i < count && i < 32; ++i)
            {
                const auto type = reinterpret_cast<const std::uintptr_t*>(types[1 + i]);
                const auto name = reinterpret_cast<const char*>(type[1]) + 2 * sizeof(void*);
                if (i == 0)
                    CopyText(facts->type, sizeof(facts->type), name);
                if (std::strcmp(name, ".?AVexception@std@@") == 0)
                {
                    // (where the std::exception sits in the object; one in a virtual base isn't worked out)
                    if (static_cast<std::int32_t>(type[3]) >= 0)
                        return;
                    const auto exception = reinterpret_cast<const std::exception*>(object +
                                                                                    static_cast<std::int32_t>(type[2]));
                    CopyText(facts->what, sizeof(facts->what), exception->what());
                    return;
                }
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
    }

    // ".?AVbad_alloc@std@@" as "std::bad_alloc" (a name's scopes come innermost first)
    inline std::string Demangle(const char* decorated)
    {
        std::string text = decorated ? decorated : "";
        if (text.starts_with(".?AV") || text.starts_with(".?AU"))
            text.erase(0, 4);
        if (text.ends_with("@@"))
            text.resize(text.size() - 2);
        std::string result;
        for (auto end = text.size(); end > 0;)
        {
            const auto at = text.rfind('@', end - 1);
            const auto begin = at == std::string::npos ? 0 : at + 1;
            if (!result.empty())
                result += "::";
            result += text.substr(begin, end - begin);
            end = at == std::string::npos ? 0 : at;
        }
        return result;
    }

    // "std::bad_alloc: bad allocation", or nothing for a record that isn't a C++ exception
    inline std::string DescribeCpp(const EXCEPTION_RECORD* record)
    {
        CppFacts facts;
        ReadCppFacts(record, &facts);
        if (!facts.type[0])
            return {};
        return facts.what[0] ? std::format("{}: {}", Demangle(facts.type), facts.what) : Demangle(facts.type);
    }

    // ---- the last exception raised on a thread ----
    // Kept as each is raised (before anything can catch it) so a catch (...), which is told nothing, can say what it caught
    struct Raised
    {
        DWORD code = 0;
        std::uintptr_t address = 0;
        std::uintptr_t parameters[2]{};
        std::uint64_t at = 0;
        CppFacts cpp{};
    };

    inline Raised& RaisedOnThisThread()
    {
        static thread_local Raised raised;
        return raised;
    }

    inline LONG CALLBACK Record(EXCEPTION_POINTERS* info)
    {
        const auto& record = *info->ExceptionRecord;
        // (not what went wrong: a debugger's text, a thread's name, Ctrl-C)
        if (record.ExceptionCode == 0x40010006 || record.ExceptionCode == 0x4001000A ||
            record.ExceptionCode == 0x406D1388 || record.ExceptionCode == 0x40010005)
            return EXCEPTION_CONTINUE_SEARCH;
        // (reading a C++ exception's description guards itself with a handler of its own, and a fault in it comes back
        // here: not noted over the exception being read)
        static thread_local bool recording = false;
        if (recording)
            return EXCEPTION_CONTINUE_SEARCH;
        recording = true;
        auto& raised = RaisedOnThisThread();
        raised.code = record.ExceptionCode;
        raised.address = reinterpret_cast<std::uintptr_t>(record.ExceptionAddress);
        raised.parameters[0] = record.NumberParameters > 0 ? record.ExceptionInformation[0] : 0;
        raised.parameters[1] = record.NumberParameters > 1 ? record.ExceptionInformation[1] : 0;
        raised.at = GetTickCount64();
        ReadCppFacts(&record, &raised.cpp);
        recording = false;
        return EXCEPTION_CONTINUE_SEARCH;
    }

    // (once: every exception raised from here on is noted, and goes on to the handlers after it)
    inline void InstallRecorder()
    {
        static const auto handler = AddVectoredExceptionHandler(1, Record);
        (void)handler;
    }

    inline std::string Describe(const Raised& raised)
    {
        if (raised.code == 0)
            return "no exception was noted on this thread";
        std::string text = std::format("exception {:#x} at {}", raised.code, DescribeAddress(raised.address));
        if (raised.code == EXCEPTION_ACCESS_VIOLATION)
            text += std::format(" ({} {:#x})", raised.parameters[0] ? "writing" : "reading", raised.parameters[1]);
        if (raised.cpp.type[0])
            text += std::format(", a C++ exception: {}{}{}", Demangle(raised.cpp.type), raised.cpp.what[0] ? ": " : "",
                                raised.cpp.what);
        text += std::format(" ({} ms ago)", GetTickCount64() - raised.at);
        return text;
    }

    // What a catch (...) caught, as far as it can be told
    inline std::string DescribeLast()
    {
        return Describe(RaisedOnThisThread());
    }
}  // namespace IWXMVM::Faults
