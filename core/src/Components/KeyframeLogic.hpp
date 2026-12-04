#pragma once
#include "Types/Keyframe.hpp"

#include <span>

namespace IWXMVM::KeyframeLogic
{
    // How the keys of a property make its value at every tick, apart from the
    // game and the UI, so the tests in tests/actors-tests build it on their own. Keys are sorted by tick, no two at
    // one tick. A key's interpolation (Types::KeyInterpolation) is how its value goes on to the next key's; its ease
    // out slows the start of the way and the next key's ease in its end. Angles (the campath's pitch, yaw and roll)
    // are unwrapped first: each key's is taken within 180 degrees of the key's before it, so the camera turns the
    // short way round (the free camera's yaw is never wrapped, the player's view is).

    // whether a value of a type is an angle in degrees
    bool IsAngle(Types::KeyframeValueType type, std::uint32_t index);

    // Angles, each moved by whole turns to within 180 degrees of the one before it
    void Unwrap(std::span<float> degrees);

    // A camera's angles, each moved by whole turns to within 180 degrees of the reference's: how a node takes the
    // camera's, from the path's angles where it is put, so the camera turns the short way round to it
    glm::vec3 NearestTurns(glm::vec3 angles, const glm::vec3& reference);

    // A campath's nodes (in time's order) from a file of before angles were kept as they are: each node's angles
    // unwrapped against the node's before, as the curves took them then
    void KeepShortTurns(std::span<Types::Keyframe> keys);

    // One value (index) of each key, as it is kept: what the curves go through. (A node's angles are kept as they
    // are set, so one set a whole turn on from the node before it turns the camera that turn.)
    std::vector<float> GetValues(std::span<const Types::Keyframe> keys, std::uint32_t index, bool angle);

    // A fraction of the way from a key to the next (0 to 1) as the first key's ease out and the next key's ease in
    // make it: the same without them; with 1 it leaves (arrives) at rest; an end without an ease is left unbent, so
    // the key there shows no more than the curve has it. It never goes back.
    double Ease(double fraction, float easeOut, float easeIn);
    // the fraction that Ease makes this one of
    double Uneased(double eased, float easeOut, float easeIn);

    // Whether keys are the campath's nodes. A camera's X, Y, Z and angles are separate curves, and a curve that stops
    // at a key (as the Look's Smooth does, so a value doesn't overshoot) shows in the picture as the camera braking on
    // one axis at a node, and a curve at rest at the first and last key as the whole move slowing to a stop. So the
    // campath's Auto and Smooth pass through every node and both ends, and only its eases slow it.
    bool IsPath(std::span<const Types::Keyframe> keys);
    // off for the harness's comparisons: the campath's nodes going as the Look's keys do, and the eases' first shape,
    // as they all were before the campath had its own curves
    void SetPathCurves(bool on);

    // How fast a key's value changes under Smooth, per tick: the slope of the parabola through the keys before and
    // after it, but 0 at the first and last key and where the values turn (so the curve doesn't overshoot them), and
    // no more than three times the slope on either side (so it doesn't between them either)
    double GetSmoothSlope(std::span<const Types::Keyframe> keys, std::span<const float> values, std::size_t key);
    // The same for the campath's nodes: the slope of the parabola through the nodes before and after it, with no stop
    // and no limit; at the first and last node, the slope at which the curve arrives there unbent (its second
    // derivative 0); two nodes, the straight line between them
    double GetPathSlope(std::span<const Types::Keyframe> keys, std::span<const float> values, std::size_t key);

    // The interpolation keys had before each had its own ("Auto"), as KeyframeManager had it: linear, and a cubic
    // spline through all of them (Numerical Recipes, with flat ends). Not at rest, the spline's ends are unbent instead
    // (a natural spline, the campath's Auto from two nodes: two make a straight line).
    float InterpolateLinear(std::span<const float> ticks, std::span<const float> values, float tick);
    float InterpolateCubicSpline(std::span<const float> ticks, std::span<const float> values, float tick,
                                 bool atRest = true);

