#include "corn_read.h"

#include <whiteout/models/gltf/json.h>

#include <cornsyrup.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>
#include <unordered_map>

namespace whiteout::flakes::corn_read {

namespace {

namespace json = ::whiteout::models::gltf::json;

constexpr std::string_view kGameWritten[] = {
    "Game.LifespanMultiplier", "Game.EmissionRateMultiplier", "Game.SpeedMultiplier", "Game.ColorMultiplier",
    "Game.TeamColor",          "Game.TargetPosition",         "Game.Scale",           "Weather.TileCenter",
    "Weather.Size",            "Weather.EmissionRate",
};

u64 Fnv1a(std::span<const u8> bytes) {
    u64 h = 1469598103934665603ull;
    for (const u8 b : bytes) {
        h ^= b;
        h *= 1099511628211ull;
    }
    return h;
}

std::string LastError() {
    std::string reason(cornsyrup_last_error(nullptr, 0) + 1, '\0');
    reason.resize(cornsyrup_last_error(reason.data(), reason.size()));
    return reason;
}

/// One object of the resolved effect: its class and its fields by name.
struct Obj {
    std::string cls;
    const json::Value* fields = nullptr;

    const json::Value* Field(std::string_view name) const {
        if (fields == nullptr)
            return nullptr;
        for (std::size_t i = 0; i < fields->size(); ++i) {
            const json::Value& f = fields->at(i);
            if (f.stringOf("name") == name)
                return f.find("value");
        }
        return nullptr;
    }
    // The format leaves out a field at its zero (D§14.5 rule 1); the callers
    // that know a class default pass it.
    f64 Number(std::string_view name, f64 fallback = 0.0) const {
        const json::Value* v = Field(name);
        if (v == nullptr)
            return fallback;
        if (v->isArray())
            return v->size() > 0 ? v->at(0).asNumber(fallback) : fallback;
        if (v->isBool())
            return v->asBool() ? 1.0 : 0.0;
        return v->asNumber(fallback);
    }
    bool Bool(std::string_view name, bool fallback = false) const {
        const json::Value* v = Field(name);
        return v == nullptr ? fallback : (v->isBool() ? v->asBool() : v->asNumber() != 0.0);
    }
    std::string String(std::string_view name) const {
        const json::Value* v = Field(name);
        if (v == nullptr)
            return {};
        if (v->isString())
            return v->asString();
        // string_localized: [{key, value}, ...]; the first is the authored one.
        if (v->isArray() && v->size() > 0)
            return v->at(0).stringOf("value");
        return {};
    }
    std::vector<std::string> Links(std::string_view name) const {
        std::vector<std::string> out;
        const json::Value* v = Field(name);
        if (v == nullptr)
            return out;
        if (v->isString()) {
            out.push_back(v->asString());
            return out;
        }
        for (std::size_t i = 0; i < v->size(); ++i)
            out.push_back(v->at(i).isString() ? v->at(i).asString() : std::string{});
        return out;
    }
    std::vector<f64> Numbers(std::string_view name) const {
        std::vector<f64> out;
        const json::Value* v = Field(name);
        if (v == nullptr)
            return out;
        if (!v->isArray()) {
            out.push_back(v->isBool() ? (v->asBool() ? 1.0 : 0.0) : v->asNumber());
            return out;
        }
        for (std::size_t i = 0; i < v->size(); ++i) {
            const json::Value& e = v->at(i);
            if (e.isArray())
                for (std::size_t k = 0; k < e.size(); ++k)
                    out.push_back(e.at(k).asNumber());
            else
                out.push_back(e.asNumber());
        }
        return out;
    }
    std::vector<f32> Floats(std::string_view name) const {
        std::vector<f32> out;
        for (const f64 v : Numbers(name))
            out.push_back(static_cast<f32>(v));
        return out;
    }
    std::array<f32, 3> Float3(std::string_view name, std::array<f32, 3> fallback) const {
        const std::vector<f64> v = Numbers(name);
        if (v.size() < 3)
            return fallback;
        return {static_cast<f32>(v[0]), static_cast<f32>(v[1]), static_cast<f32>(v[2])};
    }
    std::array<f32, 4> Float4(std::string_view name) const {
        std::array<f32, 4> out{};
        const std::vector<f64> v = Numbers(name);
        for (std::size_t i = 0; i < v.size() && i < 4; ++i)
            out[i] = static_cast<f32>(v[i]);
        return out;
    }
};

using Objects = std::unordered_map<std::string, Obj>;

u8 WidthOf(std::string_view type) {
    if (type == "orientation" || type == "quaternion")
        return 4;
    const std::size_t x = type.rfind('x');
    if (x == std::string_view::npos || x + 1 >= type.size())
        return 1;
    const char c = type[x + 1];
    return (c >= '1' && c <= '4') ? static_cast<u8>(c - '0') : 1;
}

bool IntegralType(std::string_view type) {
    return type.rfind("i32", 0) == 0 || type.rfind("u32", 0) == 0 || type.rfind("bool", 0) == 0;
}

f64 BitsToFloat(u32 bits) {
    return static_cast<f64>(std::bit_cast<f32>(bits));
}

NodeOp OpOf(std::string_view op) {
    static const std::pair<std::string_view, NodeOp> kOps[] = {
        {"const", NodeOp::Const},         {"vector", NodeOp::Vector},     {"external", NodeOp::External},
        {"swizzle", NodeOp::Swizzle},     {"convert", NodeOp::Convert},   {"reinterpret", NodeOp::Reinterpret},
        {"construct", NodeOp::Construct}, {"binary", NodeOp::Binary},     {"unary", NodeOp::Unary},
        {"select", NodeOp::Select},       {"math", NodeOp::Math},         {"call", NodeOp::Call},
    };
    for (const auto& [name, value] : kOps)
        if (name == op)
            return value;
    return NodeOp::Unknown;
}

Program ReadProgram(const json::Value& p, std::vector<std::string>& notes) {
    Program out;
    out.stage = p.stringOf("stage");
    const json::Value& externals = p.arrayOf("externals");
    // Receivers a call may name in front of its method (trap 3).
    std::vector<std::string> receivers;
    for (std::size_t i = 0; i < externals.size(); ++i) {
        const json::Value& e = externals.at(i);
        out.externals.push_back({e.stringOf("is"), e.stringOf("name"), e.stringOf("type")});
        const std::string& is = out.externals.back().is;
        if (is == "sampler" || is == "event" || is == "spatial")
            receivers.push_back(out.externals.back().name);
    }
    const json::Value& nodes = p.arrayOf("nodes");
    out.nodes.reserve(nodes.size());
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        const json::Value& n = nodes.at(i);
        DagNode d;
        d.id = static_cast<i32>(n.numberOf("id", -1));
        d.op = OpOf(n.stringOf("op"));
        d.type = n.stringOf("type");
        d.width = WidthOf(d.type);
        d.integral = IntegralType(d.type);
        d.name = n.stringOf("name");
        d.oper = n.stringOf("operator");
        if (const json::Value* obj = n.find("object"); obj != nullptr && obj->isString())
            d.object = obj->asString();
        const json::Value& args = n.arrayOf("args");
        for (std::size_t k = 0; k < args.size(); ++k)
            d.args.push_back(args.at(k).isNumber() ? static_cast<i32>(args.at(k).asNumber()) : -1);
        if (d.op == NodeOp::Const) {
            const json::Value* v = n.find("value");
            if (v != nullptr && v->isNumber())
                d.value[0] = v->asNumber();
            else if (v != nullptr && v->isBool())
                d.value[0] = v->asBool() ? 1.0 : 0.0;
            else if (const json::Value* bits = n.find("bits"); bits != nullptr && bits->isNumber())
                // Trap 2: infinity (and NaN) come as bits alone.
                d.value[0] = d.integral ? bits->asNumber()
                                        : BitsToFloat(static_cast<u32>(static_cast<i64>(bits->asNumber())));
        } else if (d.op == NodeOp::Vector) {
            const json::Value& lanes = n.arrayOf("lanes");
            for (std::size_t k = 0; k < lanes.size() && k < 4; ++k)
                d.value[k] = lanes.at(k).isBool() ? (lanes.at(k).asBool() ? 1.0 : 0.0) : lanes.at(k).asNumber();
        } else if (d.op == NodeOp::Swizzle) {
            d.lanes = n.stringOf("lanes");
        } else if (d.op == NodeOp::Call && d.object.empty()) {
            // Trap 3: `Sampler4.sample` names its receiver; event names hold
            // spaces and dots, so split at the last dot against the receivers.
            const std::size_t dot = d.name.rfind('.');
            if (dot != std::string::npos) {
                const std::string head = d.name.substr(0, dot);
                if (std::find(receivers.begin(), receivers.end(), head) != receivers.end()) {
                    d.object = head;
                    d.name = d.name.substr(dot + 1);
                }
            }
        }
        if (d.op == NodeOp::Unknown)
            notes.push_back("unknown node op '" + n.stringOf("op") + "' in " + p.stringOf("layer") + "." + out.stage);
        out.nodes.push_back(std::move(d));
    }
    const json::Value& stmts = p.arrayOf("stmts");
    for (std::size_t i = 0; i < stmts.size(); ++i) {
        const json::Value& s = stmts.at(i);
        Stmt st;
        const std::string& op = s.stringOf("op");
        st.op = op == "store" ? StmtOp::Store : (op == "let" ? StmtOp::Let : StmtOp::Eval);
        st.target = s.stringOf("target");
        st.value = static_cast<i32>(s.numberOf("value", -1));
        out.stmts.push_back(std::move(st));
    }
    return out;
}

SamplerKind KindOfClass(std::string_view cls) {
    if (cls == "CParticleNodeSamplerData_Curve")
        return SamplerKind::Curve;
    if (cls == "CParticleNodeSamplerData_Shape")
        return SamplerKind::Shape;
    if (cls == "CParticleNodeSamplerData_EventStream")
        return SamplerKind::EventStream;
    if (cls == "CParticleNodeSamplerData_Turbulence" || cls == "CParticleNodeSamplerData_VectorField")
        return SamplerKind::Turbulence;
    if (cls == "CParticleNodeSamplerData_Texture")
        return SamplerKind::Texture;
    if (cls == "CParticleNodeSamplerData_Spectrum")
        return SamplerKind::Spectrum;
    return SamplerKind::Unknown;
}

// The defaults are the cornflakes binder's (`sampler_binder.cpp`), which the
// runtime the reading is checked against applies.
Sampler ReadSampler(const std::string& name, const Obj& data) {
    Sampler s;
    s.name = name;
    s.cls = data.cls;
    s.kind = KindOfClass(data.cls);
    switch (s.kind) {
    case SamplerKind::Curve: {
        Curve& c = s.curve;
        c.times = data.Floats("Times");
        c.values = data.Floats("FloatValues");
        c.tangents = data.Floats("FloatTangents");
        const u32 valueType = static_cast<u32>(data.Number("ValueType"));
        u32 comps = 0;
        if (valueType >= 1 && valueType <= 4)
            comps = valueType;
        else if (!c.times.empty() && c.values.size() / c.times.size() >= 1 && c.values.size() / c.times.size() <= 4)
            comps = static_cast<u32>(c.values.size() / c.times.size());
        c.components = static_cast<u8>(comps > 0 ? comps : 1);
        c.interpolator = static_cast<u32>(data.Number("Interpolator"));
        c.looped = data.Bool("IsLoopedCurve");
        c.probability = data.Bool("IsProbabilityCurve");
        break;
    }
    case SamplerKind::Shape: {
        Shape& sh = s.shape;
        sh.type = static_cast<ShapeType>(static_cast<u32>(data.Number("ShapeType")));
        sh.dimensionality = static_cast<Dimensionality>(static_cast<u32>(data.Number("SampleDimensionality", 2.0)));
        sh.radius = static_cast<f32>(data.Number("Radius", 1.0));
        sh.innerRadius = static_cast<f32>(data.Number("InnerRadius"));
        sh.height = static_cast<f32>(data.Number("Height"));
        sh.hemisphere = data.Bool("Hemisphere");
        sh.box = data.Float3("BoxDimensions", {0.5f, 0.5f, 0.5f});
        const std::array<f32, 3> pos = data.Float3("Position", {0.0f, 0.0f, 0.0f});
        const std::array<f32, 3> euler = data.Float3("EulerOrientation", {0.0f, 0.0f, 0.0f});
        const std::array<f32, 3> scale = data.Float3("NonUniformScale", {1.0f, 1.0f, 1.0f});
        // Trap 5: Y-up in the file, z-up at run time; degrees in the file.
        sh.position = {pos[0], -pos[2], pos[1]};
        constexpr f32 kDegToRad = 0.01745329252f;
        sh.euler = {euler[0] * kDegToRad, euler[1] * kDegToRad, euler[2] * kDegToRad};
        sh.scale = {scale[0], scale[2], scale[1]};
        std::swap(sh.box[1], sh.box[2]);
        sh.mesh = data.String("MeshResource");
        break;
    }
    case SamplerKind::EventStream:
        s.eventTimes = data.Floats("Times");
        break;
    default:
        break;
    }
    if (data.fields != nullptr) {
        for (std::size_t i = 0; i < data.fields->size(); ++i) {
            const json::Value& f = data.fields->at(i);
            const json::Value* v = f.find("value");
            if (v == nullptr)
                continue;
            if (v->isString())
                s.strings.emplace_back(f.stringOf("name"), v->asString());
            else if (v->isNumber() || v->isBool() || (v->isArray() && (v->size() == 0 || v->at(0).isNumber())))
                s.numbers.emplace_back(f.stringOf("name"), data.Numbers(f.stringOf("name")));
        }
    }
    return s;
}

Renderer ReadRenderer(const Obj& r, const Objects& objects, const std::vector<Field>& fields) {
    Renderer out;
    const i64 cls = static_cast<i64>(r.Number("RendererClass"));
    out.cls = (cls >= 0 && cls <= 3) ? static_cast<RendererClass>(cls) : RendererClass::Billboard;
    out.featureSet = r.String("FeatureSetPath");
    out.drawOrder = static_cast<i32>(r.Number("DrawOrder"));
    bool transparent = false;
    bool opaque = false;
    u32 transparentType = 0;
    u32 opaqueType = 0;
    bool flipBoth = false, textureUVs = false, textureFlipU = false, textureFlipV = false;
    for (const std::string& h : r.Links("Properties")) {
        const auto it = objects.find(h);
        if (it == objects.end() || it->second.cls != "CLayerCompileCacheRendererProperty")
            continue;
        const Obj& p = it->second;
        RendererProperty prop;
        prop.name = p.String("PropertyName");
        const std::vector<f64> bits = p.Numbers("PropertyValueNumeric");
        prop.hasBits = !bits.empty();
        for (std::size_t k = 0; k < bits.size() && k < 4; ++k)
            prop.bits[k] = static_cast<u32>(static_cast<i64>(bits[k]));
        prop.text = p.String("PropertyValueStr");
        out.properties.push_back(std::move(prop));
    }
    // Read as `renderer_binder.cpp` reads them.
    for (const RendererProperty& p : out.properties) {
        const std::string& n = p.name;
        if (n == "EnableRendering")
            out.enabled = p.On();
        else if (n == "Transparent")
            transparent = p.On();
        else if (n == "Transparent.Type")
            transparentType = p.bits[0];
        else if (n == "Opaque")
            opaque = p.On();
        else if (n == "Opaque.Type")
            opaqueType = p.bits[0];
        else if (n == "Distortion")
            out.distortion = p.On();
        else if (n == "BillboardingMode")
            out.billboardMode = p.bits[0];
        else if (n == "Atlas")
            out.atlas = p.On();
        else if (n == "Atlas.SubDiv") {
            out.atlasX = p.bits[0];
            out.atlasY = p.bits[1];
        } else if (n == "SoftParticles")
            out.softParticles = p.On();
        else if (n == "SoftParticles.SoftnessDistance")
            out.softDistance = p.AsFloat();
        else if (n == "EnableSize2D")
            out.size2d = p.On();
        else if (n == "Lit")
            out.lit = p.On();
        else if (n == "Diffuse.DiffuseMap")
            out.diffuse = p.text;
        else if (n == "FlipUVs")
            flipBoth = p.On();
        else if (n == "TextureUVs")
            textureUVs = p.On();
        else if (n == "TextureUVs.FlipU")
            textureFlipU = p.On();
        else if (n == "TextureUVs.FlipV")
            textureFlipV = p.On();
    }
    out.flipV = (flipBoth || (textureUVs && textureFlipU)) && (flipBoth || (textureUVs && textureFlipV));
    if (transparent)
        out.blend = transparentType <= static_cast<u32>(Blend::BlendAdd) ? static_cast<Blend>(transparentType)
                                                                          : Blend::Opaque;
    else
        out.blend = (opaque && opaqueType == 1) ? Blend::AlphaKey : Blend::Opaque;
    for (const std::string& h : r.Links("Streams")) {
        const auto it = objects.find(h);
        if (it == objects.end() || it->second.cls != "CLayerCompileCacheRendererParticleInput")
            continue;
        RendererInput in;
        in.semantic = static_cast<u32>(it->second.Number("Semantic"));
        in.indexInStorage = static_cast<u32>(it->second.Number("IndexInStorage"));
        in.additional = it->second.String("AdditionalFieldName");
        if (in.indexInStorage < fields.size())
            in.field = fields[in.indexInStorage].name;
        out.inputs.push_back(std::move(in));
    }
    return out;
}

std::shared_ptr<EffectModel> Build(std::string_view resolvedJson, std::string& error) {
    json::ParseResult parsed = json::Parse(resolvedJson, 256);
    if (!parsed.ok()) {
        error = "resolved effect is not JSON: " + parsed.error;
        return nullptr;
    }
    const json::Value& root = *parsed.value;
    auto model = std::make_shared<EffectModel>();
    model->engine = root.find("header") != nullptr ? root.find("header")->stringOf("engine") : std::string{};

    Objects objects;
    const json::Value& objs = root.arrayOf("objects");
    objects.reserve(objs.size());
    for (std::size_t i = 0; i < objs.size(); ++i) {
        const json::Value& o = objs.at(i);
        objects[o.stringOf("handle")] = Obj{o.stringOf("class"), o.find("fields")};
    }
    const auto obj = [&](const std::string& handle) -> const Obj* {
        const auto it = objects.find(handle);
        return it == objects.end() ? nullptr : &it->second;
    };

    // Attributes, folded (D§14.5 rules 1 and 2).
    for (std::size_t i = 0; i < objs.size(); ++i) {
        const Obj& o = objects[objs.at(i).stringOf("handle")];
        if (o.cls != "CParticleAttributeDeclaration")
            continue;
        Attribute a;
        a.name = o.String("ExportedName");
        a.value = o.Float4("DefaultValueF4");
        a.hasMin = o.Bool("HasMin");
        a.hasMax = o.Bool("HasMax");
        a.min = o.Float4("MinValueF4");
        a.max = o.Float4("MaxValueF4");
        for (int k = 0; k < 4; ++k) {
            if (a.hasMin)
                a.value[k] = std::max(a.value[k], a.min[k]);
            if (a.hasMax)
                a.value[k] = std::min(a.value[k], a.max[k]);
        }
        // Rule 3: a coordinate is authored Y-up, like a shape's position.
        a.semantic = static_cast<u32>(o.Number("Semantic"));
        if (a.semantic == 1)
            a.value = {a.value[0], -a.value[2], a.value[1], a.value[3]};
        model->attributes.push_back(std::move(a));
    }

    // The graph.
    const Obj* graph = nullptr;
    for (const auto& [h, o] : objects)
        if (o.cls == "CLayerGraphCompileCache")
            graph = &o;
    if (graph == nullptr) {
        // An effect with nothing in it (`aidatarget.pkb` of the classic tier).
        model->notes.push_back("no layer graph: the effect is empty");
        return model;
    }
    for (const std::string& h : graph->Links("EventSlots")) {
        EventSlot e;
        if (const Obj* o = obj(h)) {
            e.name = o->String("EventName");
            e.parentLayer = static_cast<i32>(o->Number("ParentLayerSlot"));
            for (const f64 t : o->Numbers("LayerTargets"))
                e.targets.push_back(static_cast<i32>(t));
        }
        model->eventSlots.push_back(std::move(e));
    }
    for (const std::string& h : graph->Links("EntrySlots")) {
        EntrySlot e;
        if (const Obj* o = obj(h)) {
            e.name = o->String("EntryName");
            e.eventSlot = static_cast<i32>(o->Number("EventSlot"));
        }
        model->entries.push_back(std::move(e));
    }

    // Programs, by layer name in their order: the i-th distinct name is the
    // i-th layer slot (trap 1). `programs[].object` is not trusted.
    std::vector<std::string> names;
    std::vector<std::vector<const json::Value*>> programsOf;
    const json::Value& programs = root.arrayOf("programs");
    for (std::size_t i = 0; i < programs.size(); ++i) {
        const std::string& layer = programs.at(i).stringOf("layer");
        auto it = std::find(names.begin(), names.end(), layer);
        if (it == names.end()) {
            names.push_back(layer);
            programsOf.emplace_back();
            it = names.end() - 1;
        }
        programsOf[static_cast<std::size_t>(it - names.begin())].push_back(&programs.at(i));
    }

    const std::vector<std::string> slots = graph->Links("LayerSlots");
    for (std::size_t i = 0; i < slots.size(); ++i) {
        Layer layer;
        layer.slot = static_cast<u32>(i);
        layer.name = i < names.size() ? names[i] : ("slot" + std::to_string(i));
        const Obj* slot = obj(slots[i]);
        if (slot == nullptr)
            continue;
        for (const f64 e : slot->Numbers("ParentEventSlots"))
            layer.parentEvents.push_back(static_cast<i32>(e));
        for (const f64 e : slot->Numbers("EventSlots"))
            layer.events.push_back(static_cast<i32>(e));
        const Obj* cache = nullptr;
        if (const std::vector<std::string> c = slot->Links("LayerCache"); !c.empty())
            cache = obj(c[0]);
        if (cache != nullptr) {
            layer.needsEvolveOnDeath = cache->Bool("NeedsEvolveOnDeath");
            for (const std::string& h : cache->Links("Fields")) {
                Field f;
                if (const Obj* o = obj(h)) {
                    f.name = o->String("FieldName");
                    f.type = static_cast<u32>(o->Number("FieldType"));
                    f.storage = static_cast<u32>(o->Number("FieldStorageSize"));
                    f.flags = static_cast<u32>(o->Number("FieldFlags"));
                    f.constantSlot = static_cast<i32>(o->Number("FieldConstantSlot"));
                }
                layer.fields.push_back(std::move(f));
            }
            for (const std::string& h : cache->Links("Samplers")) {
                const Obj* o = obj(h);
                if (o == nullptr)
                    continue;
                const std::vector<std::string> data = o->Links("Sampler");
                const Obj* d = data.empty() ? nullptr : obj(data[0]);
                // A sampler with no data object is still the layer's: its
                // programs address it, and it reads as Unknown.
                layer.samplers.push_back(d != nullptr ? ReadSampler(o->String("SamplerName"), *d)
                                                      : ReadSampler(o->String("SamplerName"), Obj{}));
            }
            for (const std::string& h : cache->Links("Renderers"))
                if (const Obj* o = obj(h); o != nullptr && o->cls == "CLayerCompileCacheRenderer")
                    layer.renderers.push_back(ReadRenderer(*o, objects, layer.fields));
            // Payload elements by name, as cornflakes' `parseEventPayload`.
            const auto payloadOf = [&](const Obj& event) {
                std::vector<std::string> names;
                for (const std::string& p : event.Links("EventPayload")) {
                    const Obj* e = obj(p);
                    names.push_back(e != nullptr ? e->String("PayloadName") : std::string());
                }
                return names;
            };
            for (const std::string& h : cache->Links("Events"))
                if (const Obj* o = obj(h))
                    layer.eventDecls.push_back({o->String("EventName"),
                                                static_cast<u32>(o->Number("EventFlags")),
                                                payloadOf(*o)});
            if (const std::vector<std::string> root = cache->Links("RootEvent"); !root.empty())
                if (const Obj* o = obj(root[0]))
                    layer.rootPayload = payloadOf(*o);
        }
        if (i < programsOf.size()) {
            for (const json::Value* p : programsOf[i]) {
                Program prog = ReadProgram(*p, model->notes);
                if (prog.stage == "init")
                    layer.init = std::move(prog);
                else if (prog.stage == "evolve")
                    layer.evolve = std::move(prog);
                else
                    model->notes.push_back("layer " + layer.name + ": a program of stage '" + prog.stage + "'");
            }
        }
        model->layers.push_back(std::move(layer));
    }

    // Trap 1, asserted: every sampler a layer's programs address is one of its
    // slot's samplers. A CornSyrup that fixes the quirk, or breaks the order,
    // fails here rather than mis-mapping in silence.
    if (names.size() > slots.size()) {
        error = "trap 1: " + std::to_string(names.size()) + " program layers for " + std::to_string(slots.size()) +
                " layer slots";
        return nullptr;
    }
    for (const Layer& layer : model->layers) {
        for (const std::optional<Program>* p : {&layer.init, &layer.evolve}) {
            if (!p->has_value())
                continue;
            for (const External& e : (*p)->externals) {
                if (e.is != "sampler")
                    continue;
                if (layer.FindSampler(e.name) == nullptr) {
                    error = "trap 1: layer " + layer.name + " addresses sampler '" + e.name +
                            "', which its slot does not hold";
                    return nullptr;
                }
            }
        }
    }

    // Liveness: what the root's spawn reaches through the events.
    std::vector<i32> frontier;
    for (std::size_t e = 0; e < model->eventSlots.size(); ++e)
        if (model->eventSlots[e].parentLayer < 0)
            for (const i32 t : model->eventSlots[e].targets)
                frontier.push_back(t);
    for (i32 depth = 0; !frontier.empty(); ++depth) {
        std::vector<i32> next;
        for (const i32 l : frontier) {
            if (l < 0 || static_cast<std::size_t>(l) >= model->layers.size())
                continue;
            Layer& layer = model->layers[static_cast<std::size_t>(l)];
            if (layer.live)
                continue;
            layer.live = true;
            layer.depth = depth;
            for (const i32 e : layer.events)
                if (e >= 0 && static_cast<std::size_t>(e) < model->eventSlots.size())
                    for (const i32 t : model->eventSlots[static_cast<std::size_t>(e)].targets)
                        next.push_back(t);
        }
        frontier = std::move(next);
    }
    return model;
}

struct Cache {
    std::mutex mutex;
    std::unordered_map<u64, std::shared_ptr<const EffectModel>> models;
};

Cache& TheCache() {
    static Cache cache;
    return cache;
}

} // namespace

