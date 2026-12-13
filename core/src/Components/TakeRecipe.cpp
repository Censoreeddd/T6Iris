#include "StdInclude.hpp"
#include "Components/TakeRecipe.hpp"
#include "Components/TakeDigest.hpp"
#include "Components/Actors.hpp"
#include "Components/ActorLogic.hpp"
#include "Utilities/AtomicJsonFile.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <limits>
#include <string_view>
#include <utility>
#include <nlohmann/json.hpp>

namespace IWXMVM::Components
{
    namespace
    {
        using Json = nlohmann::json;
        using namespace std::literals;

        constexpr auto Outputs = std::array{
            std::pair{OutputFormat::Video, "video"sv},
            std::pair{OutputFormat::ImageSequence, "image-sequence"sv}, std::pair{OutputFormat::ExrSequence, "exr"sv},
            std::pair{OutputFormat::PngSequence, "png-sequence"sv}
        };
        constexpr auto Codecs = std::array{
            std::pair{VideoCodec::Prores4444XQ, "prores-4444-xq"sv}, std::pair{VideoCodec::Prores4444, "prores-4444"sv},
            std::pair{VideoCodec::Prores422HQ, "prores-422-hq"sv}, std::pair{VideoCodec::Prores422, "prores-422"sv},
            std::pair{VideoCodec::Prores422LT, "prores-422-lt"sv}
        };
        constexpr auto Kinds = std::array{
            std::pair{PassType::Default, "color"sv}, std::pair{PassType::Depth, "depth"sv},
            std::pair{PassType::Normal, "normals"sv}, std::pair{PassType::LumaMatte, "luma-matte"sv},
            std::pair{PassType::Wireframe, "wireframe"sv}, std::pair{PassType::Matte, "matte"sv},
            std::pair{PassType::Effects, "effects"sv}, std::pair{PassType::EffectsMatte, "effects-matte"sv}
        };
        constexpr auto Elements = std::array{
            std::pair{VisibleElements::Everything, "all"sv}, std::pair{VisibleElements::WorldAndPlayers, "world-and-players"sv},
            std::pair{VisibleElements::OnlyGun, "gun"sv}, std::pair{VisibleElements::OnlyWorld, "world"sv},
            std::pair{VisibleElements::OnlyPlayers, "green-screen"sv}
        };
        constexpr auto Cameras = std::array{
            std::pair{Camera::Mode::FirstPerson, "first-person"sv}, std::pair{Camera::Mode::ThirdPerson, "third-person"sv},
            std::pair{Camera::Mode::Free, "free"sv}, std::pair{Camera::Mode::Orbit, "orbit"sv},
            std::pair{Camera::Mode::Dolly, "dolly"sv}, std::pair{Camera::Mode::Bone, "bone"sv}
        };

        template <typename Enum, std::size_t N>
        std::string_view Encode(Enum value, const std::array<std::pair<Enum, std::string_view>, N>& values)
        {
            for (const auto& [known, name] : values)
                if (known == value) return name;
            throw std::runtime_error("A recording option has no mapping in this take recipe version.");
        }
        template <typename Enum, std::size_t N>
        Enum Decode(const Json& node, const std::array<std::pair<Enum, std::string_view>, N>& values)
        {
            const auto& text = node.get_ref<const std::string&>();
            for (const auto& [value, name] : values)
                if (name == text) return value;
            throw std::runtime_error("Unsupported take option: " + text);
        }

        void RequireKeys(const Json& node, std::initializer_list<std::string_view> names)
        {
            if (node.is_object() && node.size() == names.size() &&
                std::all_of(names.begin(), names.end(), [&](auto name) { return node.contains(name); }))
                return;
            throw std::runtime_error("The take recipe contains missing or unsupported fields.");
        }

        std::uint64_t Unsigned(const Json& field, std::uint64_t max)
        {
            if (field.is_number_unsigned() && field.get<std::uint64_t>() <= max)
                return field.get<std::uint64_t>();
            throw std::runtime_error("A take recipe contains an invalid integer.");
        }

        bool ValidSize(Resolution r)
        {
            // Matches the largest D3D11 two-dimensional texture.
            return r.width > 0 && r.height > 0 && r.width <= 16384 && r.height <= 16384;
        }
        Json Size(Resolution r) { return {r.width, r.height}; }
        Resolution ReadSize(const Json& a)
        {
            if (!a.is_array() || a.size() != 2)
                throw std::runtime_error("A take recipe contains invalid dimensions.");
            return {static_cast<std::int32_t>(Unsigned(a[0], 16384)), static_cast<std::int32_t>(Unsigned(a[1], 16384))};
        }