    // One value of the keys at a tick: the first key's before it, the last key's after it. Unwrapped when it is an
    // angle. Without the eases when not eased (the campath at constant speed eases only its ends).
    float Evaluate(std::span<const Types::Keyframe> keys, std::uint32_t index, bool angle, double tick,
                   bool eased = true);
    // the same with the values (GetValues) worked out already; with the value's index, the keys' Bezier handles too
    float Evaluate(std::span<const Types::Keyframe> keys, std::span<const float> values, double tick,
                   bool eased = true, std::int32_t index = -1);

    // A key's handle as the curve has it (Types::Keyframe::Handle): its own when set, else a third of the way at the
    // slope its interpolation gives it there (value per tick)
    struct HandleShape
    {
        double slope = 0.0;
        double influence = 1.0 / 3.0;
    };
    HandleShape GetHandle(std::span<const Types::Keyframe> keys, std::span<const float> values, std::size_t key,
                          std::uint32_t index, bool arriving);
    // the stretch from a key to the next one is a Bezier curve (a handle of either is set)
    bool IsBezier(std::span<const Types::Keyframe> keys, std::size_t key);

    // After Effects' keyframe assistants on a key (each value's handle): Easy Ease (in and out at rest, a third of
    // the way), Ease In or Ease Out alone, and the handles taken off (the key's interpolation again)
    void EasyEase(Types::Keyframe& key, bool in, bool out);
    void ClearHandles(Types::Keyframe& key);
    // Every value of the keys at a tick
    Types::KeyframeValue Evaluate(Types::KeyframeValueType type, std::span<const Types::Keyframe> keys, double tick,
                                  bool eased = true);

    // The interpolation the first key of a property's track gets: Auto for the campath's nodes (one curve through all
    // of them, as IWXMVM moved the camera), Hold for switches, Smooth for the other properties
    Types::KeyInterpolation GetDefaultInterpolation(Types::KeyframeablePropertyType type);

    // The interpolation all the keys have, none when they differ or there are none (the Camera tab's Interpolation row
    // is the campath's)
    std::optional<Types::KeyInterpolation> GetSharedInterpolation(std::span<const Types::Keyframe> keys);

    // How a camera moved over frames, from where it was at each: the harness measures the
    // dolly as the game drew it with it, the tests the campath's curves. Frames at the tick of the one before are left
    // out.
    struct PathSample
    {
        double tick = 0.0;
        glm::vec3 position{0.0f};
    };
    struct PathProfile
    {
        std::size_t frames = 0;  // the samples it was made from
        // the speed from each frame to the next, units per second: the least and the most, the first and the last
        double least = 0.0, most = 0.0, first = 0.0, last = 0.0;
        // the biggest change of acceleration (units per second squared) from one frame to the next, and where; a curve
        // whose acceleration jumps at a node (the Look's Smooth on a camera) shows there
        double accelerationStep = 0.0, accelerationStepTick = 0.0;
        // the biggest turn of the direction of travel from one frame to the next, in degrees, and where; a corner shows
        // as one big turn
        double turn = 0.0, turnTick = 0.0;
    };
    PathProfile MakeProfile(std::span<const PathSample> samples);

    // The interpolation of a key added at a tick: the key's before it (after it, when it is the first), so a key
    // added to an older file's campath doesn't change how the rest of it goes; the property's default on a track
    // without keys, and always Hold for a switch
    Types::KeyInterpolation GetNewKeyInterpolation(std::span<const Types::Keyframe> keys, std::uint32_t tick,
                                                   Types::KeyframeablePropertyType type);

    // Whether a property's keys hold their value until the next key, with no other interpolation or eases: a switch
    // (filmtweaks and depth of field on, invert, a ReShade effect's on or a checkbox of its), whose keys are 1 (on) or
    // 0 (off), or a ReShade list's whole number (Components::RuntimeProperties::Steps)
    bool IsStepped(Types::KeyframeablePropertyType type);
    // a switch's value as keys hold it: on (1) from a half up, else off (0)
    float GetStepValue(float value);
    // a stepped property's value as keys hold it: a switch's on or off, a list's nearest whole number
    float GetStepValue(Types::KeyframeablePropertyType type, float value);
    // A key as its property can have it: a stepped property's Hold, without eases, with its step value; others as they
    // are
    Types::Keyframe Normalize(Types::Keyframe key, Types::KeyframeablePropertyType type);

