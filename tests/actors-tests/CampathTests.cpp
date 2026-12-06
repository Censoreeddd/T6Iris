#include "StdInclude.hpp"
#include "Test.hpp"

#include "Components/CampathFile.hpp"
#include "Components/CampathTransform.hpp"

using namespace IWXMVM;
using namespace IWXMVM::Components;

namespace
{
    const Types::KeyframeableProperty CAMPATH(Types::KeyframeablePropertyType::CampathCamera, "Campath",
                                              Types::KeyframeValueType::CameraData, -50, 50);
    const Types::KeyframeableProperty AIM(Types::KeyframeablePropertyType::DollyAimTarget, "Aim",
                                          Types::KeyframeValueType::Vector3, 0, 1);

    Types::Keyframe Node(std::uint32_t tick, glm::vec3 position, glm::vec3 angles, float fov = 65.0f)
    {
        return Types::Keyframe(CAMPATH, tick, Types::CameraData{position, angles, fov});
    }

    Types::Keyframe Target(std::uint32_t tick, glm::vec3 position)
    {
        return Types::Keyframe(AIM, tick, Types::KeyframeValue(position));
    }

    // the angles of a turn nearest the ones it was turned from, worked out here by glm's own extraction (the game's is
    // MathUtils::NearestAngles), so these tests don't depend on the code they are to check
    glm::vec3 NearestOf(const glm::mat3& turn, glm::vec3 previous)
    {
        float yaw = 0.0f, pitch = 0.0f, roll = 0.0f;
        glm::extractEulerAngleZYX(glm::mat4(turn), yaw, pitch, roll);
        glm::vec3 angles(glm::degrees(pitch), glm::degrees(yaw), glm::degrees(roll));
        for (int i = 0; i < 3; ++i)
            angles[i] += 360.0f * std::round((previous[i] - angles[i]) / 360.0f);
        return angles;
    }

    glm::vec3 Forward(glm::vec3 angles)
    {
        return CampathTransform::TurnMatrix(angles)[0];
    }

    bool Near(glm::vec3 a, glm::vec3 b, float tolerance = 1.0e-3f)
    {
        return glm::distance(a, b) <= tolerance;
    }

    bool NearMatrix(const glm::mat3& a, const glm::mat3& b, float tolerance = 1.0e-4f)
    {
        for (int column = 0; column < 3; ++column)
            if (!Near(a[column], b[column], tolerance))
                return false;
        return true;
    }

    std::vector<Types::Keyframe> SampleNodes()
    {
        auto nodes = std::vector<Types::Keyframe>{
            Node(1200, {100.0f, 200.0f, 60.0f}, {5.0f, 30.0f, 0.0f}, 70.0f),
            Node(2600, {300.0f, 250.0f, 80.0f}, {-10.0f, 60.0f, 2.5f}, 55.0f),
            Node(4100, {420.0f, -80.0f, 95.0f}, {0.0f, 400.0f, -3.0f}, 90.0f),
        };
        nodes[0].interpolation = Types::KeyInterpolation::Smooth;
        nodes[0].easeOut = 0.3f;
        nodes[0].autoEaseOut = true;
        nodes[1].interpolation = Types::KeyInterpolation::Linear;
        nodes[1].easeIn = 0.25f;
        nodes[1].easeOut = 0.5f;
        nodes[1].handleOut.set = true;
        nodes[1].handleOut.influence = 0.4f;
        nodes[1].handleOut.slope = {0.01f, -0.002f, 0.0003f, 0.0f, 0.0125f, 0.0f, -0.00071f};
        nodes[2].interpolation = Types::KeyInterpolation::Hold;
        nodes[2].autoEaseIn = true;
        nodes[2].handleIn.set = true;
        nodes[2].handleIn.influence = 0.2f;
        return nodes;
    }

    CampathFile::Campath SampleCampath()
    {
        CampathFile::Campath campath;
        campath.game = "T6";
        campath.demo = "mp_raid film";
        campath.constantSpeed = true;
        campath.nodes = SampleNodes();
        campath.start = 1200;
        return campath;
    }