        std::pair<std::string, std::uintmax_t> DescribeFilm(const std::filesystem::path& path)
        {
            std::ifstream in(path, std::ios::binary);
            if (!in)
                throw std::runtime_error("The active Theater film file cannot be opened.");
            TakeDigest digest;
            std::uintmax_t length = 0;
            std::array<char, 32768> buffer;
            while (in.read(buffer.data(), buffer.size()) || in.gcount() != 0)
            {
                const auto bytes = static_cast<std::size_t>(in.gcount());
                length += bytes;
                digest.Append(std::string_view(buffer.data(), bytes));
            }
            if (!in.eof() || !length)
                throw std::runtime_error("The active Theater film could not be read completely.");
            return {digest.Hex(), length};
        }

        bool IsDigest(const std::string& s)
        {
            return s.size() == 16 && s.find_first_not_of("0123456789abcdef") == std::string::npos;
        }

        Json SaveColor(glm::vec3 color) { return {color.r, color.g, color.b}; }

        glm::vec3 ReadColor(const Json& color)
        {
            if (!color.is_array() || color.size() != 3)
                throw std::runtime_error("A take stream color needs RGB values.");
            glm::vec3 result;
            for (int i = 0; i < 3; ++i)
            {
                result[i] = color.at(i).get<float>();
                if (!std::isfinite(result[i]))
                    throw std::runtime_error("A take stream color must be finite.");
            }
            return result;
        }
        Json SavePass(const PassData& p)
        {
            return {{"kind", Encode(p.type, Kinds)}, {"elements", Encode(p.elements, Elements)}, {"reshade", p.useReshade},
                    {"keep_players", p.keepPlayers}, {"keep_actors", p.keepActors}, {"keep_props", p.keepProps},
                    {"keep_guns", p.keepGuns}, {"keep_world", p.keepWorld}, {"keep_effects", p.keepEffects},
                    {"key_color", SaveColor(p.keyColor)}, {"wire_color", SaveColor(p.wireColor)},
                    {"wire_background", SaveColor(p.wireBackground)}, {"wire_world", p.wireWorld},
                    {"wire_players", p.wirePlayers}, {"wire_actors", p.wireActors},
                    {"wire_props", p.wireProps}, {"wire_guns", p.wireGuns}};
        }
        PassData ReadPass(const Json& p, unsigned version)
        {
            if (version == 2)
                RequireKeys(p, {"kind","elements","reshade","keep_players","keep_actors","keep_props","keep_guns","keep_world",
                                "keep_effects","key_color","wire_color","wire_background","wire_world","wire_players",
                                "wire_actors","wire_props","wire_guns"});
            else
                RequireKeys(p, {"kind","elements","reshade","keep_players","keep_actors","keep_props","keep_guns","keep_world"});
            PassData pass{};
            pass.type = Decode(p.at("kind"), Kinds);
            pass.elements = Decode(p.at("elements"), Elements);
            pass.useReshade = p.at("reshade").get<bool>();
            pass.keepPlayers = p.at("keep_players").get<bool>();
            pass.keepActors = p.at("keep_actors").get<bool>();
            pass.keepProps = p.at("keep_props").get<bool>();
            pass.keepGuns = p.at("keep_guns").get<bool>();
            pass.keepWorld = p.at("keep_world").get<bool>();
            if (version == 2)
            {
                pass.keepEffects = p.at("keep_effects").get<bool>();
                pass.keyColor = ReadColor(p.at("key_color"));
                pass.wireColor = ReadColor(p.at("wire_color"));
                pass.wireBackground = ReadColor(p.at("wire_background"));
                pass.wireWorld = p.at("wire_world").get<bool>();
                pass.wirePlayers = p.at("wire_players").get<bool>();
                pass.wireActors = p.at("wire_actors").get<bool>();
                pass.wireProps = p.at("wire_props").get<bool>();
                pass.wireGuns = p.at("wire_guns").get<bool>();
            }
            return pass;
        }
    }

    TakeRecipe TakeRecipe::Make(const CaptureSettings& original, Resolution render, const std::filesystem::path& film,
                                std::uint32_t endTick, Camera::Mode mode, std::string revision)
    {
        TakeRecipe recipe;
        const auto name = film.filename().u8string();
        recipe.filmName.assign(name.begin(), name.end());
        recipe.filmEndTick = endTick;
        recipe.camera = mode;
        recipe.sceneRevision = std::move(revision);
        recipe.settings = original;
        // (the name typed for the files is this capture's: a take's streams are re-recorded by their own names)
        recipe.settings.fileName.clear();
        for (auto& pass : recipe.settings.passes)
            pass.pipe = nullptr;
        recipe.actualRender = render;
        std::tie(recipe.filmDigest, recipe.filmBytes) = DescribeFilm(film);
        recipe.Validate();
        return recipe;
    }