    // The numbered cameras (the Camera tab's): each has its own campath, and cuts (the Camera Cut property's keys, a
    // camera's number each, held until the next) say which one the dolly camera plays when
    constexpr int MAX_CAMERAS = 8;
    // The camera (0-based) the cuts have playing at a tick: the first until the first cut, then each cut's until the
    // next. A cut to a camera there isn't (count cameras) plays the last. No cuts: the first.
    int GetCutCamera(std::span<const Types::Keyframe> cuts, std::uint32_t tick, int count);
    // The cuts once the camera at index (0-based) is deleted: the cuts to it go, and those to the cameras after it
    // are to the camera before, which they are now
    std::vector<Types::Keyframe> CutsWithoutCamera(std::span<const Types::Keyframe> cuts, int index);

    // The numbered cameras' nodes. The edited camera's are not in its slot: they are `live`, where the caller keeps
    // the campath's keys (every edit of nodes goes through them), with whether it is at constant speed; a switch swaps
    // them with the next camera's, so none are ever in two places, and one undo of it puts everything as it was. A
    // slot of the edited camera holds no nodes.
    struct CameraSlot
    {
        std::vector<Types::Keyframe> nodes;
        bool constantSpeed = false;
        // what the user called it, empty for "Camera 2" (a name stays with its slot: it isn't swapped with the nodes)
        std::string name;
    };
    // all the cameras as they were, for a step of the undo history to put back (the edited one's slot has its nodes in)
    struct CameraSetup
    {
        std::vector<CameraSlot> slots;
        int edited = 0;
        std::vector<Types::Keyframe> cuts;
        bool followCuts = true;
    };
    // The most a camera's name has (bytes of UTF-8)
    constexpr std::size_t MAX_CAMERA_NAME_LENGTH = 40;
    // A name as a camera can have it: valid UTF-8 (what isn't is dropped), the controls of it turned to spaces, the
    // spaces around it gone and the rest cut at the most there is (never in the middle of a character)
    std::string CleanCameraName(std::string_view name);

    class CameraBank
    {
       public:
        int GetCount() const
        {
            return static_cast<int>(slots.size());
        }
        int GetEdited() const
        {
            return edited;
        }
        bool AreCutsFollowed() const
        {
            return followCuts;
        }
        void SetCutsFollowed(bool on)
        {
            followCuts = on;
        }

        // A camera's name as it is shown: the user's, else "Camera 2" (its number, from 1)
        std::string GetName(int index) const;
        // what the user called it, empty if they haven't
        const std::string& GetCustomName(int index) const;
        bool HasCustomNames() const;
        // false when it is the name it has already (a name is cleaned first; empty is the default)
        bool SetName(int index, std::string_view name);

        // the nodes of a camera: live for the edited one
        const std::vector<Types::Keyframe>& GetNodes(int index, const std::vector<Types::Keyframe>& live) const;
        std::vector<Types::Keyframe>& GetNodes(int index, std::vector<Types::Keyframe>& live);
        bool IsConstantSpeed(int index, bool liveConstantSpeed) const;
        void SetConstantSpeed(int index, bool on, bool& liveConstantSpeed);

        // the edited camera, switched to (false for none, or the one edited)
        bool Switch(int index, std::vector<Types::Keyframe>& live, bool& constantSpeed);
        // a new empty camera, edited from now on (false at MAX_CAMERAS)
        bool Add(std::vector<Types::Keyframe>& live, bool& constantSpeed);
        // deletes a camera, and the cuts to it; the edited camera stays, or the next (the one before at the end) if it
        // was deleted. false for the only camera or none.
        bool Remove(int index, std::vector<Types::Keyframe>& live, bool& constantSpeed,
                    std::vector<Types::Keyframe>& cuts);
        // at least this many cameras (as a file has them)
        void Ensure(int count);