    std::optional<CampathFile::Campath> RoundTrip(const CampathFile::Campath& campath, std::uint32_t firstTick,
                                                  std::string* why = nullptr)
    {
        // (through the text, as a file is)
        const auto text = CampathFile::Write(campath).dump(2);
        return CampathFile::Read(nlohmann::json::parse(text), CAMPATH, AIM, firstTick, why);
    }
}  // namespace

// ---- CampathTransform ----

TEST("campath transform: a yaw turns the path about its pivot and turns each node with it")
{
    const CampathTransform::Change change{.pivot = {10.0f, 0.0f, 5.0f}, .turn = {0.0f, 90.0f, 0.0f}};
    const auto node = Node(0, {110.0f, 0.0f, 5.0f}, {12.0f, 20.0f, 3.0f}, 77.0f);
    const auto turned = CampathTransform::Apply(node.value.cameraData, change, NearestOf);
    // (100 units ahead of the pivot along +X goes to 100 along +Y)
    CHECK(Near(turned.position, {10.0f, 100.0f, 5.0f}));
    CHECK_NEAR(turned.rotation.x, 12.0f, 1.0e-4);
    CHECK_NEAR(turned.rotation.y, 110.0f, 1.0e-4);
    CHECK_NEAR(turned.rotation.z, 3.0f, 1.0e-4);
    CHECK_NEAR(turned.fov, 77.0f, 1.0e-6);
}

TEST("campath transform: the pivot itself stays put, and a move is along the map's axes")
{
    const CampathTransform::Change change{.pivot = {1.0f, 2.0f, 3.0f}, .turn = {0.0f, 33.0f, 0.0f}};
    CHECK(Near(CampathTransform::Apply(change.pivot, change), change.pivot, 1.0e-4f));

    const CampathTransform::Change slide{.pivot = {50.0f, 50.0f, 50.0f}, .move = {10.0f, -20.0f, 30.0f}};
    const auto moved = CampathTransform::Apply(Node(0, {1.0f, 2.0f, 3.0f}, {4.0f, 5.0f, 6.0f}).value.cameraData, slide,
                                               NearestOf);
    CHECK(Near(moved.position, {11.0f, -18.0f, 33.0f}));
    CHECK(Near(moved.rotation, {4.0f, 5.0f, 6.0f}, 1.0e-6f));
}

TEST("campath transform: a turn then a move, and nothing at all when the change is none")
{
    CampathTransform::Change none;
    CHECK(none.IsNone());
    const auto node = Node(0, {7.0f, 8.0f, 9.0f}, {1.0f, 2.0f, 3.0f}, 60.0f);
    const auto same = CampathTransform::Apply(node.value.cameraData, none, NearestOf);
    CHECK(same.position == node.value.cameraData.position);
    CHECK(same.rotation == node.value.cameraData.rotation);

    CampathTransform::Change both{.pivot = {0.0f, 0.0f, 0.0f}, .turn = {0.0f, 180.0f, 0.0f}, .move = {5.0f, 0.0f, 0.0f}};
    CHECK(!both.IsNone());
    // (100 ahead of the pivot, half a turn round, is 100 behind it, then 5 along)
    CHECK(Near(CampathTransform::Apply(glm::vec3(100.0f, 0.0f, 0.0f), both), {-95.0f, 0.0f, 0.0f}, 1.0e-3f));
}

TEST("campath transform: a yaw keeps a node's whole turns, as nodes' angles are kept as they are set")
{
    const CampathTransform::Change change{.turn = {0.0f, 30.0f, 0.0f}};
    const auto turned = CampathTransform::Apply(Node(0, {1.0f, 0.0f, 0.0f}, {0.0f, 400.0f, 0.0f}).value.cameraData,
                                                change, NearestOf);
    CHECK_NEAR(turned.rotation.y, 430.0f, 1.0e-4);
    const auto back = CampathTransform::Apply(Node(0, {1.0f, 0.0f, 0.0f}, {0.0f, -350.0f, 0.0f}).value.cameraData,
                                              CampathTransform::Change{.turn = {0.0f, -20.0f, 0.0f}}, NearestOf);
    CHECK_NEAR(back.rotation.y, -370.0f, 1.0e-4);
}

