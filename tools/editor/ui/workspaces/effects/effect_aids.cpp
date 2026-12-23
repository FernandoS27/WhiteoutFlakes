#include "imgui_ribbon.h"
#include "ui/text_layout.h"
#include "ui/workspaces/effects/effect_aids.h"

#include "app/storage_explorer_host.h"
#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/anim_channels.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/effect_edits.h"
#include "edit/effect_gizmo_math.h"
#include "edit/effect_inspect.h"
#include "edit/effect_mesh_source.h"
#include "edit/effect_spawn_preview.h"
#include "edit/effect_stage_doc.h"
#include "edit/effect_view.h"
#include "edit/ribbon_forecast_view.h"
#include "imgui_palette.h"
#include "localization.h"
#include "renderer/effect_inspect.h"
#include "renderer/particle/base/emitter_desc.h"
#include "renderer/particle/particle_adapters.h"
#include "renderer/render_service.h"
#include "texture_thumbnail_cache.h"
#include "thumbnail_pool.h"
#include "ui/form_kit.h"
#include "ui/services/material_preview_pool.h"
#include "ui/texture_view.h"
#include "ui/theme_ink.h"
#include "ui/ui_context.h"
#include "ui/widgets.h"
#include "ui/workspaces/effects/effect_stage.h"

#include <whiteout/models/wem/native/m3_native.h>
#include <whiteout/models/wem/native/mdx_native.h>

#include <whiteout/flakes/model_types.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <tuple>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace particle = renderer::particle;

using form_kit::T;

constexpr int kPaneEdge = 1024;
constexpr int kRowEdge = 64;
constexpr f32 kPaneHeight = 200.0f;
constexpr f32 kHandlePixels = 7.0f;
const ImVec4 kWarn(0.95f, 0.65f, 0.35f, 1.0f);
/// A handle in hand, as the gizmo draws one.
ImU32 Hot() {
    return ui::Ink(ui::Colors().active);
}

constexpr const char* kIntervalKeys[] = {"effects.texture.head_life", "effects.texture.head_decay",
                                         "effects.texture.tail_life", "effects.texture.tail_decay"};
constexpr const char* kChannelKeys[] = {"tex.preview.channel.rgb", "tex.preview.channel.r", "tex.preview.channel.g",
                                        "tex.preview.channel.b", "tex.preview.channel.a"};

/// The payload as the runtime's Warcraft III config, so what the aids draw
/// comes from the curves the build evaluates (`DescFromWc3Config`).
ParticleEmitterConfig ConfigOf(const wem::Wc3ParticleEmitter2Payload& p) {
    ParticleEmitterConfig cfg;
    cfg.rows = static_cast<i32>(p.rows);
    cfg.cols = static_cast<i32>(p.columns);
    cfg.lifeSpan = p.lifespan;
    cfg.squirt = p.squirt;
    cfg.startColor = p.start.color;
    cfg.midColor = p.middle.color;
    cfg.endColor = p.end.color;
    cfg.startAlpha = p.start.alpha;
    cfg.midAlpha = p.middle.alpha;
    cfg.endAlpha = p.end.alpha;
    cfg.startScale = p.start.scaling;
    cfg.midScale = p.middle.scaling;
    cfg.endScale = p.end.scaling;
    cfg.midTime = p.time;
    cfg.particleType = static_cast<i32>(p.headOrTail) + 1;
    cfg.tailLength = p.tailLength;
    cfg.headLifeStart = static_cast<i32>(p.headLife.start);
    cfg.headLifeEnd = static_cast<i32>(p.headLife.end);
    cfg.headLifeRepeat = static_cast<i32>(p.headLife.repeat);
    cfg.headDecayStart = static_cast<i32>(p.headDecay.start);
    cfg.headDecayEnd = static_cast<i32>(p.headDecay.end);
    cfg.headDecayRepeat = static_cast<i32>(p.headDecay.repeat);
    cfg.tailLifeStart = static_cast<i32>(p.tailLife.start);
    cfg.tailLifeEnd = static_cast<i32>(p.tailLife.end);
    cfg.tailLifeRepeat = static_cast<i32>(p.tailLife.repeat);
    cfg.tailDecayStart = static_cast<i32>(p.tailDecay.start);
    cfg.tailDecayEnd = static_cast<i32>(p.tailDecay.end);
    cfg.tailDecayRepeat = static_cast<i32>(p.tailDecay.repeat);
    cfg.lineEmitter = p.lineEmitter;
    cfg.xyQuad = p.xyQuad;
    return cfg;
}

wem::Wc3ParticleInterval& IntervalOf(wem::Wc3ParticleEmitter2Payload& p, u8 which) {
    switch (which) {
    case 0: return p.headLife;
    case 1: return p.headDecay;
    case 2: return p.tailLife;
    default: return p.tailDecay;
    }
}

ImTextureID Id(gfx::TextureHandle texture) {
    return static_cast<ImTextureID>(static_cast<std::uint64_t>(texture));
}

ImU32 Rgba(const Vector3f& rgb, f32 alpha) {
    const auto byte = [](f32 v) { return static_cast<int>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    return IM_COL32(byte(rgb.x), byte(rgb.y), byte(rgb.z), byte(alpha));
}

/// A cell's rectangle as the build cuts it: `col/cols`, `row/rows`, no inset,
/// no clamp to the grid (`particle_geometry.cpp`).
void CellUv(i32 cell, u32 rows, u32 cols, ImVec2* uv0, ImVec2* uv1) {
    const i32 c = cell % static_cast<i32>(cols);
    const i32 r = cell / static_cast<i32>(cols);
    *uv0 = ImVec2(static_cast<f32>(c) / static_cast<f32>(cols), static_cast<f32>(r) / static_cast<f32>(rows));
    *uv1 = ImVec2(static_cast<f32>(c + 1) / static_cast<f32>(cols), static_cast<f32>(r + 1) / static_cast<f32>(rows));
}

/// A lit button among siblings: the chip or channel that is on.
bool Chip(const char* label, bool lit) {
    if (lit)
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    const bool pressed = ImGui::SmallButton(label);
    if (lit)
        ImGui::PopStyleColor();
    return pressed;
}

} // namespace

EffectAids::EffectAids(UiContext& ctx, EffectStage& stage, CurveEditor& curves)
    : ctx_(ctx), stage_(stage), curves_(curves) {}

EffectAids::~EffectAids() = default;

void EffectAids::EnsureCaches() {
    const Document* doc = ctx_.app.Documents().Active();
    const void* provider = doc ? doc->provider.get() : nullptr;
    if (paneCache_ && cacheProvider_ == provider)
        return;
    paneCache_.reset();
    rowCache_.reset();
    cacheProvider_ = provider;
    if (!doc || !doc->provider)
        return;
    // The document's provider, so a texture missing from the model is missing
    // here too, as in Materials (§7.2).
    paneCache_ = std::make_unique<tools::TextureThumbnailCache>(ctx_.app.Service(), doc->provider, 8, kPaneEdge);
    rowCache_ = std::make_unique<tools::TextureThumbnailCache>(ctx_.app.Service(), doc->provider, 128, kRowEdge);
}

bool EffectAids::RenderOffscreen(f32 dt) {
    if (paneCache_)
        paneCache_->EndFrame();
    if (rowCache_)
        rowCache_->EndFrame();
    // Models' stills, when the pane asked for any this frame.
    bool stills = false;
    if (modelStills_ && stillsAsked_) {
        modelStills_->RenderVisible(dt);
        stills = true;
    }
    stillsAsked_ = false;
    if (!pool_)
        return stills;
    // Only the active document's still is kept.
    const Document* doc = ctx_.app.Documents().Active();
    pool_->KeepOnly(doc ? std::vector<renderer::SceneId>{doc->scene} : std::vector<renderer::SceneId>{});
    return pool_->Render(dt) || stills;
}

void EffectAids::Shutdown() {
    modelStills_.reset();
    paneCache_.reset();
    rowCache_.reset();
    pool_.reset();
    cacheProvider_ = nullptr;
}

void EffectAids::BeginFrame() {
    EnsureCaches();
    ++frame_;
    if (paneCache_)
        paneCache_->BeginFrame(frame_);
    if (rowCache_)
        rowCache_->BeginFrame(frame_);
    if (pool_)
        pool_->BeginFrame(frame_);
}

void EffectAids::Touch(edit::EditSession& session, u32 node) {
    if (before_ && gestureNode_ == node)
        return;
    before_ = edit::CaptureNodeProps(*session.Nodes(), node);
    gestureNode_ = node;
}

void EffectAids::Settle(edit::EditSession& session) {
    if (!before_ || ImGui::IsMouseDown(ImGuiMouseButton_Left) || ImGui::IsAnyItemActive())
        return;
    wem::NodeTree* tree = session.Nodes();
    if (tree && gestureNode_ < tree->size()) {
        edit::NodePropsEdit edit = edit::MakePropsEdit(*tree, gestureNode_, std::move(*before_));
        if (!edit.empty())
            session.Commit(std::move(edit));
    }
    before_.reset();
}

void EffectAids::BuildPre2(edit::EditSession& session, u32 node) {
    BeginFrame();
    textureMissing_ = false;
    ImGui::PushID("aids");
    BuildTexture(session, node);
    BuildLife(session, node);
    BuildNumbers(session, node);
    ImGui::PopID();
    Settle(session);
}

// ---- The texture pane (§7.2) -------------------------------------------------------

