#pragma once

// ============================================================================
// A Warcraft III PopcornFX effect as the CORN → StarCraft II crossing reads it
// (WC3_CORN_TO_SC2_DESIGN.md §3.1, §14.5): the `.pkb` decompiled and resolved
// by CornSyrup Lib, its layer graph pruned to what the root reaches, each
// layer's renderers, samplers and programs (as DAGs), and its attributes
// folded to the constants the game leaves them at.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <array>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::corn_read {

enum class NodeOp : u8 {
    Const,
    Vector,
    External,
    Swizzle,
    Convert,
    Reinterpret,
    Construct,
    Binary,
    Unary,
    Select,
    Math,
    Call,
    Unknown,
};

/// One node of a resolved program: a value, typed, with its arguments as
/// node ids of the same program.
struct DagNode {
    i32 id = -1;
    NodeOp op = NodeOp::Unknown;
    std::string type;  ///< "f32", "f32x3", "i32x2", "bool", "orientation", ...
    u8 width = 1;      ///< Lanes of `type`; an orientation and a quaternion are 4.
    bool integral = false;
    /// A constant's value (lane 0) or a vector's lanes. Infinity reads as
    /// infinity although the format gives only its bits (trap 2).
    std::array<f64, 4> value{};
    /// An external's, a math function's or a call's name. A call's receiver is
    /// split off into `object` whichever way the format spelt it (trap 3).
    std::string name;
    std::string object;
    std::string oper;  ///< A binary or unary operator.
    std::string lanes; ///< A swizzle's lanes: x y z w, 0 or 1 each.
    std::vector<i32> args;
};

enum class StmtOp : u8 { Store, Let, Eval };

struct Stmt {
    StmtOp op = StmtOp::Eval;
    std::string target; ///< A store's field.
    i32 value = -1;
};

struct External {
    std::string is; ///< field, intrinsic, sampler, scene, event, attribute, spatial
    std::string name;
    std::string type;
};

struct Program {
    std::string stage; ///< init or evolve
    std::vector<DagNode> nodes;
    std::vector<Stmt> stmts;
    std::vector<External> externals;

    /// The node with id @p id, or null.
    const DagNode* Node(i32 id) const;
    /// The node a store to @p target writes, the last one when there are several.
    i32 StoreOf(std::string_view target) const;
};

struct Curve {
    std::vector<f32> times;
    std::vector<f32> values;   ///< `components` per key.
    std::vector<f32> tangents; ///< Per key: `components` in, then `components` out.
    u8 components = 1;
    u32 interpolator = 0;
    bool looped = false;
    bool probability = false;

    /// The curve at @p x, lanes past `components` zero, as the runtime samples
    /// it: cubic Hermite wherever the tangents are all there, else linear,
    /// clamped at the ends.
    std::array<f32, 4> Sample(f32 x) const;
};

enum class ShapeType : u32 { Box = 0, Sphere, ComplexEllipsoid, Cylinder, Capsule, Cone, Mesh };
enum class Dimensionality : u32 { Vertex = 1, Surface = 2, Volume = 3 };

/// A shape sampler in the runtime's frame: the position is (x, −z, y) of the
/// file's Y-up value and the Euler angles are radians (trap 5); a sampler
/// that names no dimensionality samples the surface (trap 6).
struct Shape {
    ShapeType type = ShapeType::Box;
    Dimensionality dimensionality = Dimensionality::Surface;
    std::array<f32, 3> box{0.5f, 0.5f, 0.5f};
    f32 radius = 1.0f;
    f32 innerRadius = 0.0f;
    f32 height = 0.0f;
    bool hemisphere = false;
    std::array<f32, 3> position{};
    std::array<f32, 3> euler{};
    std::array<f32, 3> scale{1.0f, 1.0f, 1.0f};
    std::string mesh;
};

enum class SamplerKind : u8 { Unknown, Curve, Shape, EventStream, Turbulence, Texture, Spectrum };

struct Sampler {
    std::string name; ///< As the layer's programs address it (`Sampler2`).
    std::string cls;  ///< The data object's class.
    SamplerKind kind = SamplerKind::Unknown;
    Curve curve;
    Shape shape;
    std::vector<f32> eventTimes;
    /// Every numeric field of the data object, by name, for the kinds read no
    /// further here (turbulence, spectrum, texture).
    std::vector<std::pair<std::string, std::vector<f64>>> numbers;
    std::vector<std::pair<std::string, std::string>> strings;

    /// A numeric field's first value, or @p fallback.
    f64 Number(std::string_view field, f64 fallback) const;
};

enum class RendererClass : u32 { Billboard = 0, Ribbon = 1, Mesh = 2, Light = 3 };
enum class Blend : u8 { Add = 0, NoAlphaAdd = 1, Blend = 2, BlendAdd = 3, Opaque = 4, AlphaKey = 5 };

struct RendererInput {
    u32 semantic = 0;
    u32 indexInStorage = 0;
    std::string field; ///< The layer field at `indexInStorage`.
    std::string additional;
};

/// `RendererInput::semantic`, as cornflakes binds a renderer's inputs
/// (`pool_extractor.cpp`). An input with a name of its own (`additional`:
/// Color, TextureID, ...) is bound by that name, whatever its semantic.
constexpr u32 kInputPosition = 0;
constexpr u32 kInputSize = 1;
constexpr u32 kInputAxis0 = 4;
constexpr u32 kInputAxis1 = 5;
constexpr u32 kInputRotation = 6;
/// `EnableSize2D`'s two extents, bound in place of the size: the quad's
/// width and height scales (`SBillboard_BillboardingRequest::Setup`).
constexpr u32 kInputSize2 = 7;
/// Bound as Axis0 too.
constexpr u32 kInputAxis0Alt = 8;

