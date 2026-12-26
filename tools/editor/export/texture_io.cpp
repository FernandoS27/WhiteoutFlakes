// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#include "texture_io.h"

#include "export_text.h"
#include "export_texture_set.h"

#include "renderer/model/model_source_utils.h"
#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/util/path_utf8.h"
#if WDX_ENABLE_D4
#include "io/d4/d4_paths.h"
#include "io/d4/d4_texture.h"
#endif
#if WDX_ENABLE_OVERWATCH
#include "io/ow/ow_texture.h"
#endif

#include <cstdlib>
#include <exception>
#include <fstream>
#include <system_error>
#include <variant>

namespace whiteout::flakes {

namespace {

namespace fs = std::filesystem;
namespace tx = ::whiteout::textures;
namespace wem = ::whiteout::models::wem;

std::string PathOf(const wem::TextureRef& ref) {
    if (const auto* path = std::get_if<wem::TexturePath>(&ref.key)) {
        return path->value;
    }
    return ref.path;
}

std::string CacheKey(const std::string& path) {
    return export_text::Lower(export_text::TrimFixedWidth(path));
}

} // namespace

std::string TextureIdKey(const wem::TextureRef& ref) {
    if (const auto* sno = std::get_if<wem::TextureSnoId>(&ref.key)) {
        return "#" + std::to_string(sno->id);
    }
    if (const auto* fileId = std::get_if<wem::TextureFileDataId>(&ref.key)) {
        return "#" + std::to_string(fileId->value);
    }
    return {};
}

ContentRef ContentRefForKey(std::string_view key) {
    if (key.size() > 1 && key[0] == '#') {
        const std::string digits(key.substr(1));
        return ContentRef::FromFileId(static_cast<u32>(std::strtoul(digits.c_str(), nullptr, 10)));
    }
    return ContentRef::FromPath(std::string(key));
}

ContentRef ContentRefOf(const wem::TextureRef& ref) {
    if (const auto* fileId = std::get_if<wem::TextureFileDataId>(&ref.key)) {
        return ContentRef::FromFileId(fileId->value);
    }
    if (const auto* sno = std::get_if<wem::TextureSnoId>(&ref.key)) {
        return ContentRef::FromFileId(sno->id);
    }
    return ContentRef::FromPath(ref.path);
}

std::optional<TextureFile> ReadTextureFile(io::IContentProvider& provider, const ContentRef& ref) {
    TextureFile file;
    std::optional<std::vector<u8>> bytes = provider.ReadFile(ref, &file.extension);
    if (!bytes || bytes->empty()) {
        return std::nullopt;
    }
    file.bytes = std::move(*bytes);
#if WDX_ENABLE_D4
    // A Diablo IV `.tex` only describes the texture: its mips are in two more
    // files, read as the viewer's texture pump reads them. DecodeTexture
    // takes the bundle.
    if (ref.IsPath() && io::D4IsCascPath(ref.path) && io::D4IsMetaTexture(file.bytes)) {
        std::optional<std::vector<u8>> bundle = io::D4ReadTexture(provider, ref.path, file.bytes);
        if (!bundle)
            return std::nullopt;
        file.bytes = std::move(*bundle);
    }
#endif
#if WDX_ENABLE_OVERWATCH
    if (ref.IsPath() && io::OwIsTexturePath(ref.path)) {
        std::optional<std::vector<u8>> bundle = io::OwReadTexture(provider, ref.path, file.bytes);
        if (!bundle)
            return std::nullopt;
        file.bytes = std::move(*bundle);
    }
#endif
    if (file.extension.empty()) {
        file.extension = renderer::model::SniffTextureExtension(file.bytes);
    }
    return file;
}

TextureDecode DecodeTexture(std::span<const u8> bytes, std::string_view extension) {
    TextureDecode decode;
#if WDX_ENABLE_D4
    if (io::D4UnbundleTexture(bytes)) {
        decode.texture = io::D4DecodeTexture(bytes);
        if (!decode.texture)
            decode.problem = "the Diablo IV texture did not decode";
        return decode;
    }
#endif
#if WDX_ENABLE_OVERWATCH
    if (io::OwIsTextureBundle(bytes)) {
        decode.texture = io::OwDecodeTexture(bytes);
        if (!decode.texture)
            decode.problem = "the Overwatch texture did not decode";
        return decode;
    }
#endif
    const std::string lowered = export_text::Lower(std::string(extension));
    try {
        decode.texture = renderer::model::DispatchTextureParser(
            lowered, [&](auto& parser) { return parser.parse(bytes); });
        if (!decode.texture) {
            decode.problem = "no decoder reads '" + lowered + "'";
        }
    } catch (const std::exception& e) {
        decode.texture.reset();
        decode.problem = std::string("did not decode: ") + e.what();
    }
    return decode;
}

TextureDecode ReadDecodedTexture(io::IContentProvider& provider, const ContentRef& ref) {
    std::optional<TextureFile> file = ReadTextureFile(provider, ref);
    if (!file) {
        return {std::nullopt, "not readable"};
    }
    return DecodeTexture(file->bytes, file->extension);
}

bool WriteFileCreatingDirs(const fs::path& path, std::span<const u8> bytes) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream file(path, std::ios::binary);
    if (file) {
        file.write(reinterpret_cast<const char*>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
    }
    return static_cast<bool>(file);
}

std::optional<std::string> RelativeToModelFolder(const fs::path& file, const fs::path& folder) {
    std::error_code error;
    const fs::path relative = fs::relative(file, folder, error);
    const std::string text = PathToUtf8(relative);
    if (error || relative.empty() || text.rfind("..", 0) == 0 || relative.is_absolute())
        return std::nullopt;
    // Forward slashes, as a listing path is written.
    const std::u8string generic = relative.generic_u8string();
    return std::string(reinterpret_cast<const char*>(generic.data()), generic.size());
}

ExportTextureCache::ExportTextureCache(wem::Document& document, io::IContentProvider* provider)
    : document_(document), provider_(provider) {
    for (u32 i = 0; i < static_cast<u32>(document.textures.size()); ++i) {
        byPath_.emplace(CacheKey(PathOf(document.textures[i])), i);
    }
}

u32 ExportTextureCache::IndexOf(const std::string& path) const {
    const auto it = byPath_.find(CacheKey(path));
    return it == byPath_.end() ? wem::kInvalidIndex : it->second;
}

const tx::Texture* ExportTextureCache::Decode(const std::string& path) {
    const std::string key = CacheKey(path);
    if (key.empty() || provider_ == nullptr) {
        return nullptr;
    }
    auto cached = decoded_.find(key);
    if (cached == decoded_.end()) {
        cached = decoded_
                     .emplace(key, ReadDecodedTexture(*provider_, ContentRef::FromPath(
                                                                      export_text::TrimFixedWidth(path)))
                                       .texture)
                     .first;
    }
    return cached->second.has_value() ? &*cached->second : nullptr;
}

const tx::Texture* ExportTextureCache::DecodeAt(u32 index) {
    return index < document_.textures.size() ? Decode(PathOf(document_.textures[index])) : nullptr;
}

std::string ExportTextureCache::Stem(const std::string& path) const {
    return ExportTextureStem(provider_, export_text::TrimFixedWidth(path));
}

u32 ExportTextureCache::Intern(const std::string& path) {
    const u32 existing = IndexOf(path);
    if (existing != wem::kInvalidIndex) {
        return existing;
    }
    wem::TextureRef ref;
    ref.key = wem::TexturePath{path};
    ref.path = path;
    ref.declaredSpace = wem::ColorSpace::Linear;
    document_.textures.push_back(std::move(ref));
    const u32 index = static_cast<u32>(document_.textures.size() - 1);
    byPath_.emplace(CacheKey(path), index);
    return index;
}

} // namespace whiteout::flakes