void EffectAids::BuildTexture(edit::EditSession& session, u32 node) {
    if (!ui::Section("effects.texture", ui::Icon::Texture))
        return;
    ImGui::PushID("texture");
    wem::NodeTree& tree = *session.Nodes();
    auto& p = std::get<wem::Wc3ParticleEmitter2Payload>(tree.nodes[node].payload);
    const wem::Document& document = session.Document();
    const std::shared_ptr<const particle::EmitterDesc> desc = particle::DescFromWc3Config(ConfigOf(p));

    // The intervals the particle plays, as chips: the head's for Head or Both,
    // the tail's for Tail or Both. The active one is what the picture lights.
    const bool head = p.headOrTail != wem::Wc3ParticleHeadOrTail::Tail;
    const bool tail = p.headOrTail != wem::Wc3ParticleHeadOrTail::Head;
    if (!head && interval_ < 2)
        interval_ += 2;
    if (!tail && interval_ >= 2)
        interval_ -= 2;
    for (u8 i = 0; i < 4; ++i) {
        if (!(i < 2 ? head : tail))
            continue;
        const wem::Wc3ParticleInterval& iv = IntervalOf(p, i);
        char label[128];
        std::snprintf(label, sizeof(label), "%s %u\xE2\x80\x93%u \xC3\x97%u###chip%u", T(kIntervalKeys[i]), iv.start,
                      iv.end, iv.repeat, static_cast<u32>(i));
        if (i % 2)
            ImGui::SameLine();
        if (Chip(label, interval_ == i))
            interval_ = i;
    }
    for (u8 c = 0; c < std::size(kChannelKeys); ++c) {
        if (c)
            ImGui::SameLine();
        if (Chip(T(kChannelKeys[c]), channel_ == c))
            channel_ = c;
    }
    ImGui::SameLine();
    ImGui::Checkbox(T("effects.texture.flipbook"), &flipbook_);

    // The picture, over what its blend needs: the stage's Auto rule.
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const f32 width = std::max(ImGui::GetContentRegionAvail().x, 40.0f);
    const ImVec2 b(a.x + width, a.y + kPaneHeight);
    ImGui::InvisibleButton("##grid", ImVec2(width, kPaneHeight));
    const bool hovered = ImGui::IsItemHovered();
    const bool activated = ImGui::IsItemActivated();
    const bool active = ImGui::IsItemActive();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    switch (p.filter) {
    case wem::Wc3ParticleFilter::Additive:
    case wem::Wc3ParticleFilter::Modulate2x: dl->AddRectFilled(a, b, IM_COL32(0, 0, 0, 255)); break;
    case wem::Wc3ParticleFilter::Modulate: dl->AddRectFilled(a, b, IM_COL32(200, 200, 200, 255)); break;
    default: ui::DrawCheckers(dl, a, b, 10.0f); break;
    }
    // Without a picture the grid takes the pane's middle square.
    const f32 side = std::min(width, kPaneHeight);
    ImVec2 lo((a.x + b.x - side) * 0.5f, (a.y + b.y - side) * 0.5f);
    ImVec2 hi(lo.x + side, lo.y + side);
    const tools::TextureThumbnail* image = nullptr;
    if (p.texture >= document.textures.size()) {
        textureMissing_ = true;
    } else {
        const wem::TextureRef& ref = document.textures[p.texture];
        if (ui::IsTeamReplaceable(ref.replaceableId)) {
            dl->AddRectFilled(lo, hi, ui::TeamSwatch(ctx_.app.Playback().FocusActor()), 4.0f);
        } else if (const std::string key = ui::ImageKey(ref); key.empty()) {
            textureMissing_ = true;
        } else if (paneCache_) {
            const tools::TextureThumbnail& got =
                paneCache_->Acquire(key, frame_, static_cast<tools::TextureChannel>(channel_));
            if (got.ok) {
                image = &got;
                ui::FittedRect(got.width, got.height, a, b, &lo, &hi);
                dl->AddImage(Id(got.texture), lo, hi);
            } else if (!got.error.empty()) {
                textureMissing_ = true;
            }
        }
    }

    // The grid, each cell's number, and the active interval lit.
    const u32 rows = std::max(p.rows, 1u);
    const u32 cols = std::max(p.columns, 1u);
    const f32 cw = (hi.x - lo.x) / static_cast<f32>(cols);
    const f32 ch = (hi.y - lo.y) / static_cast<f32>(rows);
    wem::Wc3ParticleInterval& iv = IntervalOf(p, interval_);
    const u32 first = std::min(iv.start, iv.end);
    const u32 last = std::max(iv.start, iv.end);
    const bool numbered = cw >= 18.0f && ch >= 14.0f;
    for (u32 r = 0; r < rows; ++r)
        for (u32 c = 0; c < cols; ++c) {
            const u32 cell = r * cols + c;
            const ImVec2 c0(lo.x + cw * static_cast<f32>(c), lo.y + ch * static_cast<f32>(r));
            if (cell < first || cell > last)
                dl->AddRectFilled(c0, ImVec2(c0.x + cw, c0.y + ch), IM_COL32(0, 0, 0, 150));
            if (numbered) {
                char text[12];
                std::snprintf(text, sizeof(text), "%u", cell);
                dl->AddText(ImVec2(c0.x + 2.0f, c0.y + 1.0f), IM_COL32(255, 255, 255, 200), text);
            }
        }
    const ImU32 line = IM_COL32(255, 255, 255, 90);
    for (u32 c = 1; c < cols; ++c)
        dl->AddLine(ImVec2(lo.x + cw * static_cast<f32>(c), lo.y), ImVec2(lo.x + cw * static_cast<f32>(c), hi.y), line);
    for (u32 r = 1; r < rows; ++r)
        dl->AddLine(ImVec2(lo.x, lo.y + ch * static_cast<f32>(r)), ImVec2(hi.x, lo.y + ch * static_cast<f32>(r)), line);
    dl->AddRect(lo, hi, IM_COL32(255, 255, 255, 140));

    // Flipbook: the cell a particle shows now, at the speed it plays it.
    if (flipbook_) {
        const bool life = interval_ % 2 == 0;
        const f32 u0 = life ? 0.0f : p.time;
        const f32 u1 = life ? p.time : 1.0f;
        const f32 seconds = (u1 - u0) * p.lifespan;
        if (seconds > 0.0f) {
            const f32 phase = static_cast<f32>(std::fmod(ImGui::GetTime(), static_cast<f64>(seconds))) / seconds;
            const particle::CellAnimTrack& track = interval_ < 2 ? desc->curves.headCells : desc->curves.tailCells;
            const i32 cell = track.Evaluate(u0 + phase * (u1 - u0));
            if (cell >= 0) {
                const ImVec2 c0(lo.x + cw * static_cast<f32>(cell % static_cast<i32>(cols)),
                                lo.y + ch * static_cast<f32>(cell / static_cast<i32>(cols)));
                dl->AddRect(c0, ImVec2(c0.x + cw, c0.y + ch), Hot(), 0.0f, 0, 2.0f);
            }
        }
    }

    // A drag across the grid sets the active interval's start and end.
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const auto cellAt = [&](ImVec2 m) {
        const i32 c = std::clamp(static_cast<i32>((m.x - lo.x) / std::max(cw, 1e-3f)), 0, static_cast<i32>(cols) - 1);
        const i32 r = std::clamp(static_cast<i32>((m.y - lo.y) / std::max(ch, 1e-3f)), 0, static_cast<i32>(rows) - 1);
        return static_cast<u32>(r) * cols + static_cast<u32>(c);
    };
    if (activated) {
        Touch(session, node);
        iv.start = iv.end = cellAt(mouse);
        session.MarkWritten();
        gridDrag_ = true;
    } else if (active && gridDrag_) {
        const u32 cell = cellAt(mouse);
        if (iv.end != cell) {
            iv.end = cell;
            session.MarkWritten();
        }
    }
    if (!active)
        gridDrag_ = false;
    if (hovered && !active)
        ImGui::SetTooltip("%s", T("effects.texture.cell_tip"));

    // The information line.
    if (image) {
        char info[192];
        i18n::Format(info, sizeof(info), "tex.preview.info", image->width, image->height,
                     image->format.c_str(), image->mips);
        char cell[64];
        i18n::Format(cell, sizeof(cell), "effects.texture.cell",
                     image->width / static_cast<int>(cols), image->height / static_cast<int>(rows));
        ImGui::TextDisabled("%s, %s", info, cell);
        if (image->width % static_cast<int>(cols) != 0 || image->height % static_cast<int>(rows) != 0) {
            ui::WrappedTextColored(ui::ChromeInk(kWarn), T("effects.texture.uneven"));
        }
    } else if (textureMissing_) {
        ImGui::TextColored(ui::ChromeInk(kWarn), "%s", T("tex.preview.missing"));
    }
    ImGui::PopID();
}

// ---- The Life strip (§7.3) ---------------------------------------------------------

