// Writes the people's animations of Call of Duty 4's, Modern Warfare 2's, Black Ops'(1) and Modern Warfare 3's zones
// (.ff) to an Iris Studio animation pack, as t6xanimpack writes BO2's campaign's (see it for the format): the five
// games' people share a skeleton (the same bones, the same rest pose), and their animations' data is laid out alike,
// so they're written as they are but for the spine, turned to BO2 multiplayer's as the campaign's is (their
// j_spinelower is j_mainroot's child too; those with torso_stabilizer, as Modern Warfare 3's and Black Ops'
// multiplayer's have, have BO2's already), and the face, whose bones BO2 turns another way: named so that no model
// has them.
//
// Built against OpenAssetTools (https://github.com/Laupetin/OpenAssetTools, GPL-3.0), whose zone loading reads the
// zones: see build.sh.
//
// Usage: iwxanimpack out.bin cod4|mw2|mw3|bo1 zone.ff|@list.txt...   (a list's lines are zones; each animation's name
//        after "cod4_", "mw2_", "mw3_" or "bo1_"; an
//        animation in more than one zone is written once; a zone of another game, or one that doesn't read, is
//        left out). A line for each zone, "<file>: <n> animations", then "<n> animations written to ...": T6iris
//        shows how far it is by them (Components::ForeignAnimations). Fails without any animation.
#include "Game/IW3/IW3.h"
#include "Game/IW4/IW4.h"
#include "Game/IW5/IW5.h"
#include "Game/T5/T5.h"
#include "Zone/Zone.h"
#include "ZoneLoading.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <set>
#include <string_view>
#include <string>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#endif


namespace
{
    std::vector<std::uint8_t> out;

    template<typename T> void Put(const T& value)
    {
        const auto bytes = reinterpret_cast<const std::uint8_t*>(&value);
        out.insert(out.end(), bytes, bytes + sizeof(T));
    }

    void PutString(const std::string& text)
    {
        Put(static_cast<std::uint16_t>(text.size()));
        out.insert(out.end(), text.begin(), text.end());
    }

    template<typename T> void PutArray(const T* data, std::size_t count)
    {
        for (std::size_t i = 0; i < count; ++i)
            Put(data ? data[i] : T{});
    }

    void PutIndices(const void* indices, std::size_t count, bool bytes)
    {
        if (bytes)
            PutArray(static_cast<const std::uint8_t*>(indices), count);
        else
            PutArray(static_cast<const std::uint16_t*>(indices), count);
    }

    // (CoD4's delta has no 3D rotation; MW2's has, as BO2's)
    template <typename TDelta> auto Quat2Of(const TDelta* delta)
    {
        if constexpr (requires { delta->quat2; })
            return delta->quat2;
        else
            return delta->quat;
    }
    template <typename TDelta> auto Quat3Of(const TDelta* delta) -> decltype(delta->quat)
    {
        if constexpr (requires { delta->quat2; })
            return delta->quat;
        else
            return nullptr;
    }

