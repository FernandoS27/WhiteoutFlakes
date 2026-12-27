#include "io/wow/character_appearance.h"

#include <algorithm>
#include <cstring>
#include <tuple>

namespace whiteout::flakes::io::wow {

// ============================================================================
// Choices
// ============================================================================

namespace {

bool Holds(std::span<const u32> ids, u32 id) {
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

/// The choice @p option shows beside @p shown; 0 for none.
u32 Settle(const CustomizationOption& option, std::span<const u32> made, u32 classId, i32 raceBit,
           std::span<const u32> shown) {
    const std::vector<CustomizationChoice>& choices = option.choices;
    if (choices.empty() || !option.requirement.Met(classId, raceBit, shown))
        return 0;
    const auto chosen = std::find_if(choices.begin(), choices.end(),
                                     [&](const CustomizationChoice& c) { return Holds(made, c.id); });
    if (std::none_of(choices.begin(), choices.end(),
                     [](const CustomizationChoice& c) { return c.requirement.forPlayers; }))
        return (chosen != choices.end() ? *chosen : choices.front()).id;
    const auto met = [&](const CustomizationChoice& c) {
        return c.requirement.Met(classId, raceBit, shown);
    };
    if (chosen != choices.end() && met(*chosen))
        return chosen->id;
    auto first = std::find_if(choices.begin(), choices.end(), [&](const CustomizationChoice& c) {
        return !c.requirement.earned && met(c);
    });
    if (first == choices.end())
        first = std::find_if(choices.begin(), choices.end(), met);
    return first != choices.end() ? first->id : 0;
}

} // namespace

std::vector<u32> ShownChoices(const ChrModelInfo& model, std::span<const u32> made, u32 classId,
                              i32 raceBit) {
    std::vector<u32> shown;
    shown.reserve(model.options.size());
    for (const CustomizationOption& option : model.options) {
        const auto chosen = std::find_if(option.choices.begin(), option.choices.end(),
                                         [&](const auto& c) { return Holds(made, c.id); });
        shown.push_back(option.choices.empty()             ? 0
                        : chosen != option.choices.end() ? chosen->id
                                                           : option.choices.front().id);
    }
    // One settled may unsettle another, so until they all agree; the rounds
    // are bounded for a table whose choices go in a circle.
    bool changed = true;
    for (usize round = 0; changed && round <= shown.size(); ++round) {
        changed = false;
        for (usize i = 0; i < shown.size(); ++i) {
            const u32 now = Settle(model.options[i], made, classId, raceBit, shown);
            changed = changed || now != shown[i];
            shown[i] = now;
        }
    }
    std::erase(shown, 0u);
    return shown;
}

std::vector<u32> WornChoices(const ChrModelInfo& model, std::vector<u32> shown, u32 worn) {
    if (worn == 0)
        return shown;
    const auto hidden = [&](const CustomizationChoice& c) { return (c.hiddenBy & worn) != 0; };
    for (const CustomizationOption& option : model.options) {
        const std::vector<CustomizationChoice>& choices = option.choices;
        const auto now = std::find_if(choices.begin(), choices.end(),
                                      [&](const CustomizationChoice& c) { return Holds(shown, c.id); });
        if (now == choices.end())
            continue;
        auto then = now;
        if (now != choices.begin()) {
            if (hidden(*now) && !now->standsIn)
                then = choices.begin();
        } else {
            then = std::find_if(choices.begin() + 1, choices.end(),
                                [&](const CustomizationChoice& c) { return c.standsIn && hidden(c); });
            if (then == choices.end())
                then = now;
        }
        std::replace(shown.begin(), shown.end(), now->id, then->id);
    }
    return shown;
}

const CreatureLook* CreatureLookOf(const ChrCustomizationTable& tables, std::span<const u32> shown) {
    for (const u32 choice : shown)
        for (const ChoiceElement& e : tables.Elements(choice))
            if (e.displayId != 0 && (e.relatedChoiceId == 0 || Holds(shown, e.relatedChoiceId)))
                return tables.Creature(e.displayId);
    return nullptr;
}

u32 BodyFileOf(const ChrCustomizationTable& tables, const ChrModelInfo& model, std::span<const u32> shown) {
    for (const u32 choice : shown)
        for (const ChoiceElement& e : tables.Elements(choice))
            if (e.bodyFileId != 0)
                return e.bodyFileId;
    return model.modelFileId;
}

std::vector<u32> ChoicesOnFile(const ChrCustomizationTable& tables, const ChrModelInfo& model,
                               std::span<const u32> made, u32 file) {
    std::vector<u32> out(made.begin(), made.end());
    for (const CustomizationOption& option : model.options) {
        const std::vector<CustomizationChoice>& choices = option.choices;
        const auto fits = [&](const CustomizationChoice& c) {
            return BodyFileOf(tables, model, std::span(&c.id, 1)) == file;
        };
        const auto fit = std::find_if(choices.begin(), choices.end(), fits);
        if (fit == choices.end() || std::all_of(choices.begin(), choices.end(), fits))
            continue;
        bool said = fit == choices.begin(); // The first shows unasked.
        for (const CustomizationChoice& c : choices)
            if (!fits(c))
                std::erase(out, c.id);
            else
                said = said || Holds(out, c.id);
        if (!said)
            out.push_back(fit->id);
    }
    return out;
}

std::vector<const ChoiceElement*> ChosenElements(const ChrCustomizationTable& tables,
                                                 std::span<const u32> shown) {
    /// What an element is, and what it fills; the last kind fills nothing.
    static constexpr int kOther = 3;
    const auto fills = [](const ChoiceElement& e) {
        if (e.geoset >= 0)
            return std::pair(0, static_cast<u32>(e.geoset) / 100);
        if (e.materialResourcesId != 0 || e.textureFileId != 0)
            return std::pair(1, e.materialTarget);
        if (e.skinnedGeoset >= 0)
            return std::pair(2, static_cast<u32>(e.skinnedGeoset) / 100);
        return std::pair(kOther, 0u);
    };
    std::vector<const ChoiceElement*> out;
    for (const u32 choice : shown)
        for (const ChoiceElement& e : tables.Elements(choice))
            if (e.relatedChoiceId == 0 || Holds(shown, e.relatedChoiceId))
                out.push_back(&e);
    std::stable_sort(out.begin(), out.end(), [&](const ChoiceElement* a, const ChoiceElement* b) {
        return std::tuple(fills(*a), a->relatedChoiceId == 0, a->row) <
               std::tuple(fills(*b), b->relatedChoiceId == 0, b->row);
    });
    out.erase(std::unique(out.begin(), out.end(),
                          [&](const ChoiceElement* a, const ChoiceElement* b) {
                              return fills(*a) == fills(*b) && fills(*a).first != kOther;
                          }),
              out.end());
    return out;
}

// ============================================================================
// Pictures
// ============================================================================

void SortPastes(std::vector<CompositePaste>& pastes) {
    std::stable_sort(pastes.begin(), pastes.end(), [](const CompositePaste& a, const CompositePaste& b) {
        return std::pair(a.textureType, a.layer) < std::pair(b.textureType, b.layer);
    });
}

std::vector<CompositePaste> PastesOf(const ChrCustomizationTable& tables, const ChrModelInfo& model,
                                     std::span<const ChoiceElement* const> chosen) {
    std::vector<CompositePaste> out;
    for (const ChoiceElement* e : chosen) {
        const u32 file = e->textureFileId != 0         ? e->textureFileId
                         : e->materialResourcesId != 0 ? tables.TextureFileFor(e->materialResourcesId)
                                                       : 0;
        if (file == 0)
            continue;
        for (const CompositeLayer& layer : model.layers)
            if (layer.target == e->materialTarget)
                out.push_back({.textureType = layer.textureType,
                               .layer = layer.layer,
                               .mode = layer.mode,
                               .sectionMask = layer.sectionMask,
                               .textureFileId = file,
                               .target = layer.target});
    }
    SortPastes(out);
    return out;
}

namespace {

struct Rect {
    u32 x = 0, y = 0, w = 0, h = 0;
};

/// @p a of 255 of the way from @p d to @p x, rounded as the client's vector
/// code does it.
u8 Mix(u32 d, u32 x, u32 a) {
    return static_cast<u8>((((255 - a) * d + 127) >> 8) + ((a * x + 127) >> 8));
}

/// @p from of @p source, resampled to @p to of the sheet, through @p put of a
/// pixel of each.
///
/// Nearest rather than bilinear on purpose: every real paste is either 1:1 or a
/// power-of-two reduction, which is what the client's mip walk produces, and a
/// filtered downscale would blur a seam the layout is built to hide.
template <class Put>
void EachPixel(ComposedTexture& sheet, const Rect& to, const SourceImage& source, const Rect& from,
               Put&& put) {
    const u32 w = to.x < sheet.width ? std::min(to.w, sheet.width - to.x) : 0;
    const u32 h = to.y < sheet.height ? std::min(to.h, sheet.height - to.y) : 0;
    std::vector<u32> columns(w);
    for (u32 x = 0; x < w; ++x)
        columns[x] = (from.x + static_cast<u32>(static_cast<u64>(x) * from.w / to.w)) * 4;
    for (u32 y = 0; y < h; ++y) {
        const u32 row = from.y + static_cast<u32>(static_cast<u64>(y) * from.h / to.h);
        const u8* s = &source.rgba[static_cast<usize>(row) * source.width * 4];
        u8* d = &sheet.rgba[(static_cast<usize>(to.y + y) * sheet.width + to.x) * 4];
        for (u32 x = 0; x < w; ++x, d += 4)
            put(d, s + columns[x]);
    }
}

/// `sub_140313350` and what it calls. All but the first two and Over leave the
/// sheet opaque where they went, a see-through pixel of theirs included.
void Paste(ComposedTexture& sheet, const Rect& to, const SourceImage& source, const Rect& from,
           PasteMode mode) {
    if (to.w == 0 || to.h == 0 || from.w == 0 || from.h == 0)
        return;
    const auto blend = [&](auto&& colour) {
        EachPixel(sheet, to, source, from, [&](u8* d, const u8* s) {
            for (int c = 0; c < 3; ++c)
                d[c] = Mix(d[c], colour(u32{d[c]}, u32{s[c]}), s[3]);
            d[3] = 255;
        });
    };
    switch (mode) {
    case PasteMode::Copy:
        EachPixel(sheet, to, source, from, [](u8* d, const u8* s) { std::memcpy(d, s, 4); });
        return;
    case PasteMode::Cut:
        EachPixel(sheet, to, source, from, [](u8* d, const u8* s) {
            if (s[3] > 0x80)
                std::memcpy(d, s, 4);
        });
        return;
    case PasteMode::Add:
        blend([](u32 d, u32 s) { return std::min(255u, d + s); });
        return;
    case PasteMode::Multiply:
        blend([](u32 d, u32 s) { return std::min(255u, (d * s + 128) >> 8); });
        return;
    case PasteMode::Overlay:
        blend([](u32 d, u32 s) {
            return d < 128 ? std::min(255u, s * d >> 7)
                           : 255 - std::min(255u, (255 - s) * (255 - d) >> 7);
        });
        return;
    case PasteMode::Screen:
        blend([](u32 d, u32 s) { return 255 - (((255 - d) * (255 - s) + 127) >> 8); });
        return;
    case PasteMode::Blend:
        blend([](u32, u32 s) { return s; });
        return;
    case PasteMode::Item:
        Paste(sheet, to, source, from, source.oneBitAlpha ? PasteMode::Cut : PasteMode::Blend);
        return;
    case PasteMode::Over:
        EachPixel(sheet, to, source, from, [](u8* d, const u8* s) {
            const u32 a = s[3], under = d[3] * (255 - a) / 255, all = a + under;
            for (int c = 0; all != 0 && c < 3; ++c)
                d[c] = static_cast<u8>((s[c] * a + d[c] * under + all / 2) / all);
            d[3] = static_cast<u8>(all);
        });
        return;
    }
}

} // namespace

std::vector<ComposedTexture> ComposeCharacter(const ChrModelInfo& model,
                                              std::span<const CompositePaste> pastes,
                                              const ImageFetch& fetch) {
    std::vector<ComposedTexture> out;
    if (!fetch)
        return out;

    for (const CompositeTarget& target : model.composites) {
        ComposedTexture sheet{target.textureType, target.width, target.height, {}};
        const Rect whole{0, 0, sheet.width, sheet.height};
        for (const CompositePaste& paste : pastes) {
            if (paste.textureType != target.textureType || paste.sectionMask == 0)
                continue;
            const std::optional<SourceImage> source = fetch(paste.textureFileId);
            if (!source || source->width == 0 || source->height == 0 ||
                source->rgba.size() < static_cast<usize>(source->width) * source->height * 4)
                continue;
            // Allocated on the first layer that actually arrived, so a
            // composite whose every source is missing produces nothing at all
            // rather than a transparent sheet that would blank the model.
            // Zero-filled: the sections no layer covers stay transparent, which
            // is what the client's own scratch buffer holds before the first
            // paste.
            if (sheet.rgba.empty())
                sheet.rgba.assign(static_cast<usize>(sheet.width) * sheet.height * 4, 0);

            // `sub_1402F3020`.
            const Rect all{0, 0, source->width, source->height};
            if (paste.sectionMask < 0) {
                Paste(sheet, whole, *source, all, paste.mode);
                continue;
            }
            for (const TextureSection& section : model.sections) {
                if (section.sectionType >= 63 || (paste.sectionMask >> section.sectionType & 1) == 0)
                    continue;
                if (section.partsMask == 0) {
                    Paste(sheet, {section.x, section.y, section.w, section.h}, *source, all, paste.mode);
                    continue;
                }
                for (const TextureSection& part : model.sections) {
                    if (part.sectionType >= 32 || (section.partsMask >> part.sectionType & 1u) == 0 ||
                        part.x + part.w > sheet.width || part.y + part.h > sheet.height)
                        continue;
                    const auto across = [&](u32 v) { return static_cast<u32>(u64{v} * all.w / sheet.width); };
                    const auto down = [&](u32 v) { return static_cast<u32>(u64{v} * all.h / sheet.height); };
                    Paste(sheet, {part.x, part.y, part.w, part.h}, *source,
                          {across(part.x), down(part.y), across(part.w), down(part.h)}, paste.mode);
                }
            }
        }
        if (!sheet.rgba.empty())
            out.push_back(std::move(sheet));
    }
    return out;
}

} // namespace whiteout::flakes::io::wow