void EffectAids::BuildLife(edit::EditSession& session, u32 node) {
    if (!ui::Section("effects.life", ui::Icon::Curve))
        return;
    ImGui::PushID("life");
    wem::NodeTree& tree = *session.Nodes();
    auto& p = std::get<wem::Wc3ParticleEmitter2Payload>(tree.nodes[node].payload);
    const wem::Document& document = session.Document();
    const std::shared_ptr<const particle::EmitterDesc> desc = particle::DescFromWc3Config(ConfigOf(p));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 text = ImGui::GetColorU32(ImGuiCol_Text);

    // The ramp: colour × alpha over a particle's life, by the build's curves,
    // with the stops under it. The middle stop and the end drag.
    constexpr f32 kLabel = 58.0f;
    constexpr f32 kRamp = 22.0f;
    constexpr f32 kMarks = 10.0f;
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const f32 width = std::max(ImGui::GetContentRegionAvail().x - kLabel, 40.0f);
    ImGui::InvisibleButton("##ramp", ImVec2(width + kHandlePixels, kRamp + kMarks));
    const bool activated = ImGui::IsItemActivated();
    const bool active = ImGui::IsItemActive();
    const bool hovered = ImGui::IsItemHovered();
    ui::DrawCheckers(dl, a, ImVec2(a.x + width, a.y + kRamp), 6.0f);
    for (f32 x = 0.0f; x < width; x += 2.0f) {
        const f32 u = std::min((x + 1.0f) / width, 1.0f);
        const Vector3f colour = desc->curves.color.Evaluate(u);
        const f32 alpha = desc->curves.alpha.Evaluate(u);
        dl->AddRectFilled(ImVec2(a.x + x, a.y), ImVec2(std::min(a.x + x + 2.0f, a.x + width), a.y + kRamp),
                          Rgba(colour, alpha));
    }
    char seconds[32];
    std::snprintf(seconds, sizeof(seconds), "%.2f s", static_cast<double>(p.lifespan));
    dl->AddText(ImVec2(a.x + width + kHandlePixels + 4.0f, a.y + 3.0f), text, seconds);
    const f32 midX = a.x + std::clamp(p.time, 0.0f, 1.0f) * width;
    const f32 endX = a.x + width;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const bool nearMid = std::abs(mouse.x - midX) <= kHandlePixels;
    const bool nearEnd = std::abs(mouse.x - endX) <= kHandlePixels;
    const auto mark = [&](f32 x, bool lit) {
        const f32 y = a.y + kRamp + 1.0f;
        dl->AddTriangleFilled(ImVec2(x, y), ImVec2(x - 5.0f, y + kMarks - 1.0f), ImVec2(x + 5.0f, y + kMarks - 1.0f),
                              lit ? Hot() : text);
    };
    mark(a.x, false);
    mark(midX, lifeDrag_ == 1 || (hovered && nearMid && !lifeDrag_));
    mark(endX, lifeDrag_ == 2 || (hovered && nearEnd && !nearMid && !lifeDrag_));
    dl->AddLine(ImVec2(endX, a.y - 2.0f), ImVec2(endX, a.y + kRamp + 2.0f), lifeDrag_ == 2 ? Hot() : text, 2.0f);
    if (hovered && (nearMid || nearEnd))
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    if (activated) {
        lifeDrag_ = nearMid ? 1 : nearEnd ? 2 : 0;
        lifeGrab_ = p.lifespan;
    }
    if (active && lifeDrag_ == 1) {
        const f32 t = std::clamp((mouse.x - a.x) / width, 0.0f, 1.0f);
        if (t != p.time) {
            Touch(session, node);
            p.time = t;
            session.MarkWritten();
        }
    } else if (active && lifeDrag_ == 2) {
        // The strip stands for the life at the grab: the end's place scales it.
        const f32 life = std::max(lifeGrab_ * std::max(mouse.x - a.x, 1.0f) / width, 0.01f);
        if (life != p.lifespan) {
            Touch(session, node);
            p.lifespan = life;
            session.MarkWritten();
        }
    }
    if (!active)
        lifeDrag_ = 0;

    // The size profile: the scaling over life, its largest labelled.
    constexpr f32 kGraph = 26.0f;
    const ImVec2 g = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(width, kGraph));
    const f32 largest = std::max({p.start.scaling, p.middle.scaling, p.end.scaling, 1e-6f});
    for (f32 x = 0.0f; x < width; x += 2.0f) {
        const f32 u = std::min((x + 1.0f) / width, 1.0f);
        const f32 size = std::max(desc->curves.size.Evaluate(u).x, 0.0f);
        const f32 h = kGraph * std::min(size / largest, 1.0f);
        dl->AddRectFilled(ImVec2(g.x + x, g.y + kGraph - h), ImVec2(std::min(g.x + x + 2.0f, g.x + width), g.y + kGraph),
                          IM_COL32(240, 150, 70, 150));
    }
    char sizeLabel[64];
    std::snprintf(sizeLabel, sizeof(sizeLabel), "%s %.1f", T("effects.life.size"), static_cast<double>(largest));
    dl->AddText(ImVec2(g.x + width + kHandlePixels + 4.0f, g.y + 4.0f), text, sizeLabel);

    // The film strip: the cell shown at each moment, head and then tail.
    const tools::TextureThumbnail* image = nullptr;
    if (p.texture < document.textures.size() && rowCache_) {
        const std::string key = ui::ImageKey(document.textures[p.texture]);
        if (!key.empty() && !ui::IsTeamReplaceable(document.textures[p.texture].replaceableId)) {
            const tools::TextureThumbnail& got = rowCache_->Acquire(key, frame_);
            if (got.ok)
                image = &got;
        }
    }
    const u32 rows = std::max(p.rows, 1u);
    const u32 cols = std::max(p.columns, 1u);
    constexpr int kCells = 12;
    const f32 cell = std::min(width / kCells, 22.0f);
    const auto film = [&](const particle::CellAnimTrack& track) {
        const ImVec2 f = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(cell * kCells, cell));
        for (int k = 0; k < kCells; ++k) {
            const f32 u = (static_cast<f32>(k) + 0.5f) / kCells;
            const i32 shown = track.Evaluate(u);
            const ImVec2 c0(f.x + cell * static_cast<f32>(k), f.y);
            const ImVec2 c1(c0.x + cell - 1.0f, c0.y + cell - 1.0f);
            if (image && shown >= 0) {
                ImVec2 uv0, uv1;
                CellUv(shown, rows, cols, &uv0, &uv1);
                ui::DrawCheckers(dl, c0, c1, 4.0f);
                dl->AddImage(Id(image->texture), c0, c1, uv0, uv1);
            } else {
                dl->AddRect(c0, c1, ImGui::GetColorU32(ImGuiCol_Border));
                char number[12];
                std::snprintf(number, sizeof(number), "%d", shown);
                dl->AddText(ImVec2(c0.x + 2.0f, c0.y + 2.0f), text, number);
            }
        }
        dl->AddText(ImVec2(f.x + width + kHandlePixels + 4.0f, f.y + 2.0f), text, T("effects.life.cells"));
    };
    if (p.headOrTail != wem::Wc3ParticleHeadOrTail::Tail)
        film(desc->curves.headCells);
    if (p.headOrTail != wem::Wc3ParticleHeadOrTail::Head)
        film(desc->curves.tailCells);

    // The three stops: colour, alpha and size each.
    if (ImGui::BeginTable("##stops", 3, ImGuiTableFlags_SizingStretchSame)) {
        wem::Wc3ParticleSegment* segments[3] = {&p.start, &p.middle, &p.end};
        constexpr const char* kStopKeys[] = {"effects.life.start", "effects.life.middle", "effects.life.end"};
        for (int k = 0; k < 3; ++k) {
            ImGui::TableNextColumn();
            ImGui::PushID(k);
            wem::Wc3ParticleSegment& segment = *segments[k];
            ImGui::TextDisabled("%s", T(kStopKeys[k]));
            Vector3f colour = segment.color;
            if (ImGui::ColorEdit3("##colour", colour.data.data(),
                                  ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel)) {
                Touch(session, node);
                segment.color = colour;
                session.MarkWritten();
            }
            u8 alpha = segment.alpha;
            const u8 lo = 0, hi = 255;
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::DragScalar("##alpha", ImGuiDataType_U8, &alpha, 0.5f, &lo, &hi, "a %u",
                                  ImGuiSliderFlags_AlwaysClamp)) {
                Touch(session, node);
                segment.alpha = alpha;
                session.MarkWritten();
            }
            f32 size = segment.scaling;
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::DragFloat("##size", &size, 0.5f, 0.0f, FLT_MAX, "%.1f", ImGuiSliderFlags_AlwaysClamp)) {
                Touch(session, node);
                segment.scaling = size;
                session.MarkWritten();
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::PopID();
}

// ---- Numbers and warnings (§7.5) ---------------------------------------------------

void EffectAids::BuildWarnings(std::span<const Warning> warnings) {
    for (const Warning& warning : warnings) {
        ImGui::PushID(warning.text);
        if (ImGui::ArrowButton("##show", ImGuiDir_Right))
            show_ = {warning.section, warning.field};
        ImGui::SetItemTooltip("%s", T("effects.warn.show.tip"));
        ImGui::SameLine();
        ui::WrappedTextColored(ui::ChromeInk(kWarn), T(warning.text));
        ImGui::PopID();
    }
}