    template <typename TParts> void PutDelta(const TParts& parts)
    {
        const auto delta = parts.deltaPart;
        Put(static_cast<std::uint8_t>(delta != nullptr));
        if (!delta)
            return;
        const bool byteIndices = parts.numframes < 256;

        Put(static_cast<std::uint8_t>(delta->trans != nullptr));
        if (const auto trans = delta->trans)
        {
            Put(trans->size);
            Put(trans->smallTrans);
            if (trans->size == 0)
                PutArray(reinterpret_cast<const float*>(&trans->u.frame0), 3);
            else
            {
                PutArray(reinterpret_cast<const float*>(&trans->u.frames.mins), 3);
                PutArray(reinterpret_cast<const float*>(&trans->u.frames.size), 3);
                PutIndices(trans->u.frames.indices._1, trans->size + 1u, byteIndices);
                if (trans->smallTrans)
                    PutArray(reinterpret_cast<const std::uint8_t*>(trans->u.frames.frames._1), (trans->size + 1u) * 3u);
                else
                    PutArray(reinterpret_cast<const std::uint16_t*>(trans->u.frames.frames._2), (trans->size + 1u) * 3u);
            }
        }
        Put(static_cast<std::uint8_t>(Quat2Of(delta) != nullptr));
        if (const auto quat = Quat2Of(delta))
        {
            Put(quat->size);
            if (quat->size == 0)
                PutArray(quat->u.frame0.value, 2);
            else
            {
                PutIndices(quat->u.frames.indices._1, quat->size + 1u, byteIndices);
                PutArray(reinterpret_cast<const std::int16_t*>(quat->u.frames.frames), (quat->size + 1u) * 2u);
            }
        }
        if constexpr (requires { delta->quat2; })
        {
            Put(static_cast<std::uint8_t>(delta->quat != nullptr));
            if (const auto quat = delta->quat)
            {
                Put(quat->size);
                if (quat->size == 0)
                    PutArray(quat->u.frame0.value, 4);
                else
                {
                    PutIndices(quat->u.frames.indices._1, quat->size + 1u, byteIndices);
                    PutArray(reinterpret_cast<const std::int16_t*>(quat->u.frames.frames), (quat->size + 1u) * 4u);
                }
            }
        }
        else
            Put(static_cast<std::uint8_t>(0));
    }
    // The campaign's people (their j_spinelower a child of j_mainroot) and multiplayer's (a child of torso_stabilizer,
    // which turns back j_mainroot's rest rotation: 16179 16586 16586 16178) differ at the spine: a campaign animation's
    // j_spinelower, which multiplayer's torso_stabilizer doesn't animate, is turned into torso_stabilizer's space,
    // j_mainroot's rest rotation times its own (as poses compose: parent * local), and so is its translation.
    struct Quat
    {
        double x, y, z, w;
    };
    Quat Multiply(const Quat& a, const Quat& b)
    {
        return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
                a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
    }
    Quat Normalized(Quat q)
    {
        const auto length = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
        return length > 0 ? Quat{q.x / length, q.y / length, q.z / length, q.w / length} : Quat{0, 0, 0, 1};
    }
    // j_mainroot's rest rotation (torso_stabilizer's turned back)
    const Quat MAINROOT_REST = Normalized({-16179, -16586, -16586, 16178});

    void TurnQuat(std::int16_t* value, std::size_t components)
    {
        Quat q = components == 2 ? Quat{0, 0, value[0] / 32767.0, value[1] / 32767.0}
                                 : Quat{value[0] / 32767.0, value[1] / 32767.0, value[2] / 32767.0, value[3] / 32767.0};
        auto turned = Normalized(Multiply(MAINROOT_REST, Normalized(q)));
        const double v[4] = {turned.x, turned.y, turned.z, turned.w};
        for (int i = 0; i < 4; ++i)
            value[i] = static_cast<std::int16_t>(std::lround(std::clamp(v[i], -1.0, 1.0) * 32767.0));
    }

    std::array<double, 3> Rotate(const std::array<double, 3>& v)
    {
        const Quat p{v[0], v[1], v[2], 0};
        const Quat conj{-MAINROOT_REST.x, -MAINROOT_REST.y, -MAINROOT_REST.z, MAINROOT_REST.w};
        const auto r = Multiply(Multiply(MAINROOT_REST, p), conj);
        return {r.x, r.y, r.z};
    }