const DagNode* Program::Node(i32 id) const {
    // Ids are the node's index in the format's output; fall back to a search.
    if (id >= 0 && static_cast<std::size_t>(id) < nodes.size() && nodes[static_cast<std::size_t>(id)].id == id)
        return &nodes[static_cast<std::size_t>(id)];
    for (const DagNode& n : nodes)
        if (n.id == id)
            return &n;
    return nullptr;
}

i32 Program::StoreOf(std::string_view target) const {
    i32 out = -1;
    for (const Stmt& s : stmts)
        if (s.op == StmtOp::Store && s.target == target)
            out = s.value;
    return out;
}

std::array<f32, 4> Curve::Sample(f32 x) const {
    std::array<f32, 4> out{};
    const std::size_t n = times.size();
    const std::size_t c = components;
    if (n == 0 || values.size() < n * c)
        return out;
    const auto key = [&](std::size_t k, std::size_t lane) { return values[k * c + lane]; };
    if (n == 1 || x <= times.front()) {
        for (std::size_t l = 0; l < c && l < 4; ++l)
            out[l] = key(0, l);
        return out;
    }
    if (x >= times.back()) {
        for (std::size_t l = 0; l < c && l < 4; ++l)
            out[l] = key(n - 1, l);
        return out;
    }
    // As `evalSamplerCurveVec` samples: the first key whose time is past x,
    // Hermite wherever the tangents are all there (per key, `c` in then `c`
    // out), whatever the interpolator says.
    std::size_t k = 0;
    while (k + 2 < n && !(x < times[k + 1]))
        ++k;
    const f32 span = times[k + 1] - times[k];
    const f32 u = span > 0.0f ? (x - times[k]) / span : 0.0f;
    const bool hermite = !tangents.empty() && tangents.size() >= 2 * values.size();
    for (std::size_t l = 0; l < c && l < 4; ++l) {
        const f32 p0 = key(k, l);
        const f32 p1 = key(k + 1, l);
        if (!hermite) {
            out[l] = p0 + (p1 - p0) * u;
            continue;
        }
        const f32 m0 = tangents[(k * 2 + 1) * c + l];
        const f32 m1 = tangents[((k + 1) * 2) * c + l];
        const f32 u2 = u * u;
        const f32 u3 = u2 * u;
        out[l] = (2 * u3 - 3 * u2 + 1) * p0 + (u3 - 2 * u2 + u) * m0 + (-2 * u3 + 3 * u2) * p1 + (u3 - u2) * m1;
    }
    return out;
}