void EffectAids::BuildNumbers(edit::EditSession& session, u32 node) {
    if (scrollToNumbers_)
        ImGui::SetScrollHereY(0.0f);
    if (!ui::Section("effects.numbers", ui::Icon::ViewCount))
        return;
    ImGui::PushID("numbers");
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const auto& p = std::get<wem::Wc3ParticleEmitter2Payload>(session.Nodes()->nodes[node].payload);

    // Live and peak, from the runtime (E3); the pool Warcraft III reserves.
    i32 live = 0;
    renderer::EffectInspect inspect;
    const i32 id = stage_.RuntimeId(node);
    if (id >= 0 && stage_.ViewScene() &&
        ctx_.app.Service().InspectEmitter(stage_.ViewScene(), stage_.Actor(), renderer::EffectKind::Particle, id,
                                          Matrix44f::identity(), 0, inspect))
        live = inspect.alive;
    if (historyNode_ != node) {
        history_.clear();
        historyNode_ = node;
    }
    const f64 now = ImGui::GetTime();
    history_.emplace_back(now, live);
    while (!history_.empty() && history_.front().first < now - 5.0)
        history_.pop_front();
    i32 peak = 0;
    for (const auto& [at, count] : history_)
        peak = std::max(peak, count);
    // At the largest rate it reaches: a squirt's rate rests at 0 and lives in its keys.
    const f32 rate = edit::LargestRate(document, model, node);
    const i32 pool = static_cast<i32>(std::floor(std::max(rate, 0.0f) * 1.15f * std::max(p.lifespan, 0.0f)));
    char a[64], b[64], c[64];
    std::snprintf(a, sizeof(a), T("effects.numbers.live"), live);
    std::snprintf(b, sizeof(b), T("effects.numbers.peak"), peak);
    std::snprintf(c, sizeof(c), T("effects.numbers.pool"), pool);
    ImGui::Text("%s \xC2\xB7 %s \xC2\xB7 %s", a, b, c);
    ImGui::SetItemTooltip("%s", T("effects.numbers.pool.tip"));
    std::snprintf(a, sizeof(a), T("effects.numbers.reach"), static_cast<double>(std::abs(p.speed) * p.lifespan));
    std::snprintf(b, sizeof(b), T("effects.numbers.lifespan"), static_cast<double>(p.lifespan));
    std::snprintf(c, sizeof(c), T("effects.numbers.max_size"),
                  static_cast<double>(std::max({p.start.scaling, p.middle.scaling, p.end.scaling})));
    ImGui::Text("%s \xC2\xB7 %s \xC2\xB7 %s", a, b, c);

    // The warnings: what will happen, and where.
    if (emitsSerial_ != session.Serial() || emitsGeneration_ != session.Generation() || emitsNode_ != node) {
        emitsSerial_ = session.Serial();
        emitsGeneration_ = session.Generation();
        emitsNode_ = node;
        const std::vector<u8> emits = edit::EmitsIn(document, model, node);
        neverEmits_ = !emits.empty() && std::none_of(emits.begin(), emits.end(), [](u8 e) { return e != 0; });
    }
    constexpr const char* kEmission = "edit.section.emission";
    std::vector<Warning> warnings;
    if (p.emissionRate < 0.0f || p.lifespan < 0.0f)
        warnings.push_back({"effects.warn.negative", kEmission,
                            p.emissionRate < 0.0f ? "edit.field.emission_rate" : "edit.field.lifespan"});
    if (std::abs(p.latitude) > 180.0f)
        warnings.push_back({"effects.warn.latitude", kEmission, "edit.field.latitude"});
    bool missing = textureMissing_ || p.texture >= document.textures.size();
    if (!missing && !ui::IsTeamReplaceable(document.textures[p.texture].replaceableId))
        missing = ui::ImageKey(document.textures[p.texture]).empty();
    if (missing)
        warnings.push_back({"effects.warn.missing_texture", "edit.section.appearance", "edit.field.texture"});
    if (p.squirt) {
        const u32 channel =
            edit::PropertyChannel(document.models[model], node, static_cast<u32>(wem::Wc3Particle2Property::EmissionRate));
        if (channel == edit::kNoChannel || !edit::ClipsKeying(document, model, channel).Keyed())
            warnings.push_back({"effects.warn.squirt_unkeyed", kEmission, "edit.field.squirt"});
    }
    // An interval past the grid, of those the particle plays.
    const u32 cells = std::max(p.rows, 1u) * std::max(p.columns, 1u);
    const bool head = p.headOrTail != wem::Wc3ParticleHeadOrTail::Tail;
    const bool tail = p.headOrTail != wem::Wc3ParticleHeadOrTail::Head;
    const std::tuple<const wem::Wc3ParticleInterval&, bool, const char*> played[] = {
        {p.headLife, head, "edit.field.head_life"},
        {p.headDecay, head, "edit.field.head_decay"},
        {p.tailLife, tail, "edit.field.tail_life"},
        {p.tailDecay, tail, "edit.field.tail_decay"},
    };
    for (const auto& [iv, plays, field] : played)
        if (plays && (iv.start >= cells || iv.end >= cells)) {
            warnings.push_back({"effects.warn.interval", "edit.section.flipbook", field});
            break;
        }
    if (neverEmits_)
        warnings.push_back({"effects.warn.never_emits", kEmission, "edit.field.emission_rate"});
    BuildWarnings(warnings);
    ImGui::PopID();
}

// ---- A StarCraft II trail's Warnings (X8b; SC2 design §12.8, §15.4) ---------------

void EffectAids::BuildSc2Shape(edit::EditSession& session, u32 node) {
    wem::NodeTree& tree = *session.Nodes();
    if (node >= tree.size())
        return;
    const auto* p = std::get_if<wem::Sc2ParticleEmitterPayload>(&tree.nodes[node].payload);
    const bool mesh = p && p->emitterShape == wem::Sc2EmitterShape::Mesh;
    if (!p || p->isCopy() || !(edit::Sc2ShapeReadsInner(p->emitterShape) || mesh) ||
        !ui::Section("effects.shape.pane", ui::Icon::Primitive))
        return;
    ImGui::PushID("sc2-shape");
    // One edit of the node's properties: what a button or a box does.
    const auto write = [&](auto&& apply) {
        edit::NodeProps props = edit::CaptureNodeProps(tree, node);
        if (!apply(std::get<wem::Sc2ParticleEmitterPayload>(props.payload)))
            return;
        if (edit::NodePropsEdit e = edit::SetNodeProps(tree, node, std::move(props)); !e.empty())
            session.Commit(std::move(e));
    };
    const auto tip = [](const char* key) {
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", T(key));
    };
    if (mesh) {
        BuildSc2MeshSources(session, node);
        ImGui::PopID();
        return;
    }
    // The Shell chip: the handles turn it on, never off (D§3.3).
    bool shell = (p->flags & edit::kSc2ShapeCutout) != 0;
    if (ImGui::Checkbox(T("effects.shape.shell"), &shell))
        write([&](wem::Sc2ParticleEmitterPayload& q) {
            q.flags = shell ? q.flags | edit::kSc2ShapeCutout : q.flags & ~edit::kSc2ShapeCutout;
            return true;
        });
    tip("effects.shape.shell.tip");
    if (p->emitterShape == wem::Sc2EmitterShape::Spline) {
        edit::EffectViewOptions& view = session.EffectView();
        ImGui::Checkbox(T("effects.shape.joined"), &view.splineJoined);
        tip("effects.shape.joined.tip");
        ImGui::SameLine();
        ImGui::Checkbox(T("effects.shape.smooth"), &view.splineSmooth);
        tip("effects.shape.smooth.tip");
        // The picked point's segment, else the last; a keyed point's track
        // stays on its point, so only Add, which reorders none, is offered.
        const bool keyed = edit::SplinePointsKeyed(session.Document(), session.ModelIndex(), node);
        const u32 segments = static_cast<u32>(p->splinePoints.size() / 4);
        const bool picked = view.splineNode == node && !view.splinePoints.empty();
        const u32 segment = picked ? view.splinePoints.front() / 4 : (segments > 0 ? segments - 1 : 0);
        const auto op = [&](const char* key, const char* tipKey, bool enabled, auto&& apply) {
            ImGui::BeginDisabled(!enabled);
            const bool pressed = ImGui::SmallButton(T(key));
            ImGui::EndDisabled();
            tip(keyed && !enabled ? "effects.shape.keyed" : tipKey);
            if (pressed) {
                write(apply);
                view.splinePoints.clear();
            }
        };
        op("effects.shape.add_segment", "effects.shape.add_segment.tip", true,
           [](wem::Sc2ParticleEmitterPayload& q) { return edit::AddSplineSegment(q); });
        ImGui::SameLine();
        op("effects.shape.delete_segment", "effects.shape.delete_segment.tip", !keyed && segment < segments,
           [&](wem::Sc2ParticleEmitterPayload& q) { return edit::DeleteSplineSegment(q, segment); });
        ImGui::SameLine();
        op("effects.shape.join", "effects.shape.join.tip", !keyed && segment + 1 < segments,
           [&](wem::Sc2ParticleEmitterPayload& q) { return edit::JoinSplineSegments(q, segment); });
        ImGui::SameLine();
        op("effects.shape.reverse", "effects.shape.reverse.tip", !keyed && segments > 0,
           [](wem::Sc2ParticleEmitterPayload& q) { return edit::ReverseSpline(q); });
    }
    ImGui::PopID();
}