TEST("campath transform: a general turn moves positions and orientations as one rigid piece")
{
    const auto nodes = SampleNodes();
    const CampathTransform::Change change{.pivot = {120.0f, 40.0f, 10.0f}, .turn = {15.0f, 70.0f, -25.0f},
                                          .move = {-30.0f, 12.0f, 200.0f}};
    const auto turn = CampathTransform::TurnMatrix(change.turn);
    std::vector<Types::CameraData> after;
    for (const auto& node : nodes)
        after.push_back(CampathTransform::Apply(node.value.cameraData, change, NearestOf));

    for (std::size_t i = 0; i < nodes.size(); ++i)
    {
        const auto& before = nodes[i].value.cameraData;
        // the orientation is the old one turned by the same turn (the angles may be written another way round)
        CHECK(NearMatrix(CampathTransform::TurnMatrix(after[i].rotation),
                         turn * CampathTransform::TurnMatrix(before.rotation)));
        CHECK(Near(Forward(after[i].rotation), turn * Forward(before.rotation)));
        // the position as a point of the turned map
        CHECK(Near(after[i].position, change.pivot + turn * (before.position - change.pivot) + change.move, 1.0e-2f));
        CHECK_NEAR(after[i].fov, before.fov, 1.0e-6);
        // (the angles are the nearest to the node's: none half a turn off)
        CHECK(std::abs(after[i].rotation.y - before.rotation.y) <= 360.0f);
    }
    // and the shape is kept: the nodes are as far from each other as they were
    for (std::size_t i = 0; i + 1 < nodes.size(); ++i)
        CHECK_NEAR(glm::distance(after[i].position, after[i + 1].position),
                   glm::distance(nodes[i].value.cameraData.position, nodes[i + 1].value.cameraData.position), 1.0e-2);
}

TEST("campath transform: a yaw alone is the same turn as the general one")
{
    const CampathTransform::Change change{.pivot = {5.0f, 6.0f, 7.0f}, .turn = {0.0f, 47.0f, 0.0f}};
    for (const auto& node : SampleNodes())
    {
        const auto fast = CampathTransform::Apply(node.value.cameraData, change, NearestOf);
        // (the same turn as a matrix, as a pitch or roll of a hair would take it)
        const auto matrix = NearestOf(CampathTransform::TurnMatrix(change.turn) *
                                          CampathTransform::TurnMatrix(node.value.cameraData.rotation),
                                      node.value.cameraData.rotation);
        CHECK(NearMatrix(CampathTransform::TurnMatrix(fast.rotation), CampathTransform::TurnMatrix(matrix)));
    }
}

TEST("campath transform: pivots are the first node, the middle, or the camera")
{
    // (the first node is the earliest, wherever it is in the list)
    std::vector<Types::Keyframe> nodes = {Node(3000, {30.0f, 0.0f, 0.0f}, {}), Node(1000, {10.0f, 0.0f, 0.0f}, {}),
                                          Node(2000, {20.0f, 60.0f, 0.0f}, {})};
    const glm::vec3 camera(-5.0f, -6.0f, -7.0f);
    CHECK(Near(CampathTransform::GetPivot(CampathTransform::Pivot::FirstNode, nodes, camera), {10.0f, 0.0f, 0.0f}));
    CHECK(Near(CampathTransform::GetPivot(CampathTransform::Pivot::Middle, nodes, camera), {20.0f, 20.0f, 0.0f}));
    CHECK(Near(CampathTransform::GetPivot(CampathTransform::Pivot::Camera, nodes, camera), camera));
    // (nothing to go round: the camera)
    CHECK(Near(CampathTransform::GetPivot(CampathTransform::Pivot::FirstNode, {}, camera), camera));
    CHECK(CampathTransform::GetFirst({}) == nullptr);
    CHECK(CampathTransform::GetFirst(nodes)->tick == 1000);
}