    // Returns whether it did; the flat data walked as the game reads it (see OpenAssetTools' FlatXAnimReader)
    template <typename TParts> bool RetargetSpine(TParts& parts, const std::vector<std::string>& bones)
    {
        const auto spine = std::find(bones.begin(), bones.end(), "j_spinelower");
        if (spine == bones.end() || std::find(bones.begin(), bones.end(), "torso_stabilizer") != bones.end())
            return false;
        const auto spineIndex = static_cast<std::size_t>(spine - bones.begin());
        const bool byteIndices = parts.numframes < 256;
        std::size_t b = 0, s = 0, in = 0, rs = 0, rb = 0;
        const auto skipIndices = [&](std::size_t stored) {
            const auto count = stored + 1;
            if (byteIndices)
                b += count;
            else if (stored >= 64)
                s += (count - 2) / 256 + 2;
            else
                s += count;
        };
        std::size_t bone = parts.boneCount[0];
        bool turned = false;
        for (const int type : {1, 2})
            for (unsigned i = 0; i < parts.boneCount[type]; ++i, ++bone)
            {
                const auto stored = static_cast<std::uint16_t>(parts.dataShort[s++]);
                skipIndices(stored);
                const std::size_t components = type == 1 ? 2 : 4;
                if (bone == spineIndex && components == 4)
                {
                    for (std::size_t k = 0; k <= stored; ++k)
                        TurnQuat(parts.randomDataShort + rs + k * 4, 4);
                    turned = true;
                }
                rs += (stored + 1u) * components;
            }
        for (const int type : {3, 4})
            for (unsigned i = 0; i < parts.boneCount[type]; ++i, ++bone)
            {
                const std::size_t components = type == 3 ? 2 : 4;
                if (bone == spineIndex && components == 4)
                {
                    TurnQuat(parts.dataShort + s, 4);
                    turned = true;
                }
                s += components;
            }
        if (!turned)
            return false;
        // its translation, if it has one
        for (const int type : {5, 6})
            for (unsigned i = 0; i < parts.boneCount[type]; ++i)
            {
                const auto animBone = parts.dataByte[b++];
                const auto stored = static_cast<std::uint16_t>(parts.dataShort[s++]);
                auto* minsAndSize = reinterpret_cast<float*>(parts.dataInt + in);
                in += 6;
                skipIndices(stored);
                const std::size_t count = stored + 1u;
                if (animBone == spineIndex)
                {
                    // (each frame turned, then quantized again in the box they make)
                    std::vector<std::array<double, 3>> frames(count);
                    const double steps = type == 5 ? 255.0 : 65535.0;
                    for (std::size_t k = 0; k < count; ++k)
                        for (int c = 0; c < 3; ++c)
                        {
                            const double q = type == 5 ? parts.randomDataByte[rb + k * 3 + c]
                                                       : static_cast<std::uint16_t>(parts.randomDataShort[rs + k * 3 + c]);
                            frames[k][c] = minsAndSize[c] + minsAndSize[3 + c] * q;
                        }
                    std::array<double, 3> low{1e30, 1e30, 1e30}, high{-1e30, -1e30, -1e30};
                    for (auto& frame : frames)
                    {
                        frame = Rotate(frame);
                        for (int c = 0; c < 3; ++c)
                        {
                            low[c] = std::min(low[c], frame[c]);
                            high[c] = std::max(high[c], frame[c]);
                        }
                    }
                    for (int c = 0; c < 3; ++c)
                    {
                        minsAndSize[c] = static_cast<float>(low[c]);
                        minsAndSize[3 + c] = static_cast<float>((high[c] - low[c]) / steps);
                    }
                    for (std::size_t k = 0; k < count; ++k)
                        for (int c = 0; c < 3; ++c)
                        {
                            const double range = high[c] - low[c];
                            const auto q = range > 0 ? std::lround((frames[k][c] - low[c]) / range * steps) : 0L;
                            if (type == 5)
                                parts.randomDataByte[rb + k * 3 + c] = static_cast<std::uint8_t>(q);
                            else
                                parts.randomDataShort[rs + k * 3 + c] = static_cast<std::int16_t>(static_cast<std::uint16_t>(q));
                        }
                }
                if (type == 5)
                    rb += count * 3;
                else
                    rs += count * 3;
            }
        for (unsigned i = 0; i < parts.boneCount[7]; ++i)
        {
            const auto animBone = parts.dataByte[b++];
            auto* constant = reinterpret_cast<float*>(parts.dataInt + in);
            in += 3;
            if (animBone == spineIndex)
            {
                const auto rotated = Rotate({constant[0], constant[1], constant[2]});
                for (int c = 0; c < 3; ++c)
                    constant[c] = static_cast<float>(rotated[c]);
            }
        }
        return true;
    }
    std::set<std::string> written;
    std::uint32_t count = 0, retargeted = 0, stabilized = 0, unturned = 0;

    // a face's bone, which BO2's people turn another way than CoD4's and MW2's: an animation's is named so that no
    // model has it
    bool IsFaceBone(std::string_view bone)
    {
        for (const auto part : {"j_brow", "j_cheek", "j_eye", "j_jaw", "j_levator", "j_lip", "j_mouth", "j_chin",
                                "j_nose", "j_tongue", "j_teeth"})
            if (bone.starts_with(part))
                return true;
        return false;
    }