void EffectAids::BuildSc2Direction(edit::EditSession& session, u32 node) {
    wem::NodeTree& tree = *session.Nodes();
    if (node >= tree.size())
        return;
    const auto* p = std::get_if<wem::Sc2ParticleEmitterPayload>(&tree.nodes[node].payload);
    if (!p || p->isCopy() || !ui::Section("effects.direction.pane", ui::Icon::ForceDirectional))
        return;
    ImGui::PushID("sc2-direction");
    const auto write = [&](auto&& apply) {
        edit::NodeProps props = edit::CaptureNodeProps(tree, node);
        apply(std::get<wem::Sc2ParticleEmitterPayload>(props.payload));
        if (edit::NodePropsEdit e = edit::SetNodeProps(tree, node, std::move(props)); !e.empty())
            session.Commit(std::move(e));
    };
    // The launch rule, here too: it changes what Direction draws (D§4.2).
    static constexpr const char* kRules[] = {"edit.velocity.cone", "edit.velocity.radial", "edit.velocity.axis",
                                             "edit.velocity.random", "edit.velocity.mesh_normal"};
    const u32 rule = static_cast<u32>(p->velocityType);
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.6f);
    if (ImGui::BeginCombo(T("effects.direction.rule"), rule < std::size(kRules) ? T(kRules[rule]) : "?")) {
        for (u32 i = 0; i < std::size(kRules); ++i)
            if (ImGui::Selectable(T(kRules[i]), i == rule) && i != rule)
                write([&](wem::Sc2ParticleEmitterPayload& q) { q.velocityType = static_cast<wem::Sc2VelocityType>(i); });
        ImGui::EndCombo();
    }
    bool flat = (p->rotationFlags & edit::kSc2FlattenXY) != 0;
    if (ImGui::Checkbox(T("effects.direction.flat"), &flat))
        write([&](wem::Sc2ParticleEmitterPayload& q) {
            q.rotationFlags = flat ? q.rotationFlags | edit::kSc2FlattenXY : q.rotationFlags & ~edit::kSc2FlattenXY;
        });
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("%s", T("effects.direction.flat.tip"));
    // What the rule makes of this shape, when it launches with no speed or one way.
    using S = wem::Sc2EmitterShape;
    using V = wem::Sc2VelocityType;
    const char* warning = nullptr;
    if (p->velocityType == V::Radial && p->emitterShape == S::Point)
        warning = "effects.direction.warn.radial";
    else if (p->velocityType == V::Axis &&
             (p->emitterShape == S::Point || p->emitterShape == S::Plane || p->emitterShape == S::Disc))
        warning = "effects.direction.warn.axis";
    else if (p->velocityType == V::MeshNormal && p->emitterShape != S::Mesh)
        warning = "effects.direction.warn.normal";
    if (warning) {
        ui::WrappedTextColored(ui::ChromeInk(kWarn), T(warning));
    }
    ImGui::PopID();
}

void EffectAids::BuildSc2Models(edit::EditSession& session, u32 node) {
    wem::NodeTree& tree = *session.Nodes();
    if (node >= tree.size())
        return;
    const auto* p = std::get_if<wem::Sc2ParticleEmitterPayload>(&tree.nodes[node].payload);
    if (!p || p->isCopy())
        return;
    const bool on = (p->flags & edit::kSc2ModelParticles) != 0;
    if (!ui::Section("effects.models.pane", ui::Icon::Mesh, on))
        return;
    ImGui::PushID("sc2-models");
    const auto apply = [&](const edit::Sc2ModelsRequest& request) {
        edit::NodeProps props = edit::CaptureNodeProps(tree, node);
        modelsNote_ = static_cast<u8>(
            edit::ApplySc2Models(std::get<wem::Sc2ParticleEmitterPayload>(props.payload), request));
        if (edit::NodePropsEdit e = edit::SetNodeProps(tree, node, std::move(props)); !e.empty())
            session.Commit(std::move(e));
    };
    const auto tip = [](const char* key) {
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", T(key));
    };
    std::vector<std::string> paths;
    for (const wem::AssetKey& key : p->models)
        paths.push_back(key.path);
    // A model the Storage Explorer handed back for this node: one more row.
    if (pickedModelNode_ == node && !pickedModel_.empty()) {
        if (std::find(paths.begin(), paths.end(), pickedModel_) == paths.end()) {
            std::vector<std::string> more = paths;
            more.push_back(pickedModel_);
            edit::Sc2ModelsRequest request;
            request.paths = std::move(more);
            apply(request);
        }
        pickedModel_.clear();
        pickedModelNode_ = ~0u;
        ImGui::PopID();
        return;
    }
    bool use = on;
    if (ImGui::Checkbox(T("edit.bit.model_particles"), &use)) {
        edit::Sc2ModelsRequest request;
        request.useModel = use;
        apply(request);
    }
    tip(paths.empty() ? "effects.models.none" : "effects.models.use.tip");
    // Each model a row: its still, its path, its remove.
    const Document* doc = ctx_.app.Documents().Active();
    if (doc && doc->provider && stillsProvider_ != doc->provider.get()) {
        modelStills_ = std::make_unique<tools::ThumbnailPool>(ctx_.app.Service(), doc->provider, 8, 96);
        modelStills_->SetProduct(ProductId::Sc2);
        stillsProvider_ = doc->provider.get();
    }
    if (modelStills_ && !paths.empty()) {
        modelStills_->BeginFrame(++stillsFrame_);
        stillsAsked_ = true;
    }
    const f32 still = ImGui::GetFrameHeight() * 2.0f;
    for (usize i = 0; i < paths.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        const gfx::TextureHandle image =
            modelStills_ ? modelStills_->Acquire(paths[i], false, stillsFrame_, static_cast<int>(still)) : gfx::TextureHandle{};
        if (image != gfx::TextureHandle{})
            ImGui::Image(Id(image), ImVec2(still, still));
        else
            ImGui::Dummy(ImVec2(still, still));
        ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::TextUnformatted(paths[i].c_str());
        if (ImGui::SmallButton(T("effects.models.remove"))) {
            std::vector<std::string> fewer = paths;
            fewer.erase(fewer.begin() + static_cast<std::ptrdiff_t>(i));
            edit::Sc2ModelsRequest request;
            request.paths = std::move(fewer);
            apply(request);
        }
        ImGui::EndGroup();
        ImGui::PopID();
    }
    if (ImGui::Button(T("effects.models.add"))) {
        pickedModelNode_ = node;
        ctx_.app.Explorer().BeginPick(
            [this](const std::string& path) { pickedModel_ = path; }, StorageExplorerHost::PickKind::Model,
            session.Profile());
    }
    tip("effects.models.add.tip");
    ImGui::SameLine();
    ImGui::TextDisabled("%s", T("effects.models.random"));
    bool swap = (p->flags & edit::kSc2SwapYZ) != 0;
    if (ImGui::Checkbox(T("edit.bit.swap_yz"), &swap)) {
        edit::Sc2ModelsRequest request;
        request.swapYZ = swap;
        apply(request);
    }
    tip("effects.models.swap.tip");
    ImGui::SameLine();
    bool spin = (p->rotationFlags & edit::kSc2RandomSpinAxis) != 0;
    if (ImGui::Checkbox(T("edit.bit.random_spin_axis"), &spin)) {
        edit::Sc2ModelsRequest request;
        request.randomAxis = spin;
        apply(request);
    }
    tip("effects.models.spin.tip");
    // What the game's rule did: Use Model needs a model.
    if (modelsNote_ != 0) {
        ui::WrappedTextColored(ui::ChromeInk(kWarn),
                               T(modelsNote_ == static_cast<u8>(edit::Sc2ModelsNote::TurnedOff)
                                     ? "effects.models.turned_off"
                                     : "effects.models.none"));
        if (on)
            modelsNote_ = 0;
    }
    ImGui::PopID();
}

void EffectAids::BuildSc2MeshSources(edit::EditSession& session, u32 node) {
    wem::NodeTree& tree = *session.Nodes();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const auto& p = std::get<wem::Sc2ParticleEmitterPayload>(tree.nodes[node].payload);
    edit::EffectViewOptions& view = session.EffectView();
    const auto tip = [](const char* key) {
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", T(key));
    };
    const ImVec4 warn = ui::ChromeInk(kWarn);
    // How the sources are seen, and what the pointer does on the stage.
    i32 seen = view.meshView;
    ImGui::RadioButton(T("effects.mesh.weight"), &seen, 0);
    ImGui::SameLine();
    ImGui::RadioButton(T("effects.mesh.density"), &seen, 1);
    view.meshView = static_cast<u8>(seen);
    if (ImGui::Checkbox(T("effects.mesh.pick"), &view.meshPick) && view.meshPick)
        view.meshPaint = false;
    tip("effects.mesh.pick.tip");
    ImGui::SameLine();
    if (ImGui::Checkbox(T("effects.mesh.paint"), &view.meshPaint) && view.meshPaint)
        view.meshPick = false;
    tip("effects.mesh.paint.tip");
    if (view.meshPaint) {
        static constexpr const char* kModes[] = {"effects.mesh.mode.add", "effects.mesh.mode.subtract",
                                                 "effects.mesh.mode.set", "effects.mesh.mode.smooth"};
        i32 mode = view.brushMode;
        if (ImGui::BeginCombo(T("effects.mesh.mode"), T(kModes[std::min<i32>(mode, 3)]))) {
            for (i32 i = 0; i < 4; ++i)
                if (ImGui::Selectable(T(kModes[i]), mode == i))
                    view.brushMode = static_cast<u8>(i);
            ImGui::EndCombo();
        }
        ImGui::SliderFloat(T("effects.mesh.strength"), &view.brushStrength, 0.0f, 1.0f, "%.2f");
        ImGui::SliderFloat(T("effects.mesh.radius"), &view.brushRadius, 4.0f, 200.0f, "%.0f px");
        if (view.brushMode == static_cast<u8>(edit::WeightPaint::Set))
            ImGui::SliderFloat(T("effects.mesh.value"), &view.brushValue, 0.0f, 255.0f, "%.0f");
    }

    // The sources, each with its own remove and Paint on a copy.
    ImGui::SeparatorText(T("effects.mesh.sources"));
    if (p.shapeSections.empty())
        ImGui::TextDisabled("%s", T("effects.mesh.none"));
    std::optional<u32> removed, copied;
    for (usize i = 0; i < p.shapeSections.size(); ++i) {
        const u32 entry = p.shapeSections[i];
        const u32 m = wem::Sc2ShapeSectionMesh(entry), s = wem::Sc2ShapeSectionIndex(entry);
        ImGui::PushID(static_cast<i32>(i));
        if (ImGui::SmallButton("x"))
            removed = entry;
        tip("effects.mesh.remove.tip");
        ImGui::SameLine();
        if (ImGui::SmallButton(T("effects.mesh.copy")))
            copied = entry;
        tip("effects.mesh.copy.tip");
        ImGui::SameLine();
        if (m < model.meshes.size())
            ImGui::Text("%s #%u", model.meshes[m].name.c_str(), s);
        else
            ImGui::TextDisabled("#%u #%u", m, s);
        // The colour is the mesh's: a material that reads it shows the paint.
        if (m < model.meshes.size() && s < model.meshes[m].sections.size())
            if (const wem::Material* material =
                    wem::Resolve(model, model.meshes[m].sections[s].materialSlot, session.DrawnProfile()))
                if (const auto* block = std::get_if<wem::native::M3Material>(&material->Native()))
                    if (const auto* standard = std::get_if<wem::native::M3Standard>(&block->body);
                        standard && (standard->flags & wem::native::M3MaterialFlag::VertexColor) ==
                                        wem::native::M3MaterialFlag::VertexColor &&
                        (model.meshes[m].sections[s].flags & wem::SectionFlags::Hidden) != wem::SectionFlags::Hidden)
                        ImGui::TextColored(warn, "%s", T("effects.mesh.material_reads"));
        ImGui::PopID();
    }
    if (removed) {
        edit::NodeProps props = edit::CaptureNodeProps(tree, node);
        std::vector<u32>& entries = std::get<wem::Sc2ParticleEmitterPayload>(props.payload).shapeSections;
        entries.erase(std::remove(entries.begin(), entries.end(), *removed), entries.end());
        if (edit::NodePropsEdit e = edit::SetNodeProps(tree, node, std::move(props)); !e.empty())
            session.Commit(std::move(e));
    }
    if (copied)
        edit::PaintOnCopy(session, node, *copied);

    // What the game reads of them: the red only where every source has colour,
    // and a triangle by its index, not its size.
    const auto& now = std::get<wem::Sc2ParticleEmitterPayload>(tree.nodes[node].payload).shapeSections;
    if (!now.empty() && !edit::SourcesColoured(model, now))
        ui::WrappedTextColored(warn, T("effects.mesh.no_colour"));
    const edit::SpawnDensity density =
        edit::SpawnDensityOf(edit::SpawnTrianglesOf(model, edit::SourceFaces(model, now)));
    if (density.densest > edit::kDenseWarning) {
        char text[256];
        std::snprintf(text, sizeof(text), T("effects.mesh.dense"), static_cast<double>(density.densest));
        ui::WrappedTextColored(warn, text);
    }
}