    void TakeRecipe::Validate() const
    {
        if (filmName.empty() || filmBytes == 0 || !IsDigest(filmDigest) || (!sceneRevision.empty() && !IsDigest(sceneRevision)))
            throw std::runtime_error("The take recipe has no valid film identity or scene revision.");
        if (settings.startTick >= settings.endTick || filmEndTick == 0)
            throw std::runtime_error("This take has an invalid recording range or film duration.");
        if (!ValidSize(actualRender) || !ValidSize(settings.resolution) ||
            (settings.renderResolution && !ValidSize(*settings.renderResolution)) ||
            settings.framerate < 1 || settings.framerate > 1000)
            throw std::runtime_error("This take has invalid render dimensions or frame rate.");
        if (!(std::isfinite(settings.depthDistance) && settings.depthDistance > 0) ||
            !(std::isfinite(settings.shutter.seconds) && settings.shutter.seconds > 0 && settings.shutter.seconds <= 16.0f) ||
            settings.shutter.samples < 1 || settings.shutter.samples > 64)
            throw std::runtime_error("This take has invalid depth or shutter settings.");
        (void)Encode(settings.outputFormat, Outputs);
        (void)Encode(camera, Cameras);
        if (!settings.videoCodec && settings.outputFormat == OutputFormat::Video)
            throw std::runtime_error("A video take must identify its codec.");
        if (settings.videoCodec) (void)Encode(*settings.videoCodec, Codecs);
        for (const auto& pass : settings.passes)
        {
            (void)Encode(pass.type, Kinds);
            (void)Encode(pass.elements, Elements);
        }
    }

    bool TakeRecipe::MatchesFilm(const std::filesystem::path& film, std::uint32_t endTick) const
    {
        std::error_code error;
        if (film.empty() || filmEndTick != endTick || std::filesystem::file_size(film, error) != filmBytes || error)
            return false;
        return DescribeFilm(film).first == filmDigest;
    }

    std::size_t TakeRecipe::StreamCount() const { return std::max<std::size_t>(1, settings.passes.size()); }

    std::string TakeRecipe::StreamId(std::size_t index) const
    {
        if (index >= StreamCount()) throw std::out_of_range("No such recorded stream.");
        return settings.passes.empty() ? "main" : "pass-" + std::to_string(index + 1);
    }

    std::string TakeRecipe::StreamName(std::size_t index) const
    {
        if (settings.passes.empty() && index == 0) return "Full frame";
        return GetPassName(settings.passes.at(index));
    }

    CaptureSettings TakeRecipe::Select(std::size_t index) const
    {
        Validate();
        if (index >= StreamCount()) throw std::out_of_range("No such recorded stream.");
        auto chosen = settings;
        chosen.renderResolution = actualRender;
        if (!settings.passes.empty())
        {
            chosen.passes = {settings.passes[index]};
            chosen.passes.front().pipe = nullptr;
        }
        return chosen;
    }

    void TakeRecipe::Write(const std::filesystem::path& path) const
    {
        Validate();
        Json streams = Json::array();
        for (std::size_t i = 0; i < StreamCount(); ++i)
            streams.push_back({{"id", StreamId(i)}, {"pass", settings.passes.empty() ? Json(nullptr) : SavePass(settings.passes[i])}});
        Json capture{
            {"in_tick", settings.startTick}, {"out_tick", settings.endTick}, {"fps", settings.framerate},
            {"output_size", Size(settings.resolution)}, {"render_size", Size(actualRender)},
            {"requested_render_size", settings.renderResolution ? Size(*settings.renderResolution) : Json(nullptr)},
            {"format", Encode(settings.outputFormat, Outputs)},
            {"codec", settings.videoCodec ? Json(Encode(*settings.videoCodec, Codecs)) : Json(nullptr)},
            {"depth_distance", settings.depthDistance},
            {"shutter", {{"enabled", settings.shutter.enabled}, {"seconds", settings.shutter.seconds},
                         {"samples", settings.shutter.samples}, {"preview", settings.shutter.preview}}},
            {"exr_float32", settings.exrFloat32}, {"hlae_take", settings.hlaeTake},
            {"custom_output_size", settings.customOutputSize}, {"streams", std::move(streams)}
        };
        AtomicJsonFile::Write(path, {
            {"format", "T6Iris.take-recipe"}, {"version", 2},
            {"film", {{"name", filmName}, {"size", filmBytes}, {"fnv1a64", filmDigest}, {"end_tick", filmEndTick}}},
            {"scene_revision", sceneRevision}, {"camera", Encode(camera, Cameras)}, {"capture", std::move(capture)}
        });
    }