/// `Renderer::billboardMode`, as cornflakes numbers them (`BillboardMode`).
constexpr u32 kBillboardScreenAligned = 0;
constexpr u32 kBillboardViewposAligned = 1;
constexpr u32 kBillboardAxisQuad = 2;
constexpr u32 kBillboardAxisSpheroid = 3;
constexpr u32 kBillboardAxisCapsule = 4;
constexpr u32 kBillboardPlaneAligned = 5;

struct RendererProperty {
    std::string name;
    std::array<u32, 4> bits{};
    std::string text;
    bool hasBits = false;

    f32 AsFloat(u32 lane = 0) const;
    bool On() const {
        return bits[0] != 0;
    }
};

struct Renderer {
    RendererClass cls = RendererClass::Billboard;
    std::string featureSet;
    i32 drawOrder = 0;
    std::vector<RendererProperty> properties;
    std::vector<RendererInput> inputs;

    // What the properties say, read as the cornflakes binder reads them.
    bool enabled = true;
    Blend blend = Blend::Opaque;
    bool distortion = false;
    u32 billboardMode = 0;
    bool atlas = false;
    u32 atlasX = 0;
    u32 atlasY = 0;
    bool softParticles = false;
    f32 softDistance = 0.0f;
    bool size2d = false;
    bool lit = false;
    /// A quad or capsule reads its texture's V the other way: the game's
    /// billboarder flips V alone, where both flip bits are set (FlipUVs sets
    /// both).
    bool flipV = false;
    std::string diffuse;

    const RendererProperty* Property(std::string_view name) const;
    /// The layer field bound to input @p semantic's slot, by the name of the
    /// field the renderer reads (`Position`, `Color`, ...), or empty.
    const RendererInput* InputForField(std::string_view field) const;
};

struct Field {
    std::string name;
    u32 type = 0;
    u32 storage = 0;
    u32 flags = 0;
    i32 constantSlot = -1;
};

struct EventDecl {
    std::string name;
    u32 flags = 0;
    /// Its payload's elements by name, in `appendPayload`'s index order.
    std::vector<std::string> payload;
};

struct Layer {
    std::string name;   ///< The program's layer name (`L3`).
    u32 slot = 0;       ///< Its index among the graph's layer slots.
    bool live = false;  ///< Reached from the root.
    i32 depth = -1;     ///< Event hops from the root; -1 when dead.
    bool needsEvolveOnDeath = false;
    std::vector<i32> parentEvents; ///< Event slots that spawn it.
    std::vector<i32> events;       ///< Event slots it emits.
    std::vector<Field> fields;
    std::vector<Sampler> samplers;
    std::vector<Renderer> renderers;
    std::vector<EventDecl> eventDecls;
    /// The payload its spawner hands it, by name, in `extractPayloadElement`'s
    /// index order.
    std::vector<std::string> rootPayload;
    std::optional<Program> init;
    std::optional<Program> evolve;

    /// Live, with a renderer that draws.
    bool Drawn() const;
    const Sampler* FindSampler(std::string_view name) const;
};

struct EventSlot {
    std::string name;
    i32 parentLayer = 0; ///< -1: the root's spawn.
    std::vector<i32> targets;
};

struct EntrySlot {
    std::string name;
    i32 eventSlot = 0;
};

/// An attribute the effect declares, its value folded by §14.5: a missing
/// default is 0, the clamp applies only where HasMin / HasMax is set, and a
/// coordinate (semantic 1) is turned out of the authored Y-up frame.
struct Attribute {
    std::string name; ///< Without the `__a_` the programs address it by.
    std::array<f32, 4> value{};
    u32 semantic = 0;
    bool hasMin = false;
    bool hasMax = false;
    std::array<f32, 4> min{};
    std::array<f32, 4> max{};
};

struct EffectModel {
    u64 hash = 0;
    std::string engine; ///< The header's engine version.
    std::vector<Layer> layers; ///< In graph slot order.
    std::vector<EventSlot> eventSlots;
    std::vector<EntrySlot> entries;
    std::vector<Attribute> attributes;
    /// The parse tree's JSON, kept for readers of authored library calls.
    std::string ast;
    /// What the reader noticed and worked around, one line each.
    std::vector<std::string> notes;

    const Attribute* FindAttribute(std::string_view name) const;
    const Layer* FindLayer(std::string_view name) const;
};

struct ReadResult {
    std::shared_ptr<const EffectModel> model;
    std::string error;
};

/// Reads a `.pkb`. A result is cached by the hash of @p pkb, so a second read
/// of the same bytes is free. Thread-safe.
ReadResult ReadEffect(std::span<const u8> pkb);

/// The same, from an already resolved effect's JSON (and, optionally, its
/// parse tree), uncached: what the tests and the census use on CornSyrup's
/// own output.
ReadResult ReadResolved(std::string_view resolvedJson, std::string ast = {});

/// The value an attribute named @p name (no `__a_`) holds for the game: the
/// folded declaration, or nothing when the effect does not declare it.
std::optional<std::array<f32, 4>> AttributeValue(const EffectModel& model, std::string_view name);

/// The ten attributes `CornEffectsEmitter::PushAttributes` writes.
std::span<const std::string_view> GameWrittenAttributes();

} // namespace whiteout::flakes::corn_read