void EffectAids::BuildSc2Trail(edit::EditSession& session, u32 node, std::span<const edit::TrailFinding> findings) {
    if (findings.empty() || !ui::Section("effects.warnings", ui::Icon::ViewProblems))
        return;
    ImGui::PushID("sc2-trail-warnings");
    static constexpr const char* kChannels[] = {"edit.field.yaw", "edit.field.pitch", "edit.field.speed",
                                                "edit.field.size", "edit.field.alpha"};
    wem::NodeTree& tree = *session.Nodes();
    for (usize i = 0; i < findings.size(); ++i) {
        const edit::TrailFinding& x = findings[i];
        char text[256] = "";
        char fix[128] = "";
        switch (x.kind) {
        case edit::TrailFindingKind::Coarse:
            i18n::Format(text, sizeof(text),
                         x.aliased ? "effects.find.aliased" : "effects.find.coarse",
                         T(kChannels[std::min<usize>(x.channel, std::size(kChannels) - 1)]),
                         static_cast<double>(x.measure));
            std::snprintf(fix, sizeof(fix), T("effects.find.fix.divisions"), static_cast<double>(x.fix));
            break;
        case edit::TrailFindingKind::EdgeOn:
            std::snprintf(text, sizeof(text), T("effects.find.edge_on"), static_cast<double>(100.0f * x.measure));
            std::snprintf(fix, sizeof(fix), "%s", T("effects.find.fix.tangents"));
            break;
        case edit::TrailFindingKind::Faceted:
            std::snprintf(text, sizeof(text), T("effects.find.faceted"), static_cast<double>(x.measure));
            std::snprintf(fix, sizeof(fix), T("effects.find.fix.divisions"), static_cast<double>(x.fix));
            break;
        case edit::TrailFindingKind::ShortOfLength:
            std::snprintf(text, sizeof(text), T("effects.find.short"), static_cast<double>(x.measure));
            std::snprintf(fix, sizeof(fix), T("effects.find.fix.max_length"), static_cast<double>(x.fix));
            break;
        case edit::TrailFindingKind::NothingToDraw:
            std::snprintf(text, sizeof(text), "%s",
                          T(x.channel == edit::kNothingDivisions  ? "effects.find.nothing.divisions"
                            : x.channel == edit::kNothingInactive ? "effects.find.nothing.inactive"
                                                                  : "effects.forecast.nothing"));
            break;
        case edit::TrailFindingKind::BillboardTwist:
            std::snprintf(text, sizeof(text), "%s", T("effects.find.billboard_twist"));
            break;
        }
        ui::WrappedTextColored(ui::ChromeInk(kWarn), text);
        if (fix[0] == '\0' || node >= tree.size())
            continue;
        ImGui::PushID(static_cast<int>(i));
        // One edit of the node's properties: the fix, in one journal entry.
        if (ImGui::SmallButton(fix)) {
            edit::NodeProps before = edit::CaptureNodeProps(tree, node);
            auto& ribbon = std::get<wem::Sc2RibbonEmitterPayload>(tree.nodes[node].payload);
            if (x.kind == edit::TrailFindingKind::EdgeOn)
                ribbon.flags |= edit::kAccurateTangents;
            else if (x.kind == edit::TrailFindingKind::ShortOfLength)
                ribbon.maxLength.initValue = x.fix;
            else
                ribbon.divisions = x.fix;
            session.Commit(edit::MakePropsEdit(tree, node, std::move(before)));
        }
        ImGui::PopID();
    }
    ImGui::PopID();
}

// ---- A ribbon (§7.6) ---------------------------------------------------------------

namespace {

/// The first layer of @p slot's material as @p profile draws it: the one the
/// MDX path reads (texture and filter), and how many layers there are.
struct FirstLayer {
    const wem::native::MdxMaterial* block = nullptr;
    u32 texture = wem::kInvalidIndex;
    wem::native::MdxFilterMode filter = wem::native::MdxFilterMode::None;
    bool animated = false;
};

FirstLayer FirstLayerOf(const wem::Model& model, u32 slot, wem::ProfileId profile) {
    FirstLayer out;
    const wem::Material* material = slot < model.materialSlots.size() ? wem::Resolve(model, slot, profile) : nullptr;
    out.block = material ? std::get_if<wem::native::MdxMaterial>(&material->Native()) : nullptr;
    if (!out.block || out.block->layers.empty())
        return out;
    const wem::native::MdxLayer& layer = out.block->layers.front();
    out.texture = layer.subTextures.empty() ? layer.textureId : layer.subTextures.front().textureId;
    out.filter = layer.filterMode;
    out.animated = layer.textureAnimationId != 0xFFFFFFFFu;
    return out;
}

/// What the blend needs under it (§7.2's composite, the stage's Auto rule).
void Backdrop(ImDrawList* dl, wem::native::MdxFilterMode filter, ImVec2 a, ImVec2 b) {
    using F = wem::native::MdxFilterMode;
    if (filter == F::Additive || filter == F::AddAlpha || filter == F::Modulate2x)
        dl->AddRectFilled(a, b, IM_COL32(0, 0, 0, 255));
    else if (filter == F::Modulate)
        dl->AddRectFilled(a, b, IM_COL32(200, 200, 200, 255));
    else
        ui::DrawCheckers(dl, a, b, 8.0f);
}

} // namespace

void EffectAids::BuildRibbon(edit::EditSession& session, u32 node) {
    BeginFrame();
    if (!pool_)
        pool_ = std::make_unique<MaterialPreviewPool>(ctx_.app.Service());
    pool_->BeginFrame(frame_);
    textureMissing_ = extraLayers_ = textureAnimation_ = noMaterial_ = false;
    ImGui::PushID("ribbon aids");
    BuildRibbonMaterial(session, node);
    BuildTrail(session, node);
    BuildRibbonNumbers(session, node);
    ImGui::PopID();
    Settle(session);
}