    TakeRecipe TakeRecipe::Read(const std::filesystem::path& path)
    {
        if (std::filesystem::file_size(path) > 1024 * 1024)
            throw std::runtime_error("The selected take recipe exceeds 1 MiB.");
        std::ifstream input(path, std::ios::binary);
        if (!input) throw std::runtime_error("Cannot open the selected take recipe.");
        const Json doc = Json::parse(input);
        RequireKeys(doc, {"format","version","film","scene_revision","camera","capture"});
        const auto version = static_cast<unsigned>(Unsigned(doc.at("version"), 2));
        if (doc.at("format") != "T6Iris.take-recipe" || version == 0)
            throw std::runtime_error("Unsupported Iris take recipe format or version.");
        TakeRecipe r;
        const auto& film = doc.at("film");
        RequireKeys(film, {"name","size","fnv1a64","end_tick"});
        r.filmName = film.at("name").get<std::string>();
        r.filmBytes = Unsigned(film.at("size"), std::numeric_limits<std::uint64_t>::max());
        r.filmDigest = film.at("fnv1a64").get<std::string>();
        constexpr auto maxTick = std::numeric_limits<std::uint32_t>::max();
        r.filmEndTick = static_cast<std::uint32_t>(Unsigned(film.at("end_tick"), maxTick));
        r.camera = Decode(doc.at("camera"), Cameras);
        r.sceneRevision = doc.at("scene_revision").get<std::string>();
        const auto& c = doc.at("capture");
        if (version == 2)
            RequireKeys(c, {"in_tick","out_tick","fps","output_size","render_size","requested_render_size","format",
                            "codec","depth_distance","shutter","streams","exr_float32","hlae_take","custom_output_size"});
        else
            RequireKeys(c, {"in_tick","out_tick","fps","output_size","render_size","requested_render_size","format",
                        "codec","depth_distance","shutter","streams"});
        auto& s = r.settings;
        if (version == 2)
        {
            s.exrFloat32 = c.at("exr_float32").get<bool>();
            s.hlaeTake = c.at("hlae_take").get<bool>();
            s.customOutputSize = c.at("custom_output_size").get<bool>();
        }
        s.startTick = static_cast<std::uint32_t>(Unsigned(c.at("in_tick"), maxTick));
        s.endTick = static_cast<std::uint32_t>(Unsigned(c.at("out_tick"), maxTick));
        s.framerate = static_cast<std::int32_t>(Unsigned(c.at("fps"), 1000));
        s.resolution = ReadSize(c.at("output_size"));
        r.actualRender = ReadSize(c.at("render_size"));
        if (!c.at("requested_render_size").is_null()) s.renderResolution = ReadSize(c.at("requested_render_size"));
        s.outputFormat = Decode(c.at("format"), Outputs);
        if (!c.at("codec").is_null()) s.videoCodec = Decode(c.at("codec"), Codecs);
        s.depthDistance = c.at("depth_distance").get<float>();
        const auto& shutter = c.at("shutter");
        RequireKeys(shutter, {"enabled","seconds","samples","preview"});
        s.shutter = {shutter.at("enabled").get<bool>(), shutter.at("seconds").get<float>(),
                     static_cast<std::int32_t>(Unsigned(shutter.at("samples"), 64)), shutter.at("preview").get<bool>()};
        const auto& streams = c.at("streams");
        if (!streams.is_array() || streams.empty()) throw std::runtime_error("The take lists no recorded streams.");
        for (const auto& stream : streams)
        {
            RequireKeys(stream, {"id", "pass"});
            if (stream.at("pass").is_null())
            {
                if (streams.size() != 1 || stream.at("id") != "main")
                    throw std::runtime_error("An ordinary full-frame take must contain exactly one main stream.");
            }
            else
            {
                s.passes.push_back(ReadPass(stream.at("pass"), version));
                if (stream.at("id") != r.StreamId(s.passes.size() - 1))
                    throw std::runtime_error("The take has a missing or duplicated stream identifier.");
            }
        }
        r.Validate();
        return r;
    }

    std::string TakeRecipe::CurrentSceneRevision()
    {
        ActorLogic::Scene scene{};
        scene.actors = Actors::GetActors();
        TakeDigest digest;
        digest.Append(ActorLogic::SceneToJson(scene, "").dump());
        return digest.Hex();
    }
}