    template <typename TAsset> std::uint32_t PutZone(Zone& zone, const std::string& prefix)
    {
        std::uint32_t fromZone = 0;
        for (const auto* info : zone.m_pools.template PoolAssets<TAsset>())
        {
            auto& parts = const_cast<std::remove_const_t<std::remove_reference_t<decltype(*info->Asset())>>&>(
                *info->Asset());
            if (!parts.name || parts.name[0] == ',' || !parts.names)
                continue;
            const std::string_view name(parts.name);
            if (name.starts_with("viewmodel_") || name.starts_with("vm_") || name.starts_with("player_") ||
                name.find("face") != std::string_view::npos || name.find("german_shepherd") != std::string_view::npos)
                continue;
            std::vector<std::string> bones;
            for (unsigned i = 0; i < parts.boneCount[9]; ++i)
                bones.emplace_back(zone.m_script_strings.Value(parts.names[i]));
            // (a person's whole body only: not props', vehicles' or guns', nor the layers added to others)
            if (std::find(bones.begin(), bones.end(), "j_mainroot") == bones.end() ||
                std::find(bones.begin(), bones.end(), "j_spinelower") == bones.end())
                continue;
            if (!written.insert(parts.name).second)
                continue;
            if (RetargetSpine(parts, bones))
                ++retargeted;
            else if (std::find(bones.begin(), bones.end(), "torso_stabilizer") != bones.end())
                ++stabilized;
            else
            {
                // (its lower spine without a rotation of its own to turn: left out)
                ++unturned;
                continue;
            }
            PutString(prefix + parts.name);
            Put(parts.dataByteCount);
            Put(parts.dataShortCount);
            Put(parts.dataIntCount);
            Put(parts.randomDataByteCount);
            Put(parts.randomDataIntCount);
            Put(parts.numframes);
            // (MW2 keeps whether it loops and has a delta as bits of its flags: 1 and 2)
            if constexpr (requires { parts.flags; })
            {
                Put(static_cast<std::uint8_t>((parts.flags & 1) != 0));
                Put(static_cast<std::uint8_t>((parts.flags & 2) != 0));
            }
            else
            {
                Put(static_cast<std::uint8_t>(parts.bLoop));
                Put(static_cast<std::uint8_t>(parts.bDelta));
            }
            Put(static_cast<std::uint8_t>(0));   // (a 3D delta: BO2's)
            Put(static_cast<std::uint8_t>(0));   // (the left hand's grip: BO2's)
            Put(static_cast<std::uint32_t>(0));  // (streamed: BO2's)
            PutArray(parts.boneCount, 10);
            Put(static_cast<unsigned char>(0));  // (no notetracks: actors don't use them)
            Put(static_cast<std::uint8_t>(parts.assetType));
            Put(static_cast<std::uint8_t>(0));
            Put(parts.randomDataShortCount);
            Put(parts.indexCount);
            Put(parts.framerate);
            Put(parts.frequency);
            Put(0.0f);  // (primedLength, loopEntryTime: BO2's)
            Put(0.0f);
            for (const auto& bone : bones)
                PutString(IsFaceBone(bone) ? "iris_unused_" + bone : bone);
            PutArray(parts.dataByte, parts.dataByteCount);
            PutArray(parts.dataShort, parts.dataShortCount);
            PutArray(parts.dataInt, parts.dataIntCount);
            PutArray(parts.randomDataShort, parts.randomDataShortCount);
            PutArray(parts.randomDataByte, parts.randomDataByteCount);
            PutArray(parts.randomDataInt, parts.randomDataIntCount);
            PutIndices(parts.indices.data, parts.indexCount, parts.numframes < 256);
            PutDelta(parts);
            ++count;
            ++fromZone;
        }
        return fromZone;
    }
} // namespace

// (one zone's animations into the pack)
void ReadZone(const std::string& zoneFile, const GameId wanted, const std::string& prefix, std::uint32_t& unread)
{
    // (the zone's first bytes and its size, for the log: what a zone this can't read is is told from them)
    {
        std::ifstream header(zoneFile, std::ios::binary | std::ios::ate);
        const auto size = static_cast<std::uint64_t>(header ? static_cast<std::streamoff>(header.tellg()) : 0);
        unsigned char bytes[24] = {};
        header.seekg(0);
        header.read(reinterpret_cast<char*>(bytes), sizeof(bytes));
        std::string hex;
        for (const auto byte : bytes)
        {
            static const char* digits = "0123456789abcdef";
            hex += digits[byte >> 4];
            hex += digits[byte & 15];
            hex += ' ';
        }
        std::cerr << zoneFile << ": " << size << " bytes, starts " << hex << std::endl;
    }
    auto zone = ZoneLoading::LoadZone(zoneFile, std::nullopt);
    if (!zone)
    {
        // (one that doesn't read is left out: a mod's, a later patch's)
        std::cerr << zoneFile << ": " << zone.error() << "\n";
        std::cerr << zoneFile << ": 0 animations" << std::endl;
        ++unread;
        return;
    }
    std::uint32_t fromZone = 0;
    if ((*zone)->m_game_id != wanted)
        std::cerr << zoneFile << ": a zone of another game\n";
    else if (wanted == GameId::IW3)
        fromZone = PutZone<IW3::AssetXAnim>(**zone, prefix);
    else if (wanted == GameId::IW4)
        fromZone = PutZone<IW4::AssetXAnim>(**zone, prefix);
    else if (wanted == GameId::IW5)
        fromZone = PutZone<IW5::AssetXAnim>(**zone, prefix);
    else
        fromZone = PutZone<T5::AssetXAnim>(**zone, prefix);
    std::cerr << zoneFile << ": " << fromZone << " animations" << std::endl;
}

