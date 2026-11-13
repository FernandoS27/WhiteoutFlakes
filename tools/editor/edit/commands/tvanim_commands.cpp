// A layer's texture animation as commands (EDIT_MODE_TVANIM_DESIGN.md §9), over
// what the TVAnim Editor commits: Remove, Convert to Keys, and a transform of
// the layer's whole UV set keyed at a time of a clip. Keys are otherwise
// written by `track_key`.

#include "edit/commands/command_args.h"

#include "edit/edit_session.h"
#include "edit/tvanim.h"

#include <cmath>

namespace whiteout::flakes::edit::commands {

namespace {

constexpr f32 kPi = 3.14159265358979f;

/// The layer a command names: a layer of the file the session draws, as the
/// window lists them, resolved to the ordinal that stands for it.
struct Named {
    const TvGame* game = nullptr;
    TvSubject subject;
    u32 slot = wem::kInvalidIndex;
};

Named SubjectArg(Args& args, EditSession& session) {
    Named out;
    out.slot = args.Handle(HandleKind::Material, "material");
    const u32 layer = static_cast<u32>(args.Number("layer", 0.0f));
    if (!args.Ok())
        return out;
    out.game = TvGameOf(session.Profile());
    if (!out.game) {
        args.Fail("texture animations are not edited in this profile");
        return out;
    }
    const std::vector<TvLayer> layers =
        out.game->layers(session.Document(), session.ModelIndex(), session.Profile(), out.slot);
    for (const TvLayer& entry : layers)
        if (entry.layer == layer)
            out.subject = ResolveTvSubject(session.Document(), session.ModelIndex(), *out.game, session.Profile(),
                                           out.slot, entry.ordinal);
    if (!out.subject.Valid())
        args.Fail("layer " + std::to_string(layer) + " is past the material's " + std::to_string(layers.size()) +
                  " layer(s)");
    return out;
}

const char* TrackWord(TvTrack track) {
    return track == TvTrack::Rotation ? "rotation" : track == TvTrack::Scale ? "scale" : "translation";
}

const char* KeyRefusalText(KeyRefusal refusal) {
    switch (refusal) {
    case KeyRefusal::NoAnimation:
        return "there is no clip to key";
    case KeyRefusal::OnGlobalLoop:
        return "its keys live in a global loop; key it in that loop";
    case KeyRefusal::OnAnimations:
        return "the animations key it; a global loop cannot";
    default:
        return "it cannot be keyed there";
    }
}

std::string GateText(const TvGate& gate) {
    switch (gate.why) {
    case TvGate::Why::NoTextureAnimation:
        return "The layer has no texture animation: material_texture_animation adds one.";
    case TvGate::Why::Rate:
        return std::string("A constant rate still drives the layer's ") + TrackWord(gate.track) +
               ": tvanim_convert makes it keys first.";
    case TvGate::Why::Key:
        return std::string("Cannot key the layer's ") + TrackWord(gate.track) + ": " +
               KeyRefusalText(gate.key.refusal) + ".";
    default:
        return {};
    }
}

json::Value Pair(const Vector2f& v) {
    json::Value out = json::Value::array();
    out.push(Approx(v.x));
    out.push(Approx(v.y));
    return out;
}

/// The three values as a command answers with them.
json::Value ValuesOf(const TvValues& values) {
    json::Value out = json::Value::object();
    out.set("translation", Pair(values.translation));
    out.set("rotation_deg", Approx(values.angle * 180.0f / kPi));
    out.set("scale", Pair(values.scale));
    return out;
}

std::optional<Vector2f> PairArg(Args& args, std::string_view key) {
    const json::Value* raw = args.Raw(key);
    if (!raw || raw->isNull())
        return std::nullopt;
    if (raw->isNumber())
        return Vector2f{static_cast<f32>(raw->asNumber()), static_cast<f32>(raw->asNumber())};
    if (!raw->isArray() || raw->size() != 2 || !raw->at(0).isNumber() || !raw->at(1).isNumber()) {
        args.Fail(std::string(key) + " is two numbers, [u, v]");
        return std::nullopt;
    }
    return Vector2f{static_cast<f32>(raw->at(0).asNumber()), static_cast<f32>(raw->at(1).asNumber())};
}

CommandResult Remove(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const Named named = SubjectArg(args, session);
    if (!args.Ok())
        return args.Failed();
    if (!named.subject.HasFeature())
        return CommandResult::Fail("The layer has no texture animation.");
    const TvRemoveEffect effect = PreviewTvRemove(session.Document(), session.ModelIndex(), named.subject);
    CommitTvRemove(session, named.subject, "Remove Texture Animation");
    CommandResult result;
    result.text = "Removed the layer's texture animation and its " + std::to_string(effect.keys) + " key(s) in " +
                  std::to_string(effect.clips) + " clip(s)." +
                  (effect.rate ? " Its constant rate went with it: the layer no longer scrolls." : "");
    return result;
}

CommandResult Convert(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const Named named = SubjectArg(args, session);
    if (!args.Ok())
        return args.Failed();
    if (!named.subject.AnyRate())
        return CommandResult::Fail("The layer states no constant rate: there is nothing to convert.");
    const usize clips = session.Document().clips.size();
    CommitTvConvert(session, *named.game, named.subject, "Convert Texture Animation to Keys");
    CommandResult result;
    result.text = std::string("Rewrote the layer's constant rate as keys on a global loop") +
                  (session.Document().clips.size() > clips ? ", which was made for it." : " the model had.") +
                  (named.subject.rateScale ? " Its scale rate has no form as keys and was dropped." : "");
    return result;
}

CommandResult Transform(CommandContext& context, const json::Value& json) {
    EditSession& session = context.session;
    Args args(json, session);
    const Named named = SubjectArg(args, session);
    const u32 clip = args.Handle(HandleKind::Clip, "clip");
    const u32 ms = static_cast<u32>(args.Number("ms", 0.0f));
    const std::optional<Vector2f> move = PairArg(args, "move");
    const std::optional<Vector2f> scale = PairArg(args, "scale");
    const bool rotate = args.Has("rotate");
    if (!args.Ok())
        return args.Failed();
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    if (document.clips[clip].model != model)
        return CommandResult::Fail("That clip drives another model.");
    if (ms > ClipMs(document.clips[clip]))
        return CommandResult::Fail("ms " + std::to_string(ms) + " is past the clip's end (" +
                                   std::to_string(ClipMs(document.clips[clip])) + " ms).");
    if (static_cast<int>(move.has_value()) + static_cast<int>(scale.has_value()) + static_cast<int>(rotate) != 1)
        return CommandResult::Fail("Give one of move ([du, dv]), rotate (degrees) or scale (k or [ku, kv]).");
    if (scale && (scale->x == 0.0f || scale->y == 0.0f))
        return CommandResult::Fail("A scale of 0 would crush the set to a line.");
    const TvGame& game = *named.game;
    const TvSubject& subject = named.subject;

    // What Rotate and Scale work about: the game's own centre unless told.
    const PoseTime when{clip, ms, static_cast<i32>(ms)};
    const TvValues now = SampleTv(document, model, game, subject, when);
    Vector2f pivot = game.centre();
    if (const json::Value* raw = args.Raw("pivot"); raw && raw->isString() && raw->asString() == "set") {
        Vector2f low, high;
        TvSetBounds(document, model, subject, low, high);
        // As the window's: a set on the texture's centre turns about it.
        if (const Vector2f centre = game.box(now, low, high).centre; game.widestTurnAbout(centre) > 0.0f)
            pivot = centre;
    } else if (raw && raw->isArray()) {
        if (const std::optional<Vector2f> at = PairArg(args, "pivot"))
            pivot = *at;
        if (!args.Ok())
            return args.Failed();
    }

    const TvTool tool = move ? TvTool::Move : rotate ? TvTool::Rotate : TvTool::Scale;
    // Degrees of the Rotation track, as `rotation_deg` reads back.
    const f32 turned = rotate ? args.Number("rotate", 0.0f) * kPi / 180.0f : 0.0f;
    TvGesture gesture;
    const TvGate gate = BeginTvGesture(document, model, game, subject, clip, when, ms,
                                       TvTracksOf(game, tool, pivot), gesture);
    if (!gate.ok())
        return CommandResult::Fail(GateText(gate));
    const TvValues values = move     ? game.move(gesture.press, *move)
                            : rotate ? game.turn(gesture.press, turned, pivot)
                                     : game.scale(gesture.press, *scale, pivot);
    TrackTvGesture(document, model, game, gesture, values, turned, rotate ? &pivot : nullptr);
    const u32 inBetweens = gesture.inBetweens;
    if (!session.Commit(EndTvGesture(document, model, gesture)))
        return CommandResult::Fail("Nothing changed: that transform moves nothing.");
    CommandResult result;
    result.text = "Keyed the layer's texture animation at " + std::to_string(ms) + " ms of '" +
                  session.Handles().HandleOf(HandleKind::Clip, clip) + "'" +
                  (inBetweens ? ", with " + std::to_string(inBetweens) + " in-between key(s)." : ".");
    result.data = ValuesOf(values);
    return result;
}

} // namespace

void RegisterTvAnimCommands(CommandRegistry& r) {
    const std::string layer =
        R"("material":{"type":"string"},"layer":{"type":"integer","minimum":0,"maximum":15,"default":0,
            "description":"A layer of the material in the file the session draws; an HD material is one layer."})";
    r.Add("material_texture_animation_remove",
          "Remove a layer's texture animation: its keys in every clip, and a constant rate it stated.",
          R"({"type":"object","properties":{)" + layer + R"(},"required":["material"],"additionalProperties":false})",
          {.destructive = true}, Remove);
    r.Add("tvanim_convert",
          "Rewrite a layer's constant UV scroll or turn as keys on a global loop of its period. The picture and the "
          "exported file do not change; the keys can then be edited.",
          R"({"type":"object","properties":{)" + layer + R"(},"required":["material"],"additionalProperties":false})",
          {}, Convert);
    r.Add("tvanim_transform",
          "Move, turn or scale the whole UV set of a layer at a time of a clip, as keys of its texture animation: one "
          "of move, rotate or scale. A turn or scale about a pivot other than the texture's centre keys the "
          "translation with it, and a turn then gets in-between keys on both tracks, close enough that the game "
          "plays it about that pivot. The layer needs a texture animation (material_texture_animation).",
          R"({"type":"object","properties":{)" + layer +
              R"(,"clip":{"type":"string"},"ms":{"type":"integer","minimum":0},
              "move":{"type":"array","items":{"type":"number"},"minItems":2,"maxItems":2,"description":"[du, dv] in UV units, as the set moves over the texture."},
              "rotate":{"type":"number","description":"Degrees added to the layer's rotation, in the sign its track and rotation_deg hold: positive turns the set clockwise over the texture with V down. Past 120 from the key before, in-between keys are written so the game turns the way asked."},
              "scale":{"description":"k, or [ku, kv], along the set's own U and V."},
              "pivot":{"description":"\"texture\" (the default, the texture's centre), \"set\" (the set's centre) or [u, v]."}},
              "required":["material","clip","ms"],"additionalProperties":false})",
          {}, Transform);
}

} // namespace whiteout::flakes::edit::commands