void EffectAids::BuildRibbonMaterial(edit::EditSession& session, u32 node) {
    wem::NodeTree& tree = *session.Nodes();
    auto& p = std::get<wem::Wc3RibbonEmitterPayload>(tree.nodes[node].payload);
    const wem::Document& document = session.Document();
    const wem::Model& model = document.models[session.ModelIndex()];
    const FirstLayer layer = FirstLayerOf(model, p.materialSlot, session.DrawnProfile());
    noMaterial_ = layer.block == nullptr;
    extraLayers_ = layer.block && layer.block->layers.size() > 1;
    textureAnimation_ = layer.animated;
    if (!ui::Section("effects.ribbon.material", ui::Icon::Material))
        return;
    ImGui::PushID("material");
    if (noMaterial_) {
        ui::WrappedTextColored(ui::ChromeInk(kWarn), T("effects.warn.no_material"));
        ImGui::PopID();
        return;
    }
    // The still, as the Materials workspace's row draws it.
    const Document* doc = ctx_.app.Documents().Active();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    constexpr f32 kStill = 64.0f;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(kStill, kStill));
    if (pool_ && doc) {
        MaterialPreviewPool::Request request;
        request.documentScene = doc->scene;
        request.provider = doc->provider;
        request.document = &document;
        request.model = session.ModelIndex();
        request.profile = session.DrawnProfile();
        request.slot = p.materialSlot;
        request.options = session.PreviewOptions();
        request.options.animate = false;
        const renderer::model::Actor* actor = ctx_.app.Playback().FocusActor();
        request.teamColor = actor ? actor->teamColor : 0x000000FFu;
        const gfx::TextureHandle still = pool_->Thumbnail(request, static_cast<int>(kStill * 2.0f));
        if (still != gfx::TextureHandle::Invalid)
            dl->AddImage(Id(still), at, ImVec2(at.x + kStill, at.y + kStill));
        else
            dl->AddRect(at, ImVec2(at.x + kStill, at.y + kStill), ImGui::GetColorU32(ImGuiCol_Border), 3.0f);
    }
    ImGui::SameLine();
    ImGui::BeginGroup();
    ImGui::TextUnformatted(p.materialSlot < model.materialSlots.size() ? model.materialSlots[p.materialSlot].c_str() : "");
    if (extraLayers_)
        ImGui::TextColored(ui::ChromeInk(kWarn), "%s", T("effects.ribbon.first_layer_only"));
    ImGui::EndGroup();

    // The first layer's texture, with the grid as the runtime cuts a ribbon's:
    // rows across U, columns across V, the transpose of a PRE2's.
    const f32 width = std::max(ImGui::GetContentRegionAvail().x, 40.0f);
    const f32 height = std::min(width, 160.0f);
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const ImVec2 b(a.x + width, a.y + height);
    ImGui::InvisibleButton("##ribbongrid", ImVec2(width, height));
    const bool clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
    const bool hovered = ImGui::IsItemHovered();
    Backdrop(dl, layer.filter, a, b);
    ImVec2 lo((a.x + b.x - height) * 0.5f, a.y), hi((a.x + b.x + height) * 0.5f, b.y);
    if (layer.texture < document.textures.size() && paneCache_) {
        const std::string key = ui::ImageKey(document.textures[layer.texture]);
        if (!key.empty()) {
            const tools::TextureThumbnail& image = paneCache_->Acquire(key, frame_);
            if (image.ok) {
                ui::FittedRect(image.width, image.height, a, b, &lo, &hi);
                dl->AddImage(Id(image.texture), lo, hi);
            } else if (!image.error.empty()) {
                textureMissing_ = true;
            }
        } else if (!ui::IsTeamReplaceable(document.textures[layer.texture].replaceableId)) {
            textureMissing_ = true;
        }
    }
    const u32 rows = std::max(p.rows, 1u);
    const u32 cols = std::max(p.columns, 1u);
    const f32 du = (hi.x - lo.x) / static_cast<f32>(rows);
    const f32 dv = (hi.y - lo.y) / static_cast<f32>(cols);
    const ImU32 line = IM_COL32(255, 255, 255, 90);
    for (u32 r = 1; r < rows; ++r)
        dl->AddLine(ImVec2(lo.x + du * static_cast<f32>(r), lo.y), ImVec2(lo.x + du * static_cast<f32>(r), hi.y), line);
    for (u32 c = 1; c < cols; ++c)
        dl->AddLine(ImVec2(lo.x, lo.y + dv * static_cast<f32>(c)), ImVec2(hi.x, lo.y + dv * static_cast<f32>(c)), line);
    // The cell it shows, clamped as the runtime clamps it.
    const u32 slot = std::min(p.textureSlot, rows * cols - 1);
    const ImVec2 c0(lo.x + du * static_cast<f32>(slot / cols), lo.y + dv * static_cast<f32>(slot % cols));
    dl->AddRect(c0, ImVec2(c0.x + du, c0.y + dv), Hot(), 0.0f, 0, 2.0f);
    // A click picks the cell.
    if (clicked) {
        const ImVec2 m = ImGui::GetIO().MousePos;
        const u32 r = static_cast<u32>(std::clamp(static_cast<i32>((m.x - lo.x) / std::max(du, 1e-3f)), 0,
                                                  static_cast<i32>(rows) - 1));
        const u32 c = static_cast<u32>(std::clamp(static_cast<i32>((m.y - lo.y) / std::max(dv, 1e-3f)), 0,
                                                  static_cast<i32>(cols) - 1));
        if (p.textureSlot != r * cols + c) {
            Touch(session, node);
            p.textureSlot = r * cols + c;
            session.MarkWritten();
        }
    }
    if (hovered)
        ImGui::SetTooltip("%s", T("effects.ribbon.slot"));
    ImGui::PopID();
}

void EffectAids::BuildTrail(edit::EditSession& session, u32 node) {
    if (!ui::KindSection("effects.ribbon.unrolled", wem::NodeKind::Wc3RibbonEmitter))
        return;
    ImGui::PushID("trail");
    wem::NodeTree& tree = *session.Nodes();
    auto& p = std::get<wem::Wc3RibbonEmitterPayload>(tree.nodes[node].payload);
    const wem::Document& document = session.Document();
    const wem::Model& model = document.models[session.ModelIndex()];
    const FirstLayer layer = FirstLayerOf(model, p.materialSlot, session.DrawnProfile());
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 text = ImGui::GetColorU32(ImGuiCol_Text);

    // Head on the left, tail on the right, over the trail life; Above on top.
    constexpr f32 kLabel = 58.0f;
    constexpr f32 kHeight = 56.0f;
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const f32 width = std::max(ImGui::GetContentRegionAvail().x - kLabel, 40.0f);
    const ImVec2 b(a.x + width, a.y + kHeight);
    ImGui::InvisibleButton("##trail", ImVec2(width + kHandlePixels, kHeight));
    const bool activated = ImGui::IsItemActivated();
    const bool active = ImGui::IsItemActive();
    const bool hovered = ImGui::IsItemHovered();
    Backdrop(dl, layer.filter, a, b);
    const f32 life = std::max(p.lifespan, 0.25f);
    const u32 rows = std::max(p.rows, 1u);
    const u32 cols = std::max(p.columns, 1u);
    const u32 slot = std::min(p.textureSlot, rows * cols - 1);
    // U across the age within the cell, V from the Above edge to the Below one.
    const f32 cellU = 1.0f / static_cast<f32>(rows);
    const f32 cellV = 1.0f / static_cast<f32>(cols);
    const ImVec2 uv0(cellU * static_cast<f32>(slot / cols), cellV * static_cast<f32>(slot % cols));
    const ImVec2 uv1(uv0.x + cellU, uv0.y + cellV);
    if (layer.texture < document.textures.size() && rowCache_) {
        const std::string key = ui::ImageKey(document.textures[layer.texture]);
        if (!key.empty()) {
            const tools::TextureThumbnail& image = rowCache_->Acquire(key, frame_);
            if (image.ok)
                dl->AddImage(Id(image.texture), a, b, uv0, uv1, Rgba(p.color, p.alpha));
        }
    }
    // The node line, where Above meets Below.
    const f32 span = std::max(p.heightAbove + p.heightBelow, 1e-3f);
    const f32 lineY = a.y + kHeight * p.heightAbove / span;
    for (f32 x = a.x; x < b.x; x += 8.0f)
        dl->AddLine(ImVec2(x, lineY), ImVec2(std::min(x + 4.0f, b.x), lineY), IM_COL32(255, 255, 255, 140));
    // The floor draws the trail longer than authored: a dashed mark at it.
    if (p.lifespan < 0.25f) {
        const f32 x = a.x + width * std::max(p.lifespan, 0.0f) / 0.25f;
        for (f32 y = a.y; y < b.y; y += 6.0f)
            dl->AddLine(ImVec2(x, y), ImVec2(x, std::min(y + 3.0f, b.y)), IM_COL32(240, 200, 120, 255), 2.0f);
    }
    // The comb: when edges are laid, thin a tick, thick a rate edge.
    const f32 ticks = life * 60.0f;
    if (ticks > 0.0f && width / ticks >= 3.0f)
        for (f32 k = 0.0f; k <= ticks; k += 1.0f) {
            const f32 x = a.x + width * k / ticks;
            dl->AddLine(ImVec2(x, a.y - 4.0f), ImVec2(x, a.y), text);
        }
    if (p.emissionRate > 0) {
        const f32 rate = static_cast<f32>(p.emissionRate) * life;
        if (width / std::max(rate, 1.0f) >= 3.0f)
            for (f32 k = 0.0f; k <= rate; k += 1.0f) {
                const f32 x = a.x + width * k / rate;
                dl->AddLine(ImVec2(x, a.y - 7.0f), ImVec2(x, a.y), text, 2.0f);
            }
    }
    char seconds[64];
    std::snprintf(seconds, sizeof(seconds), "%.2f s", static_cast<double>(p.lifespan));
    dl->AddText(ImVec2(b.x + kHandlePixels + 4.0f, a.y + 3.0f), text, seconds);
    dl->AddLine(ImVec2(b.x, a.y - 2.0f), ImVec2(b.x, b.y + 2.0f), lifeDrag_ == 2 ? Hot() : text, 2.0f);

    // The right end drags the lifespan, the top and bottom edges the heights.
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const bool nearEnd = std::abs(mouse.x - b.x) <= kHandlePixels;
    const bool nearTop = std::abs(mouse.y - a.y) <= kHandlePixels;
    const bool nearBottom = std::abs(mouse.y - b.y) <= kHandlePixels;
    if (hovered && nearEnd)
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    else if (hovered && (nearTop || nearBottom))
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
    if (activated) {
        lifeDrag_ = nearEnd ? 2 : nearTop ? 3 : nearBottom ? 4 : 0;
        lifeGrab_ = lifeDrag_ == 2 ? p.lifespan : lifeDrag_ == 3 ? p.heightAbove : p.heightBelow;
        lifeGrabY_ = mouse.y;
    }
    if (active && lifeDrag_ == 2) {
        // The strip stands for the life drawn at the grab.
        const f32 value = std::max(std::max(lifeGrab_, 0.25f) * std::max(mouse.x - a.x, 1.0f) / width, 0.01f);
        if (value != p.lifespan) {
            Touch(session, node);
            p.lifespan = value;
            session.MarkWritten();
        }
    } else if (active && (lifeDrag_ == 3 || lifeDrag_ == 4)) {
        // Units a pixel at the grab: the strip's height is the span.
        const f32 perPixel = span / kHeight;
        const f32 dy = (lifeDrag_ == 3 ? lifeGrabY_ - mouse.y : mouse.y - lifeGrabY_) * perPixel;
        const f32 value = std::max(lifeGrab_ + dy, 0.0f);
        f32& height = lifeDrag_ == 3 ? p.heightAbove : p.heightBelow;
        if (value != height) {
            Touch(session, node);
            height = value;
            session.MarkWritten();
        }
    }
    if (!active && lifeDrag_ >= 2)
        lifeDrag_ = 0;
    if (hovered && !active && !nearEnd && !nearTop && !nearBottom)
        ImGui::SetTooltip("%s", T("effects.ribbon.unrolled.tip"));
    ImGui::PopID();
}

