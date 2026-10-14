#pragma once

// ============================================================================
// A FaceFX actor archive (`.facefx` / `.facefx_ingame`), the whole file: read
// to its last byte, and written back the way Warcraft III 3.0's FaceFX SDK
// saves one (FACEFX_ACTOR_FORMAT.md). Every actor the game ships comes back
// byte for byte; `tools/facefx_oracle/` is the reference these were ported
// from.
//
// `ReadFaceFxActor` (facefx_actor.h) stays the bone-list reader: it takes
// older bone-list layouts this one refuses, and the bones are all a model's
// binding needs.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <array>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::io {

/// FaceFX axes: a model vector (x, y, z) is the FaceFX (z, x, y). Rotation is
/// (w, x, y, z).
struct FaceFxTransform {
    std::array<f32, 3> pos{0, 0, 0};
    std::array<f32, 4> rot{1, 0, 0, 0};
    std::array<f32, 3> scale{1, 1, 1};
};

/// One bone pose: the deltas the bone takes at graph node @ref node's full
/// value. The rotation is `q - (1, 0, 0, 0)`, so all zeros turns nothing.
struct FaceFxBoneLink {
    u32 node = 0;
    FaceFxTransform delta;
};

/// An entry of the master bone list: the only place an actor names a bone.
struct FaceFxBone {
    i32 weightNode = -1; ///< The graph node whose value weighs the bone; -1 for 1.
    std::string name;
    FaceFxTransform bind;     ///< The rest, in the model parent's bind frame.
    FaceFxTransform weighted; ///< The SDK's copy of it.
    f32 weight = 1.0f;
    std::vector<FaceFxBoneLink> links;
};

struct FaceFxGraphLink {
    u32 input = 0;
    f32 pad = 0.0f;
    i32 function = 0;
    std::vector<f32> params;
};

struct FaceFxGraphNode {
    /// 0 combiner, 1 delta, 2 current time, 3 generic target, 4 bone pose, 5
    /// and 8 morph target, 6 and 7 material parameter, 9 bone weight, 10
    /// attribute.
    i32 type = 0;
    f32 min = 0.0f, invMin = 1.0f, max = 1.0f, invMax = 1.0f;
    i32 inputOp = 0;
    std::vector<FaceFxGraphLink> links;
};

struct FaceFxUserProperty {
    std::string name;
    i32 type = 0;
    i32 intValue = 0;
    f32 floatValue = 0.0f;
    std::vector<std::string> choices;
};

struct FaceFxBitset {
    u32 bits = 0;
    std::vector<u32> words; ///< ceil(bits / 32) of them.
};

/// The compiled face graph. Its node table is rebuilt on write, not kept.
struct FaceFxGraph {
    std::vector<FaceFxGraphNode> nodes;
    std::vector<std::string> names; ///< One per node.
    std::vector<std::vector<FaceFxUserProperty>> userProps;
    FaceFxBitset alwaysOn;
    std::vector<FaceFxBitset> pvs;
    std::vector<f32> defaults;
    bool flag = false;
};

// ---- Animations: seven shipped actors carry one, the same leftover sample ----

struct FaceFxCurve {
    std::string name;
    std::vector<std::array<f32, 4>> keys; ///< time, value, slope in, slope out
};

struct FaceFxEvent {
    std::string a, b;
    std::array<f32, 5> f{};
    bool flag = false;
    std::string c;
    u32 u0 = 0, u1 = 0;
    i64 id = 0;
    u32 u2 = 0;
};

struct FaceFxEventList {
    std::vector<FaceFxEvent> events;
    std::vector<f32> times;
    std::vector<FaceFxEvent> more;
    std::vector<std::string> names;
};

struct FaceFxChildEvent {
    u32 u = 0;
    std::string a, b;
    std::array<std::array<f32, 2>, 5> ranges{};
    std::string c;
    u8 byte = 0;
    f32 f = 0.0f;
    std::array<std::array<f32, 2>, 3> ranges2{};
};

struct FaceFxChildEventGroup {
    std::vector<FaceFxChildEvent> events;
    std::vector<f32> weights;
};

struct FaceFxEventTemplate {
    std::vector<FaceFxChildEventGroup> groups;
    i64 id = 0;
    u32 next = 0;
};

struct FaceFxPhoneme {
    i32 phoneme = 0;
    f32 start = 0.0f, end = 0.0f;
    i32 x = 0;
};

struct FaceFxWord {
    std::u16string text;
    u32 first = 0, last = 0;
};

struct FaceFxPhonWordList {
    std::vector<FaceFxPhoneme> phonemes;
    std::vector<FaceFxWord> words;
    f32 f = 0.0f;
};

struct FaceFxPreviewSettings {
    i32 i = 0;
    std::string s;
    std::array<f32, 4> f{};
    bool flag = false;
};

struct FaceFxEditorData {
    std::string s0, s1;
    std::u16string w;
    struct Owner {
        std::string name;
        bool flag = false;
    };
    std::vector<Owner> owners;
    std::array<std::string, 5> strings;
    FaceFxEventTemplate eventTemplate;
    FaceFxEventList events;
    std::string blob;
    FaceFxPreviewSettings preview;
    i32 i = 0;
};

struct FaceFxAnim {
    std::string name;
    std::vector<FaceFxCurve> curves;
    std::string audioPath;
    std::string s1;
    u32 u = 0;
    FaceFxEventList events;
    FaceFxEventTemplate eventTemplate;
    FaceFxPhonWordList words;
    std::optional<FaceFxEditorData> editor;
    std::array<f32, 5> times{}; ///< start, end, ...
};

/// Nested groups are refused on read: no shipped actor has one.
struct FaceFxAnimGroup {
    std::string name;
    std::vector<FaceFxAnim> anims;
};

struct FaceFxPhonemeMap {
    struct Entry {
        i32 phoneme = 0;
        std::string target; ///< A graph node's name.
        f32 amount = 0.0f;
    };
    struct Target {
        std::string name;
        i32 value = 0;
    };
    std::vector<Entry> map;
    std::vector<Target> targets;
};

/// What the game's own SDK writes into a header (`FxArchive::_openWrite`).
struct FaceFxArchiveHeader {
    u32 sdk = 2180;
    u32 format = 13;
    std::string licensee{"Blizzard Entertainment\0", 23};
    std::string project{"Lightbringer (working title)\0", 29};
    u32 licenseeVersion = 1000;
};

struct FaceFxArchive {
    FaceFxArchiveHeader header;
    std::string name;
    bool published = true;
    std::vector<FaceFxBone> bones;
    FaceFxGraph graph;
    FaceFxAnimGroup defaultGroup;
    std::vector<FaceFxAnimGroup> groups;
    FaceFxPhonemeMap phonemes;
    std::string userData;
};

/// The whole archive, or nothing, with why in @p error: anything but a
/// little-endian SDK archive of file format 13 at the class versions the game
/// writes, a byte past the actor, or object ids out of the order a writer
/// hands them out in. What reads is what @ref WriteFaceFxArchive writes back.
std::optional<FaceFxArchive> ReadFaceFxArchive(std::span<const u8> bytes, std::string* error = nullptr);

/// The SDK's two-pass save: the directory gathered from a pass that writes
/// nothing, then the header, the directory and the actor.
std::vector<u8> WriteFaceFxArchive(const FaceFxArchive& archive);

} // namespace whiteout::flakes::io