f64 Sampler::Number(std::string_view field, f64 fallback) const {
    for (const auto& [name, values] : numbers)
        if (name == field && !values.empty())
            return values.front();
    return fallback;
}

f32 RendererProperty::AsFloat(u32 lane) const {
    return std::bit_cast<f32>(bits[lane < 4 ? lane : 0]);
}

const RendererProperty* Renderer::Property(std::string_view name) const {
    for (const RendererProperty& p : properties)
        if (p.name == name)
            return &p;
    return nullptr;
}

const RendererInput* Renderer::InputForField(std::string_view field) const {
    for (const RendererInput& in : inputs)
        if (in.field == field)
            return &in;
    return nullptr;
}

bool Layer::Drawn() const {
    if (!live)
        return false;
    for (const Renderer& r : renderers)
        if (r.enabled)
            return true;
    return false;
}

const Sampler* Layer::FindSampler(std::string_view name) const {
    for (const Sampler& s : samplers)
        if (s.name == name)
            return &s;
    return nullptr;
}

const Attribute* EffectModel::FindAttribute(std::string_view name) const {
    for (const Attribute& a : attributes)
        if (a.name == name)
            return &a;
    return nullptr;
}

const Layer* EffectModel::FindLayer(std::string_view name) const {
    for (const Layer& l : layers)
        if (l.name == name)
            return &l;
    return nullptr;
}