TEST("campath transform: starting at the camera puts the first node there, facing as the camera does")
{
    // (the second node is 100 units ahead of the first, the way it faces)
    const std::vector<Types::Keyframe> nodes = {Node(0, {0.0f, 0.0f, 0.0f}, {0.0f, 10.0f, 0.0f}),
                                                Node(1000, 100.0f * Forward({0.0f, 10.0f, 0.0f}), {0.0f, 10.0f, 0.0f})};
    const glm::vec3 camera(500.0f, -20.0f, 64.0f);
    const auto change = CampathTransform::StartAt(nodes[0].value.cameraData, camera, 270.0f);

    const auto first = CampathTransform::Apply(nodes[0].value.cameraData, change, NearestOf);
    const auto second = CampathTransform::Apply(nodes[1].value.cameraData, change, NearestOf);
    CHECK(Near(first.position, camera, 1.0e-3f));
    // (the short way round: 10 to 270 is 100 degrees the other way, which is -90)
    CHECK_NEAR(first.rotation.y, -90.0f, 1.0e-3);
    // the second node is as far on as it was, in the camera's direction (yaw 270 looks along -Y)
    CHECK(Near(second.position, {500.0f, -120.0f, 64.0f}, 1.0e-2f));
    CHECK(Near(Forward(first.rotation), Forward({0.0f, 270.0f, 0.0f}), 1.0e-4f));

    // a camera already facing the same way only moves the path
    const auto slide = CampathTransform::StartAt(nodes[0].value.cameraData, camera, 10.0f);
    CHECK_NEAR(slide.turn.y, 0.0f, 1.0e-4);
    CHECK(Near(slide.move, camera, 1.0e-4f));
}

TEST("campath transform: the turn to the camera's heading is never more than half a turn")
{
    for (const float first : {-720.0f, -190.0f, -10.0f, 0.0f, 10.0f, 170.0f, 350.0f, 725.0f})
        for (const float camera : {0.0f, 90.0f, 179.0f, 181.0f, 270.0f, 359.0f})
        {
            const auto change = CampathTransform::StartAt(Node(0, {}, {0.0f, first, 0.0f}).value.cameraData, {}, camera);
            CHECK(std::abs(change.turn.y) <= 180.0f + 1.0e-3f);
            // (and the heading it ends in is the camera's)
            CHECK(Near(Forward({0.0f, first + change.turn.y, 0.0f}), Forward({0.0f, camera, 0.0f}), 1.0e-3f));
        }
}