        CameraSetup Capture(const std::vector<Types::Keyframe>& live, bool constantSpeed,
                            const std::vector<Types::Keyframe>& cuts) const;
        void Restore(CameraSetup setup, std::vector<Types::Keyframe>& live, bool& constantSpeed,
                     std::vector<Types::Keyframe>& cuts);

        // the camera the cuts have playing at a tick: the edited one's when they aren't followed or there are none
        int GetPlaying(std::span<const Types::Keyframe> cuts, std::uint32_t tick) const;
        // the nodes of the camera playing at a tick, and its constant speed
        struct Playing
        {
            std::vector<Types::Keyframe> nodes;
            bool constantSpeed = false;
        };
        Playing GetPlayingNodes(std::span<const Types::Keyframe> cuts, std::uint32_t tick,
                                const std::vector<Types::Keyframe>& live, bool liveConstantSpeed) const;

       private:
        std::vector<CameraSlot> slots = std::vector<CameraSlot>(1);
        int edited = 0;
        bool followCuts = true;
    };

    // Auto Ease: the campath eases out of its first node and into its last by the amounts
    // given (0 to 1), on the sides of nodes that follow it (Keyframe::autoEaseIn, autoEaseOut); their other sides that
    // follow it have none, so a node that is no longer an end lets its ease go and the new end takes it. With all nodes
    // (6.5) every stretch between two nodes eases out of the one by the start's amount and into the other by the end's:
    // only the first node's ease in and the last's ease out, which lead nowhere, have none. Eases of the nodes' own are
    // left as they are. Nodes sorted by tick. Returns whether an ease changed.
    bool ApplyAutoEase(std::span<Types::Keyframe> nodes, float start, float end,
                       Types::AutoEaseNodes which = Types::AutoEaseNodes::FirstAndLast);
    // a node's ease changed by hand (from how it was before) is its own: that side no longer follows Auto Ease
    void KeepChangedEases(const Types::Keyframe& before, Types::Keyframe& after);

    // A campath at constant speed: the camera goes along the path its nodes make at one speed, from the first node's
    // tick to the last's, slowed only by the first node's ease out and the last node's ease in; what the nodes say
    // about the camera's angles and field of view comes with the place on the path they were at. Worked out once for
    // the nodes, from samples of the path.
    struct Retiming
    {
        double start = 0.0;
        double end = 0.0;
        std::vector<double> ticks;    // ticks of the path as its nodes time it, from start to end
        std::vector<double> lengths;  // how far along the path each is
        float easeOut = 0.0f;
        float easeIn = 0.0f;

        double GetLength() const;
    };
    // (nodes of the campath: CameraData)
    Retiming MakeRetiming(std::span<const Types::Keyframe> nodes, std::size_t samplesPerNode = 128);
    // the tick of the path, as its nodes time it, the camera is at at a tick
    double Retime(const Retiming& retiming, double tick);
    // when the camera is at a tick of the path (a node's), at constant speed
    double GetPassingTick(const Retiming& retiming, double pathTick);
    // Every value of the campath's nodes at a tick, at constant speed
    Types::KeyframeValue EvaluateRetimed(const Retiming& retiming, std::span<const Types::Keyframe> nodes, double tick);

    // One drag of a gizmo on a key, however many frames it takes: the key as it was when an axis was grabbed, given
    // back as the drag ends, so the drag is one step to undo. Each frame says which key is
    // held, as it was before that frame's gizmo moved it (the frame that grabs an axis can already turn it); none, or
    // another key, ends the drag.
    class KeyDrag
    {
       public:
        struct Taken
        {
            std::int32_t id;
            Types::KeyframeValue before;
        };
        // what the drag that ended this frame took
        std::optional<Taken> Frame(const Types::Keyframe* held);

       private:
        std::optional<Taken> taken;
    };

    // whether two values of a node have the camera in one place, looking the same way (a gizmo turns a node through a
    // quaternion, so a turn of nothing can come back as other angles: yaw 200 as -160)
    bool IsSameCamera(const Types::CameraData& a, const Types::CameraData& b);
    // what a drag did to a node, for its step's name
    std::string_view GetNodeDragVerb(const Types::CameraData& before, const Types::CameraData& after);
}  // namespace IWXMVM::KeyframeLogic