std::optional<std::array<f32, 4>> AttributeValue(const EffectModel& model, std::string_view name) {
    if (const Attribute* a = model.FindAttribute(name))
        return a->value;
    return std::nullopt;
}

std::span<const std::string_view> GameWrittenAttributes() {
    return kGameWritten;
}

ReadResult ReadResolved(std::string_view resolvedJson, std::string ast) {
    ReadResult out;
    std::shared_ptr<EffectModel> model = Build(resolvedJson, out.error);
    if (model) {
        model->ast = std::move(ast);
        out.model = std::move(model);
    }
    return out;
}

ReadResult ReadEffect(std::span<const u8> pkb) {
    ReadResult out;
    const u64 hash = Fnv1a(pkb);
    {
        Cache& cache = TheCache();
        std::lock_guard lock(cache.mutex);
        if (const auto it = cache.models.find(hash); it != cache.models.end()) {
            out.model = it->second;
            return out;
        }
    }
    CsBundle* bundle = nullptr;
    if (cornsyrup_decompile_mem(pkb.data(), pkb.size(), nullptr, &bundle) != CS_OK) {
        out.error = "decompile: " + LastError();
        return out;
    }
    CsBuffer resolved{};
    CsBuffer ast{};
    const bool ok = cornsyrup_resolve(bundle, nullptr, &resolved) == CS_OK;
    if (!ok)
        out.error = "resolve: " + LastError();
    const bool parsed = ok && cornsyrup_parse(bundle, nullptr, &ast) == CS_OK;
    cornsyrup_bundle_free(bundle);
    if (ok) {
        std::shared_ptr<EffectModel> model =
            Build(std::string_view(reinterpret_cast<const char*>(resolved.data), resolved.len), out.error);
        if (model) {
            model->hash = hash;
            if (parsed)
                model->ast.assign(reinterpret_cast<const char*>(ast.data), ast.len);
            Cache& cache = TheCache();
            std::lock_guard lock(cache.mutex);
            out.model = cache.models.emplace(hash, std::move(model)).first->second;
        }
    }
    cornsyrup_buffer_free(&resolved);
    cornsyrup_buffer_free(&ast);
    return out;
}

} // namespace whiteout::flakes::corn_read