TEST("campath transform: a path read from a file starts at the camera, its look-at targets and shape with it")
{
    // (the path from the first real test: saved on one map, put at the camera on another)
    std::vector<Types::Keyframe> nodes = {
        Node(30260, {2232.6238f, 3201.7578f, 114.87997f}, {-4.420729f, 452.62323f, -0.0f}, 60.0f),
        Node(30762, {2232.6238f, 3266.8f, 114.87997f}, {-4.420729f, 452.62323f, 0.0f}, 60.0f),
        Node(31038, {2232.6238f, 3294.8f, 114.87997f}, {-10.4f, 448.4f, -0.0f}, 60.0f),
    };
    nodes[1].interpolation = Types::KeyInterpolation::Smooth;
    nodes[1].easeOut = 0.47f;
    std::vector<Types::Keyframe> aim = {Target(30695, {2225.5796f, 3386.5896f, 123.0489f})};
    const auto before = nodes;
    const auto aimBefore = aim;
    const glm::vec3 camera(-300.0f, 120.0f, 64.0f);

    CHECK(CampathTransform::PlaceAtCamera(nodes, aim, camera, 200.0f, NearestOf));

    // the first node is the camera's place, and its heading the camera's
    CHECK(Near(nodes[0].value.cameraData.position, camera, 1.0e-3f));
    CHECK_NEAR(std::remainder(nodes[0].value.cameraData.rotation.y - 200.0f, 360.0f), 0.0f, 1.0e-3);
    // the others kept their shape: as far on, turned by the same heading (about 3 degrees round from the path's line)
    const float turned = 200.0f - 452.62323f;
    const glm::mat3 turn = CampathTransform::TurnMatrix({0.0f, turned, 0.0f});
    for (std::size_t i = 1; i < nodes.size(); ++i)
    {
        const auto offset = before[i].value.cameraData.position - before[0].value.cameraData.position;
        CHECK(Near(nodes[i].value.cameraData.position - nodes[0].value.cameraData.position, turn * offset, 1.0e-2f));
        CHECK_NEAR(nodes[i].value.cameraData.rotation.y - nodes[0].value.cameraData.rotation.y,
                   before[i].value.cameraData.rotation.y - before[0].value.cameraData.rotation.y, 1.0e-3);
        CHECK_NEAR(nodes[i].value.cameraData.rotation.x, before[i].value.cameraData.rotation.x, 1.0e-4);
    }
    // (it went along the line it was on, which is now the camera's line less the 2.6 degrees it was off by)
    CHECK(Near(glm::normalize(nodes[1].value.cameraData.position - nodes[0].value.cameraData.position),
               Forward({0.0f, 200.0f - 2.62323f, 0.0f}), 1.0e-3f));
    // times, fields of view and how each node eases are the file's
    for (std::size_t i = 0; i < nodes.size(); ++i)
    {
        CHECK(nodes[i].tick == before[i].tick);
        CHECK_NEAR(nodes[i].value.cameraData.fov, before[i].value.cameraData.fov, 1.0e-6);
    }
    CHECK(nodes[1].interpolation == Types::KeyInterpolation::Smooth);
    CHECK_NEAR(nodes[1].easeOut, 0.47f, 1.0e-6);
    // the look-at target went the same way, so it is looked at from where it was
    CHECK(aim[0].tick == aimBefore[0].tick);
    CHECK(Near(aim[0].value.vector3 - nodes[0].value.cameraData.position,
               turn * (aimBefore[0].value.vector3 - before[0].value.cameraData.position), 1.0e-2f));
}

TEST("campath transform: a path with no look-at targets or no nodes is put without trouble, one already there is left")
{
    std::vector<Types::Keyframe> nodes = {Node(0, {10.0f, 20.0f, 30.0f}, {1.0f, 2.0f, 3.0f}),
                                          Node(500, {40.0f, 20.0f, 30.0f}, {1.0f, 2.0f, 3.0f})};
    std::vector<Types::Keyframe> none;

    // no targets: the nodes still go
    CHECK(CampathTransform::PlaceAtCamera(nodes, none, {5.0f, 6.0f, 7.0f}, 90.0f, NearestOf));
    CHECK(none.empty());
    CHECK(Near(nodes[0].value.cameraData.position, {5.0f, 6.0f, 7.0f}, 1.0e-3f));

    // already at the camera (where it was put, facing as it faces): nothing to do, nothing moved
    const auto placed = nodes;
    CHECK(!CampathTransform::PlaceAtCamera(nodes, none, {5.0f, 6.0f, 7.0f}, nodes[0].value.cameraData.rotation.y,
                                           NearestOf));
    for (std::size_t i = 0; i < nodes.size(); ++i)
        CHECK(Near(nodes[i].value.cameraData.position, placed[i].value.cameraData.position, 1.0e-6f));

    // nothing to put
    std::vector<Types::Keyframe> empty;
    CHECK(!CampathTransform::PlaceAtCamera(empty, none, {1.0f, 2.0f, 3.0f}, 45.0f, NearestOf));
    CHECK(empty.empty());
}

// ---- CampathFile ----