void EffectAids::BuildRibbonNumbers(edit::EditSession& session, u32 node) {
    if (scrollToNumbers_)
        ImGui::SetScrollHereY(0.0f);
    if (!ui::Section("effects.numbers", ui::Icon::ViewCount))
        return;
    ImGui::PushID("numbers");
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const auto& p = std::get<wem::Wc3RibbonEmitterPayload>(session.Nodes()->nodes[node].payload);

    // The live edges, from the runtime (E3), and what they measure.
    renderer::EffectInspect inspect;
    const i32 id = stage_.RuntimeId(node);
    if (id >= 0 && stage_.ViewScene())
        ctx_.app.Service().InspectEmitter(stage_.ViewScene(), stage_.Actor(), renderer::EffectKind::Ribbon, id,
                                          Matrix44f::identity(), renderer::kInspectEdges, inspect);
    f32 length = 0.0f;
    for (usize e = 1; e < inspect.edges.size(); ++e) {
        const Vector3f m0 = (inspect.edges[e - 1].top + inspect.edges[e - 1].bottom) * 0.5f;
        const Vector3f m1 = (inspect.edges[e].top + inspect.edges[e].bottom) * 0.5f;
        length += (m1 - m0).length();
    }
    char a[96], b[96], c[96];
    std::snprintf(a, sizeof(a), T("effects.ribbon.edges"), static_cast<int>(inspect.edges.size()));
    i18n::Format(b, sizeof(b), "effects.ribbon.edges_per_second", 60u, p.emissionRate);
    ImGui::Text("%s \xC2\xB7 %s", a, b);
    if (p.lifespan < 0.25f)
        std::snprintf(a, sizeof(a), T("effects.ribbon.trail_life_floor"), static_cast<double>(p.lifespan));
    else
        std::snprintf(a, sizeof(a), T("effects.ribbon.trail_life"), static_cast<double>(p.lifespan));
    std::snprintf(b, sizeof(b), T("effects.ribbon.trail_length"), static_cast<double>(length));
    std::snprintf(c, sizeof(c), T("effects.ribbon.span"), static_cast<double>(p.heightAbove + p.heightBelow));
    ImGui::Text("%s \xC2\xB7 %s \xC2\xB7 %s", a, b, c);

    // The warnings: what will happen, and where (§7.6).
    constexpr const char* kEmission = "edit.section.emission";
    constexpr const char* kLook = "edit.section.appearance";
    constexpr const char* kMaterial = "edit.field.material";
    std::vector<Warning> warnings;
    if (noMaterial_)
        warnings.push_back({"effects.warn.no_material", kLook, kMaterial});
    if (p.emissionRate == 0)
        warnings.push_back({"effects.warn.rate_zero", kEmission, "edit.field.emission_rate"});
    const auto keyed = [&](wem::Wc3RibbonProperty property) {
        const u32 channel = edit::PropertyChannel(document.models[model], node, static_cast<u32>(property));
        return channel != edit::kNoChannel && edit::ClipsKeying(document, model, channel).Keyed();
    };
    if (p.heightAbove + p.heightBelow <= 0.0f && !keyed(wem::Wc3RibbonProperty::HeightAbove) &&
        !keyed(wem::Wc3RibbonProperty::HeightBelow))
        warnings.push_back({"effects.warn.no_span", kEmission, "edit.field.height_above"});
    if (p.lifespan < 0.25f)
        warnings.push_back({"effects.warn.floor", kEmission, "edit.field.lifespan"});
    if (extraLayers_)
        warnings.push_back({"effects.warn.extra_layers", kLook, kMaterial});
    if (textureAnimation_)
        warnings.push_back({"effects.warn.texture_animation", kLook, kMaterial});
    if (p.textureSlot >= std::max(p.rows, 1u) * std::max(p.columns, 1u))
        warnings.push_back({"effects.warn.cell", kLook, "edit.field.texture_slot"});
    if (textureMissing_)
        warnings.push_back({"effects.warn.missing_texture", kLook, kMaterial});
    BuildWarnings(warnings);
    ImGui::PopID();
}

// ---- A PopcornFX effect (§7.6) -----------------------------------------------------

void EffectAids::BuildCorn(edit::EditSession& session, u32 node) {
    ImGui::PushID("corn aids");
    renderer::EffectInspect inspect;
    const i32 id = stage_.RuntimeId(node);
    const bool live = id >= 0 && stage_.ViewScene() &&
                      ctx_.app.Service().InspectEmitter(stage_.ViewScene(), stage_.Actor(), renderer::EffectKind::Corn,
                                                        id, Matrix44f::identity(), renderer::kInspectLayers, inspect) &&
                      inspect.instance != 0;
    // The layers as the runtime loaded them: the Points lens's legend.
    if (ui::Section("effects.corn.layers", ui::Icon::Frames)) {
        if (!live) {
            ui::WrappedTextDisabled(T("effects.corn.not_loaded"));
        }
        constexpr const char* kRendererKeys[] = {"effects.corn.renderer.billboard", "effects.corn.renderer.ribbon",
                                                 "effects.corn.renderer.mesh", "effects.corn.renderer.light"};
        ImDrawList* dl = ImGui::GetWindowDrawList();
        for (usize l = 0; l < inspect.layers.size(); ++l) {
            const renderer::EffectInspect::CornLayer& layer = inspect.layers[l];
            ImGui::PushID(static_cast<int>(l));
            const ImVec2 at = ImGui::GetCursorScreenPos();
            const f32 chip = ImGui::GetTextLineHeight();
            ImGui::Dummy(ImVec2(chip, chip));
            const Vector4f c = edit::LayerColour(static_cast<u32>(l));
            dl->AddRectFilled(at, ImVec2(at.x + chip, at.y + chip), Rgba({c.x, c.y, c.z}, 1.0f), 2.0f);
            ImGui::SameLine();
            std::string kinds;
            for (u32 k = 0; k < std::size(kRendererKeys); ++k)
                if (layer.renderers & (1u << k))
                    kinds += (kinds.empty() ? "" : ", ") + std::string(T(kRendererKeys[k]));
            char counts[64];
            std::snprintf(counts, sizeof(counts), T("effects.numbers.live"), layer.alive);
            // A layer the effect left unnamed goes by its place; no renderer, no kinds.
            char named[64];
            std::snprintf(named, sizeof(named), T("effects.corn.layer"), static_cast<unsigned>(l));
            std::string line = layer.name.empty() ? std::string(named) : layer.name;
            if (!kinds.empty())
                line += " \xC2\xB7 " + kinds;
            line += " \xC2\xB7 ";
            line += counts;
            ImGui::TextUnformatted(line.c_str());
            for (const std::string& texture : layer.textures) {
                ImGui::Indent(chip + ImGui::GetStyle().ItemSpacing.x);
                ImGui::TextDisabled("%s", texture.c_str());
                ImGui::Unindent(chip + ImGui::GetStyle().ItemSpacing.x);
            }
            ImGui::PopID();
        }
    }
    // The lanes the node sends: each says whether this effect reads it.
    if (ui::Section("effects.corn.lanes", ui::Icon::Sequences)) {
        struct Lane {
            u32 bit;
            const char* key;
            const char* game;
        };
        constexpr Lane kLanes[] = {
            {renderer::kCornLaneLifespan, "effects.corn.lane.lifespan", "Game.LifespanMultiplier"},
            {renderer::kCornLaneRate, "effects.corn.lane.rate", "Game.EmissionRateMultiplier"},
            {renderer::kCornLaneSpeed, "effects.corn.lane.speed", "Game.SpeedMultiplier"},
            {renderer::kCornLaneColour, "effects.corn.lane.colour", "Game.ColorMultiplier"},
        };
        for (const Lane& lane : kLanes) {
            const bool reads = live && (inspect.cornReads & lane.bit) != 0;
            if (reads) {
                ImGui::Text("%s \xC2\xB7 %s", T(lane.key), T("effects.corn.reads"));
            } else {
                ImGui::TextDisabled("%s", T(lane.key));
                char unread[160];
                std::snprintf(unread, sizeof(unread), T("effects.corn.unread"), lane.game);
                ImGui::SetItemTooltip("%s", unread);
            }
        }
    }
    if (ui::Section("effects.numbers", ui::Icon::ViewCount)) {
        char line[96];
        i18n::Format(line, sizeof(line), "effects.corn.counts", inspect.alive,
                     static_cast<unsigned long long>(inspect.spawned));
        ImGui::TextUnformatted(line);
    }
    ImGui::PopID();
}

} // namespace whiteout::flakes
