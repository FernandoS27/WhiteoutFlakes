#include "io/wem/wem_profiles.h"

#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/retarget.h>

#include <algorithm>
#include <cctype>
#include <string>

namespace whiteout::flakes::io {

namespace {

// The build flags decide which native models this binary can construct at all.
// Warcraft III is unconditional — the MDX path is the renderer's own — so there
// is no WDX_ENABLE_MDX to consult.
#if WDX_ENABLE_M2
constexpr bool kM2Openable = true;
#else
constexpr bool kM2Openable = false;
#endif
#if WDX_ENABLE_M3
constexpr bool kM3Openable = true;
#else
constexpr bool kM3Openable = false;
#endif

#if WDX_ENABLE_D3
constexpr bool kD3Openable = true;
#else
constexpr bool kD3Openable = false;
#endif

} // namespace

ProductId ProductForWemProfile(wem::ProfileId profile) {
    switch (profile) {
    case wem::ProfileId::Wow:
        return ProductId::Wow;
    case wem::ProfileId::Sc2:
    case wem::ProfileId::Heroes:
        return ProductId::Sc2;
    case wem::ProfileId::Diablo3:
        return ProductId::D3;
    case wem::ProfileId::Generic:
    case wem::ProfileId::Wc3Classic:
    case wem::ProfileId::Wc3Reforged:
    case wem::ProfileId::Wc3Definitive:
    default:
        return ProductId::Wc3;
    }
}

bool WemProfileOpenable(wem::ProfileId profile) {
    switch (profile) {
    case wem::ProfileId::Wc3Classic:
    case wem::ProfileId::Wc3Reforged:
    case wem::ProfileId::Wc3Definitive:
        return true;
    case wem::ProfileId::Generic:
        // Never, and not because of a build flag: `Generic` names no game, so
        // it has no `formatId` and no converter serves it — `MdxConverter`
        // refuses it by name. It is a *source* profile, which is exactly what
        // WemDeriveSource uses it as.
        return false;
    case wem::ProfileId::Wow:
        return kM2Openable;
    case wem::ProfileId::Sc2:
    case wem::ProfileId::Heroes:
        return kM3Openable;
    case wem::ProfileId::Diablo3:
        return kD3Openable;
    default:
        return false;
    }
}

const char* WemProfileUnsupportedReason(wem::ProfileId profile) {
    switch (profile) {
    case wem::ProfileId::Wow:
        return kM2Openable ? "" : "this build has .m2 support compiled out (WDX_ENABLE_M2)";
    case wem::ProfileId::Sc2:
    case wem::ProfileId::Heroes:
        return kM3Openable ? "" : "this build has .m3 support compiled out (WDX_ENABLE_M3)";
    case wem::ProfileId::Diablo3:
        // A build flag now, and only that. Writing SNO *files* is still out of
        // scope (WEM design §18), but a viewer never needed one: `toAppearance`
        // builds the native `Appearances` in memory, which is exactly what the
        // other three profiles do with their format's struct.
        return kD3Openable ? "" : "this build has Diablo III support compiled out (WDX_ENABLE_D3)";
    case wem::ProfileId::Generic:
        return "a generic set names no game; pick the one to open it as";
    default:
        return "";
    }
}

wem::ProfileId WemProfileFromName(const std::string& name) {
    return wem::ProfileFromName(name);
}

wem::ProfileId WemProfileForM3Version(i32 modelVersion) {
    return wem::M3Converter::ProfileForVersion(static_cast<u32>(std::max(modelVersion, 0)));
}

bool WemProfileIsHd(wem::ProfileId profile) {
    return wem::IsWc3Hd(profile);
}

std::optional<Wc3ArtTier> WemProfileArtTier(wem::ProfileId profile) {
    if (profile == wem::ProfileId::Wc3Definitive)
        return Wc3ArtTier::Definitive;
    return std::nullopt;
}

wem::ProfileId Wc3HdProfileForTier(Wc3ArtTier tier) {
    return tier == Wc3ArtTier::Definitive ? wem::ProfileId::Wc3Definitive : wem::ProfileId::Wc3Reforged;
}

wem::ProfileId Wc3WrittenProfile(const wem::Document& document, wem::ProfileId wanted) {
    if (!wem::IsWc3Hd(wanted) || document.carries(wanted))
        return wanted;
    for (const wem::ProfileId declared : document.profiles) {
        if (wem::IsWc3Hd(declared))
            return declared;
    }
    return wanted;
}

bool NameWc3ArtTier(wem::Document& document, Wc3ArtTier tier) {
    const wem::ProfileId wanted = Wc3HdProfileForTier(tier);
    const wem::ProfileId other = wanted == wem::ProfileId::Wc3Definitive ? wem::ProfileId::Wc3Reforged
                                                                         : wem::ProfileId::Wc3Definitive;
    return wem::RenameProfile(document, other, wanted);
}

u32 MdxVersionForWemProfile(wem::ProfileId profile) {
    return wem::MdxFileVersion(profile);
}

u32 M3VersionForWemProfile(wem::ProfileId profile) {
    return wem::IsStarCraft(profile) ? wem::M3Converter::ExportVersionFor(profile) : 0;
}

bool LooksLikeWemPath(const std::filesystem::path& path) {
    std::string ext = path.extension().string();
    for (char& c : ext)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext == ".wem";
}

wem::ProfileId WemDeriveSource(const wem::Document& document, wem::ProfileId target) {
    if (document.carries(target))
        return target;
    // A set of the same shading first: Reforged of Definitive, or the other
    // way, is a copy where any other derive is lossy.
    for (const wem::ProfileId declared : document.profiles) {
        if (wem::SameShading(declared, target))
            return declared;
    }
    if (document.carries(document.defaultProfile))
        return document.defaultProfile;
    for (const wem::ProfileId declared : document.profiles) {
        if (declared != target)
            return declared;
    }
    return wem::ProfileId::Count;
}

std::vector<WemProfileOption> WemProfileOptions(const wem::Document& document) {
    // The union of what every model draws. A document with no models — legal,
    // and what an empty write produces — leaves this zero and every row a
    // derive, which is the honest answer for a file with nothing in it.
    wem::ProfileMask drawn = wem::kNoProfiles;
    for (const wem::Model& model : document.models)
        drawn |= model.drawnProfiles();

    std::vector<WemProfileOption> out;
    out.reserve(static_cast<usize>(wem::ProfileId::Count));
    for (u32 i = 0; i < static_cast<u32>(wem::ProfileId::Count); ++i) {
        const auto profile = static_cast<wem::ProfileId>(i);
        const wem::ProfileDesc& desc = wem::Profile(profile);

        WemProfileOption option;
        option.profile = profile;
        option.name = desc.name;
        option.displayName = desc.displayName;
        option.carried = document.carries(profile);
        option.drawn = wem::HasProfile(drawn, profile);
        option.supported = WemProfileOpenable(profile);
        option.derived = !option.carried;
        option.deriveFrom = option.derived ? WemDeriveSource(document, profile) : profile;
        out.push_back(option);
    }

    // Stable, so two profiles that tie keep registry order — which is the order
    // ProfileId is declared in, and the one a reader of profile.h expects.
    std::stable_sort(out.begin(), out.end(),
                     [](const WemProfileOption& a, const WemProfileOption& b) {
                         const int ra = a.supported ? (a.carried ? 0 : 1) : 2;
                         const int rb = b.supported ? (b.carried ? 0 : 1) : 2;
                         return ra < rb;
                     });
    return out;
}

wem::ProfileId DefaultWemProfile(const wem::Document& document) {
    if (document.carries(document.defaultProfile) && WemProfileOpenable(document.defaultProfile))
        return document.defaultProfile;
    for (const wem::ProfileId declared : document.profiles) {
        if (WemProfileOpenable(declared))
            return declared;
    }
    // A document carrying only `Generic` — a glTF import, or something
    // authored in WEM — derives best into Reforged: its set is PBR and
    // Reforged's `commonKinds` is PBR, so that derive is a near-identity where
    // classic's flattens everything (GLTF_DESIGN §2).
    if (document.profiles.size() == 1 && document.profiles[0] == wem::ProfileId::Generic &&
        WemProfileOpenable(wem::ProfileId::Wc3Reforged)) {
        return wem::ProfileId::Wc3Reforged;
    }
    // Nothing carried is openable. A derive still can be — a build with a
    // format compiled out opening someone else's document is exactly that — so
    // fall through to the option list's own preference rather than refusing.
    for (const WemProfileOption& option : WemProfileOptions(document)) {
        if (option.supported && option.deriveFrom != wem::ProfileId::Count)
            return option.profile;
    }
    return wem::ProfileId::Count;
}

} // namespace whiteout::flakes::io