TEST("campath file: a path comes back as it was written, shapes and all")
{
    const auto campath = SampleCampath();
    std::string why;
    const auto read = RoundTrip(campath, campath.start, &why);
    CHECK(read.has_value());
    if (!read)
        return;
    CHECK(read->game == "T6");
    CHECK(read->demo == "mp_raid film");
    CHECK(read->constantSpeed);
    CHECK(!read->hasAim);
    CHECK(read->skipped == 0);
    CHECK(read->start == 1200);
    CHECK(read->nodes.size() == campath.nodes.size());
    for (std::size_t i = 0; i < read->nodes.size() && i < campath.nodes.size(); ++i)
    {
        const auto& a = campath.nodes[i];
        const auto& b = read->nodes[i];
        CHECK(a.tick == b.tick);
        CHECK(a.value.cameraData.position == b.value.cameraData.position);
        CHECK(a.value.cameraData.rotation == b.value.cameraData.rotation);
        CHECK(a.value.cameraData.fov == b.value.cameraData.fov);
        CHECK(a.interpolation == b.interpolation);
        CHECK(a.easeIn == b.easeIn);
        CHECK(a.easeOut == b.easeOut);
        CHECK(a.autoEaseIn == b.autoEaseIn);
        CHECK(a.autoEaseOut == b.autoEaseOut);
        CHECK(a.handleIn.set == b.handleIn.set);
        CHECK(a.handleOut.set == b.handleOut.set);
        CHECK(a.handleIn.influence == b.handleIn.influence);
        CHECK(a.handleOut.influence == b.handleOut.influence);
        // (the handle's slope for each of the 7 values)
        CHECK(a.handleOut.slope == b.handleOut.slope || !a.handleOut.set);
        CHECK(&b.property.get() == &CAMPATH);
    }
}

TEST("campath file: the first node goes at the tick asked for, the times between kept")
{
    const auto campath = SampleCampath();
    const auto read = RoundTrip(campath, 90000);
    CHECK(read.has_value());
    if (!read)
        return;
    CHECK(read->start == 90000);
    CHECK(read->nodes[0].tick == 90000);
    CHECK(read->nodes[1].tick == 90000 + (2600 - 1200));
    CHECK(read->nodes[2].tick == 90000 + (4100 - 1200));
    CHECK(CampathFile::GetLength(*read) == 4100 - 1200);
    // earlier than it was made is fine too
    const auto early = RoundTrip(campath, 0);
    CHECK(early.has_value() && early->nodes[0].tick == 0 && early->nodes[2].tick == 2900);
}

TEST("campath file: the file keeps no demo's times, only those from the first node")
{
    const auto text = CampathFile::Write(SampleCampath());
    CHECK(text["nodes"][0]["ms"] == 0);
    CHECK(text["nodes"][1]["ms"] == 1400);
    CHECK(text["nodes"][2]["ms"] == 2900);
    CHECK(text["format"] == "IrisCampath");
    CHECK(text["version"] == 1);
    // (and no look-at target without keys of one)
    CHECK(!text.contains("aim"));
}

TEST("campath file: numbers are written as the shortest text that gives them back")
{
    auto campath = SampleCampath();
    campath.nodes.erase(campath.nodes.begin() + 1, campath.nodes.end());
    campath.nodes[0].easeOut = 0.3f;
    campath.nodes[0].value.cameraData.fov = 62.5f;
    const auto text = CampathFile::Write(campath).dump();
    CHECK(text.find("\"easeOut\":0.3") != std::string::npos);
    CHECK(text.find("0.3000000") == std::string::npos);
    CHECK(text.find("\"fov\":62.5") != std::string::npos);
}

