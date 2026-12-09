#include "io/d4/d4_texture.h"

#include "io/d4/d4_paths.h"
#include "whiteout/flakes/content_provider.h"

#include <whiteout/textures/tex/parser.h>

#include <cstring>

namespace whiteout::flakes::io {

namespace {
// "WDX D4 TEX" bundle: magic, three u32 sizes, then the files back to back.
constexpr u8 kBundleMagic[8] = {'W', 'D', 'X', 'D', '4', 'T', 'E', 'X'};
constexpr usize kBundleHeader = sizeof(kBundleMagic) + 3 * sizeof(u32);
} // namespace

bool D4IsMetaTexture(std::span<const u8> bytes) {
    textures::tex::Parser parser;
    return parser.detectKind(bytes) == textures::tex::Parser::FileKind::Diablo4MetaTex;
}

std::vector<u8> D4BundleTexture(std::span<const u8> meta, std::span<const u8> payload,
                                std::span<const u8> paylow) {
    std::vector<u8> out(kBundleHeader + meta.size() + payload.size() + paylow.size());
    u8* p = out.data();
    std::memcpy(p, kBundleMagic, sizeof(kBundleMagic));
    p += sizeof(kBundleMagic);
    for (std::span<const u8> part : {meta, payload, paylow}) {
        const u32 size = static_cast<u32>(part.size());
        std::memcpy(p, &size, sizeof(size));
        p += sizeof(size);
    }
    for (std::span<const u8> part : {meta, payload, paylow}) {
        if (!part.empty())
            std::memcpy(p, part.data(), part.size());
        p += part.size();
    }
    return out;
}

std::optional<D4TextureParts> D4UnbundleTexture(std::span<const u8> bytes) {
    if (bytes.size() < kBundleHeader || std::memcmp(bytes.data(), kBundleMagic, sizeof(kBundleMagic)) != 0)
        return std::nullopt;
    u32 sizes[3];
    std::memcpy(sizes, bytes.data() + sizeof(kBundleMagic), sizeof(sizes));
    const u64 total = u64(sizes[0]) + sizes[1] + sizes[2];
    if (total != bytes.size() - kBundleHeader)
        return std::nullopt;
    D4TextureParts parts;
    usize at = kBundleHeader;
    parts.meta = bytes.subspan(at, sizes[0]);
    at += sizes[0];
    parts.payload = bytes.subspan(at, sizes[1]);
    at += sizes[1];
    parts.paylow = bytes.subspan(at, sizes[2]);
    return parts;
}

std::optional<textures::Texture> D4DecodeTexture(std::span<const u8> bundle) {
    auto parts = D4UnbundleTexture(bundle);
    if (!parts)
        return std::nullopt;
    textures::tex::Parser parser;
    return parser.parse(parts->meta, parts->payload, parts->paylow, nullptr);
}

std::optional<std::vector<u8>> D4ReadTexture(IContentProvider& provider, std::string_view metaPath,
                                             std::span<const u8> meta) {
    std::optional<std::vector<u8>> read;
    if (meta.empty()) {
        read = provider.ReadFile(std::string(metaPath));
        if (!read)
            return std::nullopt;
        meta = *read;
    }
    if (!D4IsMetaTexture(meta))
        return std::nullopt;
    auto tier = [&](std::string_view name) {
        auto bytes = provider.ReadFile(D4TierPath(metaPath, name));
        return bytes ? std::move(*bytes) : std::vector<u8>{};
    };
    std::vector<u8> payload = tier("payload");
    if (payload.empty())
        payload = tier("paymed");
    const std::vector<u8> paylow = tier("paylow");
    return D4BundleTexture(meta, payload, paylow);
}

} // namespace whiteout::flakes::io
