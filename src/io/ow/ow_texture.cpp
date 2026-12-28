#include "io/ow/ow_texture.h"

#include "io/ow/ow_paths.h"
#include "whiteout/flakes/content_provider.h"

#include <whiteout/textures/txtr/parser.h>

#include <algorithm>
#include <charconv>
#include <cstring>
#include <string>

namespace whiteout::flakes::io {

namespace {
// The bundle: magic, a u32 count, that many u32 sizes, then the files back to
// back, the header first.
constexpr u8 kBundleMagic[8] = {'W', 'D', 'X', 'O', 'W', 'T', 'E', 'X'};
constexpr usize kCountAt = sizeof(kBundleMagic);
/// What is made of whole textures, whose files are bundles.
struct Form {
    u8 magic[8];
    std::string_view folder;
};
constexpr Form kStack{{'W', 'D', 'X', 'O', 'W', 'S', 'T', 'K'}, "overwatch-stack/"};
constexpr Form kPile{{'W', 'D', 'X', 'O', 'W', 'P', 'I', 'L'}, "overwatch-pile/"};
constexpr Form kNumbers{{'W', 'D', 'X', 'O', 'W', 'N', 'U', 'M'}, "overwatch-numbers/"};
constexpr const Form* kForms[] = {&kStack, &kPile, &kNumbers};
constexpr std::string_view kMadeExtension = ".txtrs";
constexpr usize kMostLayers = 64;
constexpr usize kSizesAt = kCountAt + sizeof(u32);

void PutU32(std::vector<u8>& out, usize value) {
    const u32 v = static_cast<u32>(value);
    const auto* bytes = reinterpret_cast<const u8*>(&v);
    out.insert(out.end(), bytes, bytes + sizeof(v));
}

bool StartsWith(std::span<const u8> bytes, const u8 (&magic)[8]) {
    return bytes.size() >= kSizesAt && std::memcmp(bytes.data(), magic, sizeof(magic)) == 0;
}

std::vector<u8> Bundle(const u8 (&magic)[8], std::span<const std::span<const u8>> files) {
    std::vector<u8> out(std::begin(magic), std::end(magic));
    PutU32(out, files.size());
    for (const std::span<const u8> file : files)
        PutU32(out, file.size());
    for (const std::span<const u8> file : files)
        out.insert(out.end(), file.begin(), file.end());
    return out;
}

/// The files of a bundle or a stack; empty for any other buffer.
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

bool Names(std::string_view path, const Form& form) {
    return path.size() > form.folder.size() + kMadeExtension.size() && path.starts_with(form.folder) &&
           path.ends_with(kMadeExtension);
}

std::string PathOf(const Form& form, std::span<const ow::Guid> files) {
    std::string out(form.folder);
    for (const ow::Guid guid : files) {
        char digits[17];
        const auto end = std::to_chars(digits, digits + sizeof(digits), guid, 16).ptr;
        if (out.size() > form.folder.size())
            out += '+';
        out.append(digits, end);
    }
    return out.append(kMadeExtension);
}

/// The textures such a path names.
std::vector<ow::Guid> FilesOf(std::string_view path, const Form& form) {
    path.remove_prefix(form.folder.size());
    path.remove_suffix(kMadeExtension.size());
    std::vector<ow::Guid> out;
    while (!path.empty() && out.size() < kMostLayers) {
        ow::Guid guid = 0;
        const auto [end, error] = std::from_chars(path.data(), path.data() + path.size(), guid, 16);
        if (error != std::errc() || guid == 0)
            return {};
        out.push_back(guid);
        path.remove_prefix(static_cast<usize>(end - path.data()));
        if (!path.empty())
            path.remove_prefix(1);
    }
    return out;
}

std::optional<std::vector<u8>> ReadMade(IContentProvider& provider, std::string_view path, const Form& form) {
    std::vector<std::vector<u8>> files;
    for (const ow::Guid guid : FilesOf(path, form)) {
        auto file = OwReadTexture(provider, OwAssetPath(guid));
        if (!file)
            return std::nullopt;
        files.push_back(std::move(*file));
    }
    if (files.empty())
        return std::nullopt;
    return Bundle(form.magic, std::vector<std::span<const u8>>(files.begin(), files.end()));
}

/// The one texture a pile or numbers are made of; not of another such.
std::optional<textures::Texture> DecodeOnly(std::span<const u8> made) {
    const std::vector<std::span<const u8>> parts = Unbundle(made);
    if (parts.size() != 1 || !StartsWith(parts.front(), kBundleMagic))
        return std::nullopt;
    return OwDecodeTexture(parts.front());
}

std::optional<textures::Texture> DecodePile(std::span<const u8> pile) {
    auto from = DecodeOnly(pile);
    if (!from || from->mipCount() == 0)
        return std::nullopt;
    from->format(textures::PixelFormat::RGBA8);
    const u32 layers = std::max(from->layerCount(), 1u);
    textures::Texture out = textures::Texture::create2D(textures::PixelFormat::RGBA8, from->width(),
                                                        from->height() * layers, 1);
    const auto dst = out.mipData(0);
    usize at = 0;
    for (u32 i = 0; i < layers; ++i) {
        const auto src = from->mipData(0, i);
        if (src.size() > dst.size() - at)
            return std::nullopt;
        std::memcpy(dst.data() + at, src.data(), src.size());
        at += src.size();
    }
    return out;
}

std::optional<textures::Texture> DecodeNumbers(std::span<const u8> numbers) {
    auto out = DecodeOnly(numbers);
    if (out)
        out->format(textures::PixelFormat::RGBA8);
    return out;
}

std::optional<textures::Texture> DecodeStack(std::span<const u8> stack) {
    std::vector<textures::Texture> layers;
    const std::vector<std::span<const u8>> parts = Unbundle(stack);
    for (const std::span<const u8> part : parts) {
        auto layer = StartsWith(part, kBundleMagic) ? OwDecodeTexture(part) : std::nullopt;
        if (layer && parts.size() == 1 && layer->layerCount() > 1)
            return layer;
        if (!layer || layer->layerCount() != 1 || layer->mipCount() == 0)
            return std::nullopt;
        layers.push_back(std::move(*layer));
    }
    if (layers.empty())
        return std::nullopt;
    // Of one size and format, as nearly all of them are: the larger ones without their
    // largest mips.
    const textures::Texture& least = *std::ranges::min_element(
        layers, {}, [](const textures::Texture& t) { return t.width(); });
    const u32 width = least.width(), height = least.height();
    const textures::PixelFormat format = least.format();
    std::vector<u32> skipped;
    u32 mips = least.mipCount();
    for (textures::Texture& layer : layers) {
        u32 skip = 0;
        while (skip + 1 < layer.mipCount() && (layer.width() >> skip) > width)
            ++skip;
        if ((layer.width() >> skip) != width || (layer.height() >> skip) != height)
            return std::nullopt;
        if (layer.format() != format)
            layer.format(format);
        skipped.push_back(skip);
        mips = std::min(mips, layer.mipCount() - skip);
    }
    // One layer alone would be no array to a graphics device.
    const u32 count = std::max<u32>(static_cast<u32>(layers.size()), 2);
    textures::Texture out = textures::Texture::create2DArray(format, width, height, count, mips);
    out.setSrgb(least.isSrgb());
    for (u32 i = 0; i < count; ++i) {
        const usize from = std::min<usize>(i, layers.size() - 1);
        for (u32 mip = 0; mip < mips; ++mip) {
            const auto src = layers[from].mipData(mip + skipped[from]);
            const auto dst = out.mipData(mip, i);
            if (src.size() != dst.size())
                return std::nullopt;
            std::memcpy(dst.data(), src.data(), src.size());
        }
    }
    return out;
}
} // namespace

std::string OwStackPath(std::span<const ow::Guid> layers) {
    return PathOf(kStack, layers);
}

std::string OwPilePath(ow::Guid texture) {
    return PathOf(kPile, {&texture, 1});
}

std::string OwNumbersPath(ow::Guid texture) {
    return PathOf(kNumbers, {&texture, 1});
}

bool OwIsStackPath(std::string_view path) {
    return Names(path, kStack);
}

bool OwIsMadePath(std::string_view path) {
    return std::ranges::any_of(kForms, [&](const Form* form) { return Names(path, *form); });
}

bool OwIsTexturePath(std::string_view path) {
    if (OwIsMadePath(path))
        return true;
    const ow::AssetType type = ow::assetType(OwGuidOfPath(path));
    return type == ow::AssetType::Texture || type == ow::AssetType::LocalizedTexture;
}

std::optional<std::vector<u8>> OwReadTexture(IContentProvider& provider, std::string_view path,
                                             std::span<const u8> header) {
    for (const Form* form : kForms)
        if (Names(path, *form))
            return ReadMade(provider, path, *form);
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
    std::vector<std::span<const u8>> files{header};
    files.insert(files.end(), payloads.begin(), payloads.end());
    return Bundle(kBundleMagic, files);
}

bool OwIsTextureBundle(std::span<const u8> bytes) {
    return StartsWith(bytes, kBundleMagic) ||
           std::ranges::any_of(kForms, [&](const Form* form) { return StartsWith(bytes, form->magic); });
}

bool OwIsStackBundle(std::span<const u8> bytes) {
    return StartsWith(bytes, kStack.magic);
}

bool OwIsNumbersBundle(std::span<const u8> bytes) {
    return StartsWith(bytes, kNumbers.magic);
}

std::optional<textures::Texture> OwDecodeTexture(std::span<const u8> bundle) {
    if (OwIsStackBundle(bundle))
        return DecodeStack(bundle);
    if (StartsWith(bundle, kPile.magic))
        return DecodePile(bundle);
    if (OwIsNumbersBundle(bundle))
        return DecodeNumbers(bundle);
    const std::vector<std::span<const u8>> parts = Unbundle(bundle);
    if (parts.empty())
        return std::nullopt;
    textures::txtr::Parser parser;
    return parser.parse(parts.front(), std::span(parts).subspan(1), nullptr);
}

} // namespace whiteout::flakes::io
