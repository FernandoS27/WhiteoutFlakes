#include "io/ow/ow_texture.h"

#include "io/ow/ow_paths.h"
#include "whiteout/flakes/content_provider.h"

#include <whiteout/textures/txtr/parser.h>

#include <cstring>
#include <string>

namespace whiteout::flakes::io {

namespace {
// The bundle: magic, a u32 count, that many u32 sizes, then the files back to
// back, the header first.
constexpr u8 kBundleMagic[8] = {'W', 'D', 'X', 'O', 'W', 'T', 'E', 'X'};
constexpr usize kCountAt = sizeof(kBundleMagic);
constexpr usize kSizesAt = kCountAt + sizeof(u32);

void PutU32(std::vector<u8>& out, usize value) {
    const u32 v = static_cast<u32>(value);
    const auto* bytes = reinterpret_cast<const u8*>(&v);
    out.insert(out.end(), bytes, bytes + sizeof(v));
}

/// The files of a bundle; empty for any other buffer.
std::vector<std::span<const u8>> Unbundle(std::span<const u8> bytes) {
    if (!OwIsTextureBundle(bytes))
        return {};
    u32 count = 0;
    std::memcpy(&count, bytes.data() + kCountAt, sizeof(count));
    if (count == 0 || count > (bytes.size() - kSizesAt) / sizeof(u32))
        return {};
    std::vector<std::span<const u8>> parts;
    usize at = kSizesAt + usize(count) * sizeof(u32);
    for (u32 i = 0; i < count; ++i) {
        u32 size = 0;
        std::memcpy(&size, bytes.data() + kSizesAt + usize(i) * sizeof(u32), sizeof(size));
        if (size > bytes.size() - at)
            return {};
        parts.push_back(bytes.subspan(at, size));
        at += size;
    }
    return parts;
}
} // namespace

bool OwIsTexturePath(std::string_view path) {
    return ow::assetType(OwGuidOfPath(path)) == ow::AssetType::Texture;
}

std::optional<std::vector<u8>> OwReadTexture(IContentProvider& provider, std::string_view path,
                                             std::span<const u8> header) {
    std::optional<std::vector<u8>> read;
    if (header.empty()) {
        read = provider.ReadFile(std::string(path));
        if (!read || read->empty())
            return std::nullopt;
        header = *read;
    }
    std::vector<std::vector<u8>> payloads;
    for (const ow::Guid guid : textures::txtr::Parser::payloadGuids(header, OwGuidOfPath(path))) {
        auto bytes = provider.ReadFile(OwAssetPath(guid));
        if (bytes && !bytes->empty())
            payloads.push_back(std::move(*bytes));
    }
    std::vector<u8> out(std::begin(kBundleMagic), std::end(kBundleMagic));
    PutU32(out, 1 + payloads.size());
    PutU32(out, header.size());
    for (const std::vector<u8>& payload : payloads)
        PutU32(out, payload.size());
    out.insert(out.end(), header.begin(), header.end());
    for (const std::vector<u8>& payload : payloads)
        out.insert(out.end(), payload.begin(), payload.end());
    return out;
}

bool OwIsTextureBundle(std::span<const u8> bytes) {
    return bytes.size() >= kSizesAt &&
           std::memcmp(bytes.data(), kBundleMagic, sizeof(kBundleMagic)) == 0;
}

std::optional<textures::Texture> OwDecodeTexture(std::span<const u8> bundle) {
    const std::vector<std::span<const u8>> parts = Unbundle(bundle);
    if (parts.empty())
        return std::nullopt;
    textures::txtr::Parser parser;
    return parser.parse(parts.front(), std::span(parts).subspan(1), nullptr);
}

} // namespace whiteout::flakes::io