TEST("campath file: the look-at targets go with the path, and a target before the first node makes room")
{
    auto campath = SampleCampath();
    campath.hasAim = true;
    campath.aimMuted = true;
    campath.aim = {Target(900, {1.0f, 2.0f, 3.0f}), Target(2000, {40.0f, 50.0f, 60.0f})};
    campath.aim[1].interpolation = Types::KeyInterpolation::Linear;
    campath.aim[1].easeIn = 0.5f;

    const auto read = RoundTrip(campath, 5000);
    CHECK(read.has_value());
    if (!read)
        return;
    CHECK(read->hasAim);
    CHECK(read->aimMuted);
    CHECK(read->aim.size() == 2);
    // (the first target is 300 ms before the first node, which is at 5000)
    CHECK(read->aim[0].tick == 4700);
    CHECK(read->aim[1].tick == 5800);
    CHECK(read->aim[0].value.vector3 == glm::vec3(1.0f, 2.0f, 3.0f));
    CHECK(read->aim[1].value.vector3 == glm::vec3(40.0f, 50.0f, 60.0f));
    CHECK(read->aim[1].interpolation == Types::KeyInterpolation::Linear);
    CHECK(read->aim[1].easeIn == 0.5f);
    CHECK(&read->aim[0].property.get() == &AIM);

    // with the first node at the start of the demo, the path starts after it, so the target has its tick
    const auto early = RoundTrip(campath, 0);
    CHECK(early.has_value());
    if (!early)
        return;
    CHECK(early->start == 300);
    CHECK(early->nodes[0].tick == 300);
    CHECK(early->aim[0].tick == 0);
    CHECK(early->aim[1].tick == 1100);
}

TEST("campath file: what isn't a campath says so")
{
    std::string why;
    CHECK(!CampathFile::Read(nlohmann::json::parse("[1,2,3]"), CAMPATH, AIM, 0, &why));
    CHECK(why.find("isn't a campath") != std::string::npos);

    // (a keys file, which Export keys makes, is another thing)
    why.clear();
    CHECK(!CampathFile::Read(nlohmann::json::parse(R"({"game":"T6","demo":"x","properties":[]})"), CAMPATH, AIM, 0, &why));
    CHECK(why.find("isn't a campath") != std::string::npos);

    why.clear();
    CHECK(!CampathFile::Read(nlohmann::json::parse(R"({"format":"IrisCampath","nodes":[]})"), CAMPATH, AIM, 0, &why));
    CHECK(why.find("no nodes") != std::string::npos);

    why.clear();
    CHECK(!CampathFile::Read(nlohmann::json::parse(R"({"format":"IrisCampath"})"), CAMPATH, AIM, 0, &why));
    CHECK(!why.empty());

    // all of its nodes unreadable
    why.clear();
    CHECK(!CampathFile::Read(nlohmann::json::parse(R"({"format":"IrisCampath","nodes":[{"ms":0,"position":[1,2]}]})"),
                             CAMPATH, AIM, 0, &why));
    CHECK(why.find("None of the file's nodes") != std::string::npos);
    // (and no why asked for is no trouble)
    CHECK(!CampathFile::Read(nlohmann::json::parse("{}"), CAMPATH, AIM, 0));
}

TEST("campath file: a node that doesn't read is left out and counted, the others kept")
{
    const auto json = nlohmann::json::parse(R"({
        "format": "IrisCampath", "version": 1,
        "nodes": [
            {"ms": 0,    "position": [0, 0, 0],   "angles": [0, 0, 0], "fov": 65},
            {"ms": 500,  "position": [1, 2],      "angles": [0, 0, 0], "fov": 65},
            {"ms": 1000, "position": [3, 4, 5],   "angles": [0, 90, 0], "fov": 80, "interpolation": "Linear"},
            {"ms": 1500, "position": [1e12, 0, 0], "angles": [0, 0, 0], "fov": 65},
            "nonsense",
            {"ms": 2000, "position": [6, 7, 8],   "angles": [0, 180, 0]}
        ]})");
    const auto read = CampathFile::Read(json, CAMPATH, AIM, 100);
    CHECK(read.has_value());
    if (!read)
        return;
    CHECK(read->nodes.size() == 3);
    CHECK(read->skipped == 3);
    CHECK(read->nodes[1].tick == 1100);
    CHECK(read->nodes[1].interpolation == Types::KeyInterpolation::Linear);
    // (a node without a field of view has the usual one)
    CHECK_NEAR(read->nodes[2].value.cameraData.fov, 65.0f, 1.0e-6);
}

