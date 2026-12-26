// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#include "texture_codec.h"

#include <whiteout/textures/blp/writer.h>
#include <whiteout/textures/bmp/writer.h>
#include <whiteout/textures/dds/writer.h>
#include <whiteout/textures/jpeg/writer.h>
#include <whiteout/textures/png/writer.h>
#include <whiteout/textures/tga/writer.h>
#include <whiteout/textures/tiff/writer.h>
#include <whiteout/utils/simple_thread_pool.h>

#include <algorithm>
#include <cstring>
#include <exception>
#include <optional>
#include <stdexcept>
#include <span>
#include <thread>

namespace whiteout::flakes {

namespace {

namespace tx = ::whiteout::textures;

/// Level 0 and every level below it, rebuilt. Why not, when it could not be.
std::optional<std::string> GenerateFullChain(tx::Texture& texture) {
    return texture.generateMipmaps(
        tx::computeMaxMipCount(texture.width(), texture.height(), texture.depth()), &TextureWorkers());
}

/// The mip generator reports rather than throws; an encode that cannot build
/// its chain must not write a file without one.
void ThrowIfFailed(const std::optional<std::string>& error) {
    if (error)
        throw std::runtime_error("mip generation: " + *error);
}

/// @p writer's output for @p texture, or why there is none.
template <typename WriteFn>
EncodedTexture Encode(WriteFn&& write) {
    EncodedTexture out;
    try {
        out.bytes = write();
        if (out.bytes.empty()) {
            out.problem = "the writer produced nothing";
        }
    } catch (const std::exception& e) {
        out.bytes.clear();
        out.problem = e.what();
    }
    return out;
}

/// Whether @p source is already the `.dds` `EncodeGameDds` makes: BC1 or BC3,
/// with its whole chain.
bool IsGameDds(const tx::Texture& source) {
    return source.type() == tx::TextureType::Texture2D &&
           (source.format() == tx::PixelFormat::BC1 || source.format() == tx::PixelFormat::BC3) &&
           source.mipCount() == tx::computeMaxMipCount(source.width(), source.height(), source.depth());
}

/// A BC1 block, the colour half of a BC3 one, BC3's alpha half and each of
/// BC5's two channels are all this long.
constexpr std::size_t kHalfBlockBytes = 8;

/// Into @p encoded, the BC3 made of @p picture, every block of @p source that
/// decodes to exactly what @p picture holds there, level by level: its colour
/// block for the colours, and for the alpha the channel that repeats it (BC3's
/// alpha, either of BC5's two). Such a block has no error at all, which no fit
/// of the same texels can beat.
void KeepSourceBlocks(const tx::Texture& picture, const tx::Texture& source, tx::Texture& encoded) {
    using tx::PixelFormat;
    const PixelFormat from = source.format();
    const bool hasColour = from == PixelFormat::BC1 || from == PixelFormat::BC3;
    if (picture.format() != PixelFormat::RGBA8 || encoded.format() != PixelFormat::BC3 ||
        (!hasColour && from != PixelFormat::BC5) || source.type() != tx::TextureType::Texture2D ||
        source.width() != picture.width() || source.height() != picture.height())
        return;
    const tx::Texture decoded = source.copyAsFormat(PixelFormat::RGBA8, &TextureWorkers());
    const std::size_t sourceBlock = from == PixelFormat::BC1 ? kHalfBlockBytes : 2 * kHalfBlockBytes;
    // Where the decoded source holds the channel BC3's alpha block or BC5's
    // first block is; BC5's second is green.
    const std::size_t firstChannel = from == PixelFormat::BC5 ? 0 : 3;
    const u32 levels = std::min({source.mipCount(), picture.mipCount(), encoded.mipCount()});
    for (u32 level = 0; level < levels; ++level) {
        const u32 width = picture.mipLevel(level).width;
        const u32 height = picture.mipLevel(level).height;
        const std::span<const u8> want = picture.mipData(level);
        const std::span<const u8> have = decoded.mipData(level);
        const std::span<const u8> blocks = source.mipData(level);
        const std::span<u8> out = encoded.mipData(level);
        const u32 blocksWide = (width + 3) / 4;
        const u32 blocksTall = (height + 3) / 4;
        if (have.size() != want.size() || blocks.size() < std::size_t{blocksWide} * blocksTall * sourceBlock)
            return;
        for (u32 by = 0; by < blocksTall; ++by) {
            for (u32 bx = 0; bx < blocksWide; ++bx) {
                bool colour = hasColour;
                bool first = from != PixelFormat::BC1;
                bool second = from == PixelFormat::BC5;
                for (u32 y = by * 4; y < std::min(height, by * 4 + 4); ++y) {
                    for (u32 x = bx * 4; x < std::min(width, bx * 4 + 4); ++x) {
                        const std::size_t at = (std::size_t{y} * width + x) * 4;
                        colour = colour && want[at] == have[at] && want[at + 1] == have[at + 1] &&
                                 want[at + 2] == have[at + 2];
                        first = first && want[at + 3] == have[at + firstChannel];
                        second = second && want[at + 3] == have[at + 1];
                    }
                }
                const std::size_t index = std::size_t{by} * blocksWide + bx;
                const u8* in = blocks.data() + index * sourceBlock;
                u8* to = out.data() + index * 2 * kHalfBlockBytes;
                if (colour) {
                    const u8* c = in + (from == PixelFormat::BC3 ? kHalfBlockBytes : 0);
                    // A BC1 block whose first endpoint is not the greater is
                    // its 3-colour mode, which a BC3 block has none of.
                    if (from == PixelFormat::BC3 || (c[0] | c[1] << 8) > (c[2] | c[3] << 8))
                        std::memcpy(to + kHalfBlockBytes, c, kHalfBlockBytes);
                }
                if (first)
                    std::memcpy(to, in, kHalfBlockBytes);
                else if (second)
                    std::memcpy(to, in + kHalfBlockBytes, kHalfBlockBytes);
            }
        }
    }
}

} // namespace

::whiteout::interfaces::WorkerPool& TextureWorkers() {
    // Never destroyed: its threads would be joined during exit, after other
    // statics they might still touch are gone.
    static auto* const pool =
        new ::whiteout::utils::SimpleThreadPool(std::max(2u, std::thread::hardware_concurrency()));
    return *pool;
}

bool HasAlpha(const tx::Texture& texture) {
    const std::span<const u8> pixels = texture.mipData(0);
    for (std::size_t i = 3; i < pixels.size(); i += 4) {
        if (pixels[i] != 0xFF) {
            return true;
        }
    }
    return false;
}

EncodedTexture EncodeGameDds(const tx::Texture& source) {
    return Encode([&] {
        tx::Texture texture = source;
        // A file that is this already keeps its blocks, and the chain its
        // artist filtered: a block decoded and fitted again is a little
        // further from the picture every time.
        if (IsGameDds(texture)) {
            texture.setSrgb(false);
            tx::dds::Writer writer;
            return writer.write(texture);
        }
        texture.format(tx::PixelFormat::RGBA8);
        const bool alpha = HasAlpha(texture);
        ThrowIfFailed(GenerateFullChain(texture));
        texture.setSrgb(false);
        texture = texture.copyAsFormat(alpha ? tx::PixelFormat::BC3 : tx::PixelFormat::BC1, &TextureWorkers());
        tx::dds::Writer writer;
        return writer.write(texture);
    });
}

namespace {

/// @p source as BLP1, its chain rebuilt unless @p keepChain.
EncodedTexture ClassicBlp(const tx::Texture& source, bool keepChain) {
    return Encode([&] {
        tx::Texture texture = source;
        texture.format(tx::PixelFormat::RGBA8);
        const bool alpha = HasAlpha(texture);
        if (!keepChain)
            ThrowIfFailed(GenerateFullChain(texture));
        // Cleared after the chain, as for a `.dds`. A BLP holds display colour
        // and the writer reads the flag as a request to store linear light, so
        // a baked map (flagged for its mips) came out crushed toward black.
        texture.setSrgb(false);
        tx::blp::SaveOptions options;
        options.version = tx::blp::BlpVersion::BLP1;
        options.encoding = tx::blp::BlpEncoding::Palettized;
        options.alpha = alpha ? tx::blp::BlpAlphaDepth::Eight : tx::blp::BlpAlphaDepth::Zero;
        tx::blp::Writer writer(&TextureWorkers());
        return writer.write(texture, options);
    });
}

} // namespace

EncodedTexture EncodeClassicBlp(const tx::Texture& source) {
    return ClassicBlp(source, false);
}

EncodedTexture EncodeClassicBlp(const BakedTexture& baked) {
    return ClassicBlp(baked.texture,
                      baked.mips == BakedTexture::Mips::Authored && baked.texture.mipCount() > 1);
}

EncodedTexture EncodeBaked(const BakedTexture& baked) {
    std::string note;
    EncodedTexture out = Encode([&] {
        tx::Texture texture = baked.texture;
        switch (baked.mips) {
        case BakedTexture::Mips::Authored:
            if (texture.mipCount() <= 1)
                ThrowIfFailed(GenerateFullChain(texture));
            break;
        case BakedTexture::Mips::Box:
            texture.setKind(tx::TextureKind::Other);
            ThrowIfFailed(GenerateFullChain(texture));
            break;
        case BakedTexture::Mips::ByKind:
            if (texture.kind() == tx::TextureKind::Other)
                note = "declares no channel kinds, so its mips were box-filtered";
            ThrowIfFailed(GenerateFullChain(texture));
            break;
        }
        // Cleared after the chain, not before: a colour channel is filtered in
        // linear light only while the flag says its values are sRGB. It goes
        // for the write because the DDS writer turns it into a DX10 header,
        // and the legacy FourCC is what both games' tools read.
        texture.setSrgb(false);
        tx::Texture encoded = texture.copyAsFormat(baked.format, &TextureWorkers());
        if (baked.blocksFrom != nullptr)
            KeepSourceBlocks(texture, *baked.blocksFrom, encoded);
        tx::dds::Writer writer;
        return writer.write(encoded);
    });
    out.note = std::move(note);
    return out;
}

EncodedTexture EncodeTextureAs(const tx::Texture& source, std::string_view extension) {
    const auto as = [&](tx::Writer&& writer) {
        return Encode([&] {
            tx::Texture texture = source;
            texture.format(tx::PixelFormat::RGBA8);
            return writer.write(texture);
        });
    };
    if (extension == ".png") {
        return as(tx::png::Writer{});
    }
    if (extension == ".tga") {
        return as(tx::tga::Writer{});
    }
    if (extension == ".blp") {
        return as(tx::blp::Writer{});
    }
    if (extension == ".dds") {
        return as(tx::dds::Writer{});
    }
    if (extension == ".bmp") {
        return as(tx::bmp::Writer{});
    }
    if (extension == ".jpg" || extension == ".jpeg") {
        return as(tx::jpeg::Writer{});
    }
    if (extension == ".tif" || extension == ".tiff") {
        return as(tx::tiff::Writer{});
    }
    return {{}, "no writer for '" + std::string(extension) + "'"};
}

EncodedTexture EncodeWarcraftTextureAs(const tx::Texture& source, std::string_view extension) {
    if (extension == ".blp") {
        return EncodeClassicBlp(source);
    }
    if (extension == ".dds") {
        return EncodeGameDds(source);
    }
    return EncodeTextureAs(source, extension);
}

} // namespace whiteout::flakes