#ifdef _WIN32
namespace
{
    // (what ended it, for the log of whoever started it: a crash otherwise ends with no word)
    LONG WINAPI Crashed(EXCEPTION_POINTERS* info)
    {
        // (where, relative to the program, so it can be looked up: the program is moved about when it starts)
        const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
        const auto* record = info->ExceptionRecord;
        std::fprintf(stderr, "crashed: exception %#lx at %p (program +%#lx), %s %p\n",
                     static_cast<unsigned long>(record->ExceptionCode), record->ExceptionAddress,
                     static_cast<unsigned long>(reinterpret_cast<std::uintptr_t>(record->ExceptionAddress) - base),
                     record->NumberParameters > 1 && record->ExceptionInformation[0] ? "writing" : "reading",
                     record->NumberParameters > 1 ? reinterpret_cast<void*>(record->ExceptionInformation[1]) : nullptr);
        std::fprintf(stderr, "crash stack:");
        // (what on the stack points into the program: what called what, roughly)
        const auto* stack = reinterpret_cast<const std::uintptr_t*>(info->ContextRecord->Esp);
        int shown = 0;
        for (int word = 0; word < 4096 && shown < 40 && !IsBadReadPtr(stack + word, sizeof(*stack)); ++word)
            if (stack[word] > base + 0x1000 && stack[word] < base + 0x800000)
            {
                std::fprintf(stderr, " +%#lx", static_cast<unsigned long>(stack[word] - base));
                ++shown;
            }
        std::fprintf(stderr, "\n");
        std::fflush(stderr);
        return EXCEPTION_EXECUTE_HANDLER;
    }
}
#endif

int main(int argc, char** argv)
{
#ifdef _WIN32
    SetUnhandledExceptionFilter(Crashed);
#endif
    if (argc < 4)
    {
        std::cerr << "usage: iwxanimpack out.bin cod4|mw2|mw3|bo1 zone.ff [zone.ff...]\n";
        return 1;
    }
    const std::string game = argv[2];
    if (game != "cod4" && game != "mw2" && game != "mw3" && game != "bo1")
    {
        std::cerr << "the game is cod4, mw2, mw3 or bo1\n";
        return 1;
    }
    const std::string prefix = game + "_";
    // (the zones, those of a list file among them: a line each)
    std::vector<std::string> zoneFiles;
    for (int arg = 3; arg < argc; ++arg)
    {
        if (argv[arg][0] != '@')
        {
            zoneFiles.emplace_back(argv[arg]);
            continue;
        }
        std::ifstream list(argv[arg] + 1);
        for (std::string line; std::getline(list, line);)
        {
            while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
                line.pop_back();
            if (!line.empty())
                zoneFiles.push_back(line);
        }
    }
    const auto wanted = game == "cod4" ? GameId::IW3 : game == "mw2" ? GameId::IW4 : game == "mw3" ? GameId::IW5 : GameId::T5;
    out.insert(out.end(), {'I', 'R', 'I', 'S', 'X', 'A', '0', '1'});
    Put(count);
    std::uint32_t unread = 0;
    for (const auto& zoneFile : zoneFiles)
    {
        std::cerr << zoneFile << ": reading" << std::endl;
        try
        {
            ReadZone(zoneFile, wanted, prefix, unread);
        }
        catch (const std::exception& exception)
        {
            // (out of memory, say: that zone is left out, not the pack)
            std::cerr << zoneFile << ": " << exception.what() << "\n" << zoneFile << ": 0 animations" << std::endl;
            ++unread;
        }
    }
    std::memcpy(out.data() + 8, &count, sizeof(count));
    std::ofstream(argv[1], std::ios::binary)
        .write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
    std::cerr << count << " animations written to " << argv[1] << " (" << out.size() << " bytes), " << retargeted
              << " turned to BO2 multiplayer's spine, " << stabilized << " with its spine already, " << unturned
              << " left out as their spine couldn't be turned, " << unread << " zones not read\n";
    return count ? 0 : 1;
}