TEST("campath file: nodes in any order are put in time order, two at one time keep the first")
{
    const auto json = nlohmann::json::parse(R"({
        "format": "IrisCampath",
        "nodes": [
            {"ms": 2000, "position": [20, 0, 0], "angles": [0, 0, 0], "fov": 65},
            {"ms": 0,    "position": [0, 0, 0],  "angles": [0, 0, 0], "fov": 65},
            {"ms": 1000, "position": [10, 0, 0], "angles": [0, 0, 0], "fov": 65},
            {"ms": 1000, "position": [99, 0, 0], "angles": [0, 0, 0], "fov": 65}
        ]})");
    const auto read = CampathFile::Read(json, CAMPATH, AIM, 0);
    CHECK(read.has_value());
    if (!read)
        return;
    CHECK(read->nodes.size() == 3);
    CHECK(read->skipped == 1);
    CHECK(read->nodes[0].tick == 0 && read->nodes[1].tick == 1000 && read->nodes[2].tick == 2000);
    CHECK_NEAR(read->nodes[1].value.cameraData.position.x, 10.0f, 1.0e-6);
}

TEST("campath file: a file whose first node isn't at 0 still starts there, and what's out of range is held in")
{
    const auto json = nlohmann::json::parse(R"({
        "format": "IrisCampath",
        "nodes": [
            {"ms": 7500, "position": [0, 0, 0],  "angles": [0, 0, 0], "fov": 500, "easeIn": 4, "easeOut": -2,
             "handleIn": {"influence": 9, "slope": [1, "x", null]}},
            {"ms": 8500, "position": [10, 0, 0], "angles": [0, 0, 0], "fov": -3, "interpolation": "Wobbly"}
        ]})");
    const auto read = CampathFile::Read(json, CAMPATH, AIM, 2000);
    CHECK(read.has_value());
    if (!read)
        return;
    CHECK(read->start == 2000);
    CHECK(read->nodes[0].tick == 2000 && read->nodes[1].tick == 3000);
    CHECK_NEAR(read->nodes[0].value.cameraData.fov, 179.0f, 1.0e-6);
    CHECK_NEAR(read->nodes[1].value.cameraData.fov, 1.0f, 1.0e-6);
    CHECK_NEAR(read->nodes[0].easeIn, 1.0f, 1.0e-6);
    CHECK_NEAR(read->nodes[0].easeOut, 0.0f, 1.0e-6);
    CHECK(read->nodes[0].handleIn.set);
    CHECK_NEAR(read->nodes[0].handleIn.influence, 1.0f, 1.0e-6);
    CHECK_NEAR(read->nodes[0].handleIn.slope[0], 1.0f, 1.0e-6);
    CHECK_NEAR(read->nodes[0].handleIn.slope[1], 0.0f, 1.0e-6);
    // (a name a later build adds is read as Auto, as the keys files read them)
    CHECK(read->nodes[1].interpolation == Types::KeyInterpolation::Auto);
}

TEST("campath file: a path written, turned and written again still reads")
{
    // the whole use: a path made on one map, put on another by turning it, saved again
    auto campath = SampleCampath();
    const CampathTransform::Change change{.pivot = campath.nodes[0].value.cameraData.position,
                                          .turn = {0.0f, 90.0f, 0.0f},
                                          .move = {1000.0f, -500.0f, 0.0f}};
    for (auto& node : campath.nodes)
        node.value.cameraData = CampathTransform::Apply(node.value.cameraData, change, NearestOf);
    const auto read = RoundTrip(campath, campath.start);
    CHECK(read.has_value());
    if (!read)
        return;
    CHECK(Near(read->nodes[0].value.cameraData.position, {1100.0f, -300.0f, 60.0f}, 1.0e-3f));
    CHECK_NEAR(read->nodes[0].value.cameraData.rotation.y, 120.0f, 1.0e-3);
}
