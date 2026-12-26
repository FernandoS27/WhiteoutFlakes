#include "io/wem/interchange_import.h"

#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/fbx/fbx.h>
#include <whiteout/models/fbx/scene.h>
#include <whiteout/models/gltf/parser.h>
#include <whiteout/models/obj/parser.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/fbx_converter.h>
#include <whiteout/models/wem/obj_converter.h>
#include <whiteout/models/wem/retarget.h>
#include <whiteout/textures/blp/parser.h>
#include <whiteout/textures/bmp/parser.h>
#include <whiteout/textures/dds/parser.h>
#include <whiteout/textures/jpeg/parser.h>
#include <whiteout/textures/png/parser.h>
#include <whiteout/textures/png/writer.h>
#include <whiteout/textures/tga/parser.h>
#include <whiteout/textures/tiff/parser.h>

#if WDX_ENABLE_D2R
#include "io/d2r/d2r_paths.h"
#include <whiteout/textures/d2r_texture/parser.h>
#endif

#if WDX_ENABLE_OVERWATCH
#include "io/ow/ow_wem_maps.h"
#endif

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <mutex>
#include <system_error>
#include <unordered_map>

namespace whiteout::flakes::io {

namespace {

namespace wem = ::whiteout::models::wem;
namespace obj = ::whiteout::models::obj;
namespace fbx = ::whiteout::models::fbx;
namespace gltf = ::whiteout::models::gltf;

std::string LowerExtension(const std::filesystem::path& path) {
    std::string ext = PathToUtf8(path.extension());
    for (char& c : ext)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext;
}

std::optional<std::vector<::whiteout::u8>> ReadWholeFile(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return std::nullopt;
    std::vector<::whiteout::u8> bytes((std::istreambuf_iterator<char>(file)),
                                      std::istreambuf_iterator<char>());
    return bytes;
}

/// Forward slashes, as every texture path the renderer resolves is spelled.
std::string Slashed(std::string path) {
    for (char& c : path) {
        if (c == '\\')
            c = '/';
    }
    return path;
}

bool IsAbsolute(const std::string& path) {
    return (!path.empty() && (path[0] == '/' || path[0] == '\\')) ||
           (path.size() > 1 && path[1] == ':');
}

/// The folder part of a relative path, with its trailing slash; empty for none.
std::string FolderOf(const std::string& path) {
    const std::size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? std::string() : path.substr(0, slash + 1);
}

/// The file part of a slashed path.
std::string BaseName(const std::string& path) {
    const std::size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

/// A glTF URI's `%XX` escapes, decoded.
std::string PercentDecoded(const std::string& uri) {
    const auto hex = [](char c) {
        return c <= '9' ? c - '0' : (std::tolower(static_cast<unsigned char>(c)) - 'a' + 10);
    };
    std::string out;
    for (std::size_t i = 0; i < uri.size(); ++i) {
        if (uri[i] == '%' && i + 2 < uri.size() && std::isxdigit(static_cast<unsigned char>(uri[i + 1])) &&
            std::isxdigit(static_cast<unsigned char>(uri[i + 2]))) {
            out.push_back(static_cast<char>(hex(uri[i + 1]) * 16 + hex(uri[i + 2])));
            i += 2;
        } else {
            out.push_back(uri[i]);
        }
    }
    return out;
}

// ---- the embedded-image cache (FBX_OBJ_DESIGN §6) ---------------------------
//
// An image a file carries inside itself is written out once, to a folder of
// that file's own under the temp directory — never beside the user's file —
// and the texture refers to it there, so the content provider reads it like
// any other file.

/// The cache folder of the file whose bytes are @p file: named by an FNV-1a of
/// them, so a file's images are written once and no two files share a folder.
std::filesystem::path EmbeddedFolder(std::span<const ::whiteout::u8> file) {
    ::whiteout::u64 hash = 1469598103934665603ull;
    for (const ::whiteout::u8 byte : file) {
        hash ^= byte;
        hash *= 1099511628211ull;
    }
    std::error_code ec;
    const std::filesystem::path temp = std::filesystem::temp_directory_path(ec);
    if (ec)
        return {};
    char key[17];
    std::snprintf(key, sizeof(key), "%016llx", static_cast<unsigned long long>(hash));
    return temp / "WhiteoutFlakes" / "embedded" / key;
}

/// The extension an image's own bytes call for; the renderer decodes by it.
std::string MagicExtension(std::span<const ::whiteout::u8> image) {
    const auto starts = [&](std::string_view magic) {
        return image.size() >= magic.size() && std::memcmp(image.data(), magic.data(), magic.size()) == 0;
    };
    if (starts("\x89PNG"))
        return ".png";
    if (starts("\xFF\xD8\xFF"))
        return ".jpg";
    if (starts("DDS "))
        return ".dds";
    if (starts("BLP1") || starts("BLP2"))
        return ".blp";
    if (starts(std::string_view("II*\0", 4)) || starts(std::string_view("MM\0*", 4)))
        return ".tif";
    if (starts("BM"))
        return ".bmp";
    return {};
}

/// Writes @p image for document texture @p texture as `<index>_<name>` in
/// @p folder (unless that file is already there) and points the texture at it.
bool PlaceEmbedded(wem::Document& document, ::whiteout::u32 texture, const std::filesystem::path& folder,
                   std::span<const ::whiteout::u8> image, wem::Diagnostics& diagnostics) {
    if (folder.empty() || texture >= document.textures.size() || image.empty())
        return false;
    std::string name = BaseName(Slashed(document.textures[texture].path));
    for (char& c : name) {
        if (static_cast<unsigned char>(c) < 0x20 || std::strchr("<>:\"\\|?*", c) != nullptr)
            c = '_';
    }
    if (name.empty())
        name = "image";
    // Named for what the bytes are: a glTF image name need carry no extension,
    // and an FBX's may be stale.
    const std::string magic = MagicExtension(image);
    std::string ext = PathToUtf8(FsPathFromUtf8(name).extension());
    for (char& c : ext)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (ext == ".jpeg")
        ext = ".jpg";
    else if (ext == ".tiff")
        ext = ".tif";
    if (!magic.empty() && ext != magic)
        name += magic;
    const std::filesystem::path path = folder / FsPathFromUtf8(std::to_string(texture) + "_" + name);

    std::error_code ec;
    if (!(std::filesystem::exists(path, ec) && std::filesystem::file_size(path, ec) == image.size())) {
        std::filesystem::create_directories(folder, ec);
        std::ofstream file(path, std::ios::binary);
        file.write(reinterpret_cast<const char*>(image.data()), static_cast<std::streamsize>(image.size()));
        if (!file) {
            diagnostics.warn(wem::DiagCode::TextureUnresolved,
                             "embedded image '" + name + "' could not be written to " + PathToUtf8(path));
            return false;
        }
    }
    const std::string where = Slashed(PathToUtf8(path));
    document.textures[texture].path = where;
    document.textures[texture].key = wem::TexturePath{where};
    return true;
}

/// The import as a document in centimetres: @p units says what the file's
/// numbers are in and what the converter already read them as.
std::shared_ptr<WemDocument> Finish(wem::Result<wem::Document> imported, std::string name,
                                    const char* format, FileUnits units) {
    if (!imported.ok()) {
        std::fprintf(stderr, "[%s] '%s' did not import:\n%s", format, name.c_str(),
                     DescribeWemDiagnostics(imported.diagnostics).c_str());
        return nullptr;
    }
    auto out = std::make_shared<WemDocument>();
    out->document = imported.take();
    out->diagnostics = std::move(imported.diagnostics);
    out->name = std::move(name);
    out->units = units;
    ReadUnitsAs(*out, units.stated);
    return out;
}

} // namespace

SiblingReader FolderReader(const std::filesystem::path& folder) {
    return [folder](const std::string& relative) {
        return ReadWholeFile(IsAbsolute(relative) ? FsPathFromUtf8(relative)
                                                  : folder / FsPathFromUtf8(relative));
    };
}

SiblingReader ProviderReader(IContentProvider& provider, const ContentRef& ref) {
    const std::string folder = ref.IsPath() ? FolderOf(Slashed(ref.path)) : std::string();
    return [&provider, folder](const std::string& relative) {
        return provider.ReadFile(ContentRef::FromPath(folder + Slashed(relative)));
    };
}

// ---- OBJ ---------------------------------------------------------------------

bool LooksLikeObjPath(const std::filesystem::path& path) {
    return LowerExtension(path) == ".obj";
}

std::shared_ptr<WemDocument> ParseObjDocument(std::span<const ::whiteout::u8> data,
                                              std::string name,
                                              const SiblingReader& readSibling) {
    const obj::ParseOutcome parsed = obj::Parser::FromText(
        std::string_view(reinterpret_cast<const char*>(data.data()), data.size()));
    if (!parsed.ok()) {
        std::fprintf(stderr, "[obj] '%s' did not parse: %s\n", name.c_str(),
                     parsed.error.c_str());
        return nullptr;
    }

    // Every library the file names, merged; a library in another folder has
    // its maps restated relative to the model's, so the provider finds them.
    obj::MaterialLibrary library;
    wem::Diagnostics libraryNotes;
    for (const std::string& file : parsed.asset->materialLibraries) {
        const std::string relative = Slashed(file);
        std::optional<std::vector<::whiteout::u8>> bytes =
            readSibling ? readSibling(relative) : std::nullopt;
        if (!bytes) {
            libraryNotes.warn(wem::DiagCode::TextureUnresolved,
                              "material library '" + file + "' was not found beside the model");
            continue;
        }
        obj::MtlParseOutcome materials = obj::Parser::MaterialsFromText(std::string_view(
            reinterpret_cast<const char*>(bytes->data()), bytes->size()));
        for (const std::string& warning : materials.warnings)
            libraryNotes.warn(wem::DiagCode::Unspecified, file + ": " + warning);
        const std::string folder = IsAbsolute(relative) ? std::string() : FolderOf(relative);
        for (obj::Material& material : materials.library.materials) {
            if (library.find(material.name) != nullptr)
                continue; // The first library to name it speaks for it.
            for (obj::TextureMap* map :
                 {&material.diffuseMap, &material.specularMap, &material.exponentMap,
                  &material.dissolveMap, &material.emissiveMap, &material.bumpMap,
                  &material.normalMap, &material.roughnessMap, &material.metallicMap}) {
                if (!map->present())
                    continue;
                map->file = Slashed(map->file);
                if (!IsAbsolute(map->file))
                    map->file = folder + map->file;
            }
            library.materials.push_back(std::move(material));
        }
    }

    const wem::ObjConverter converter;
    wem::Result<wem::Document> imported = converter.fromObj(*parsed.asset, &library);
    for (const std::string& warning : parsed.warnings)
        imported.diagnostics.warn(wem::DiagCode::Unspecified, warning);
    imported.diagnostics.append(libraryNotes);
    if (imported.ok())
        imported->name = name;
    // Nothing in an OBJ says what its numbers measure.
    const f64 assumed = wem::CentimetresPer(kObjAssumedUnit);
    return Finish(std::move(imported), std::move(name), "obj", FileUnits{UnitSource::Assumed, assumed, 1.0});
}

std::shared_ptr<WemDocument> ParseObjFile(const std::filesystem::path& path) {
    const std::optional<std::vector<::whiteout::u8>> bytes = ReadWholeFile(path);
    if (!bytes || bytes->empty())
        return nullptr;
    return ParseObjDocument(*bytes, PathToUtf8(path.filename()),
                            FolderReader(path.parent_path()));
}

// ---- FBX ---------------------------------------------------------------------

SiblingProbe FolderProbe(const std::filesystem::path& folder) {
    return [folder](const std::string& relative) {
        std::error_code ec;
        const std::filesystem::path path =
            IsAbsolute(relative) ? FsPathFromUtf8(relative) : folder / FsPathFromUtf8(relative);
        return std::filesystem::is_regular_file(path, ec);
    };
}

bool LooksLikeFbx(std::span<const ::whiteout::u8> data) {
    static constexpr char kMagic[] = "Kaydara FBX Binary  ";
    return data.size() >= sizeof(kMagic) && std::memcmp(data.data(), kMagic, sizeof(kMagic) - 1) == 0;
}

bool LooksLikeFbxPath(const std::filesystem::path& path) {
    return LowerExtension(path) == ".fbx";
}

std::shared_ptr<WemDocument> ParseFbxDocument(std::span<const ::whiteout::u8> data, std::string name,
                                              const SiblingProbe& probe,
                                              const ParseCancelled& cancelled) {
    fbx::ReadOutcome read = fbx::Read(data);
    if (!read.ok()) {
        std::fprintf(stderr, "[fbx] '%s' did not read: %s\n", name.c_str(), read.error.c_str());
        return nullptr;
    }
    fbx::SceneOutcome scene = fbx::Scene::Build(std::move(*read.file));
    if (!scene.ok()) {
        std::fprintf(stderr, "[fbx] '%s' did not read: %s\n", name.c_str(), scene.error.c_str());
        return nullptr;
    }
    const wem::FbxConverter converter;
    wem::FbxReadOptions options;
    options.cancelled = cancelled;
    wem::Result<wem::FbxImport> imported = converter.fromFbx(*scene.scene, options);
    if (cancelled && cancelled())
        return nullptr;
    for (const std::string& warning : read.warnings)
        imported.diagnostics.warn(wem::DiagCode::Unspecified, warning);
    for (const std::string& warning : scene.warnings)
        imported.diagnostics.warn(wem::DiagCode::Unspecified, warning);
    wem::Result<wem::Document> out;
    out.diagnostics = std::move(imported.diagnostics);
    if (!imported.ok())
        return Finish(std::move(out), std::move(name), "fbx", {});
    wem::FbxImport fbxImport = imported.take();
    wem::Document& document = fbxImport.document;
    const auto point = [&](::whiteout::u32 texture, const std::string& path) {
        document.textures[texture].path = path;
        document.textures[texture].key = wem::TexturePath{path};
    };

    // An embedded image is what the file meant, whatever lies beside it.
    std::vector<bool> placed(document.textures.size(), false);
    if (!fbxImport.media.empty()) {
        const std::filesystem::path folder = EmbeddedFolder(data);
        for (const wem::FbxMedia& media : fbxImport.media) {
            if (media.texture < placed.size() && !placed[media.texture])
                placed[media.texture] =
                    PlaceEmbedded(document, media.texture, folder,
                                  std::span<const ::whiteout::u8>(
                                      reinterpret_cast<const ::whiteout::u8*>(media.bytes.data()), media.bytes.size()),
                                  out.diagnostics);
        }
    }

    // The rest as the SDK looks: as spelled relative to the file, as spelled
    // absolutely, by bare name beside it, and in its `<stem>.fbm` folder.
    if (probe) {
        const std::string stem = PathToUtf8(FsPathFromUtf8(BaseName(Slashed(name))).stem());
        for (::whiteout::u32 t = 0; t < document.textures.size() && t < fbxImport.sources.size(); ++t) {
            if (placed[t])
                continue;
            const wem::FbxTextureSource& source = fbxImport.sources[t];
            const std::string bare = BaseName(!source.relative.empty() ? source.relative : source.absolute);
            std::vector<std::string> candidates;
            for (const std::string& c : {source.relative, source.absolute, bare,
                                         stem.empty() || bare.empty() ? std::string() : stem + ".fbm/" + bare}) {
                if (!c.empty())
                    candidates.push_back(c);
            }
            if (candidates.empty())
                continue;
            const auto found = std::find_if(candidates.begin(), candidates.end(), probe);
            if (found != candidates.end()) {
                point(t, *found);
            } else {
                out.diagnostics.warn(wem::DiagCode::TextureUnresolved,
                                     "texture '" + candidates.front() + "' was not found beside the model");
            }
        }
    }

    document.name = name;
    out.value = std::move(document);
    // The converter restated the file's declared unit as centimetres.
    const f64 declared = fbxImport.unitScaleFactor > 0.0 ? fbxImport.unitScaleFactor : 1.0;
    return Finish(std::move(out), std::move(name), "fbx", FileUnits{UnitSource::Declared, declared, declared});
}

std::shared_ptr<WemDocument> ParseFbxFile(const std::filesystem::path& path,
                                          const ParseCancelled& cancelled) {
    const std::optional<std::vector<::whiteout::u8>> bytes = ReadWholeFile(path);
    if (!bytes || bytes->empty())
        return nullptr;
    return ParseFbxDocument(*bytes, PathToUtf8(path.filename()), FolderProbe(path.parent_path()), cancelled);
}

// ---- glTF --------------------------------------------------------------------

std::shared_ptr<WemDocument> ParseGltfDocument(std::span<const ::whiteout::u8> data, std::string name,
                                               const SiblingReader& readSibling) {
    gltf::ParseOptions options;
    if (readSibling) {
        // A buffer is read here; an image is the content provider's to read by
        // its path, like every other texture.
        options.resolveUri = [&readSibling](const std::string& uri, std::vector<::whiteout::u8>& out) {
            const std::string path = PercentDecoded(Slashed(uri));
            const std::string ext = LowerExtension(FsPathFromUtf8(path));
            for (const char* image : {".png", ".jpg", ".jpeg", ".dds", ".tga", ".blp", ".tif", ".tiff", ".webp", ".ktx2"}) {
                if (ext == image)
                    return false;
            }
            std::optional<std::vector<::whiteout::u8>> bytes = readSibling(path);
            if (!bytes)
                return false;
            out = std::move(*bytes);
            return true;
        };
    }
    gltf::ParseOutcome parsed = gltf::Parser::FromBytes(data, options);
    if (!parsed.ok()) {
        std::fprintf(stderr, "[gltf] '%s' did not parse: %s\n", name.c_str(), parsed.error.c_str());
        return nullptr;
    }
    const gltf::Asset& asset = *parsed.asset;
    const wem::GltfConverter converter;
    wem::Result<wem::Document> imported = converter.fromGltf(asset);
    for (const std::string& warning : parsed.warnings)
        imported.diagnostics.warn(wem::DiagCode::Unspecified, warning);
    if (imported.ok()) {
        wem::Document& document = *imported.value;
        // An external image's URI names its file percent-escaped.
        for (wem::TextureRef& ref : document.textures) {
            if (ref.path.find('%') != std::string::npos) {
                ref.path = PercentDecoded(ref.path);
                ref.key = wem::TexturePath{ref.path};
            }
        }
        std::filesystem::path folder;
        for (::whiteout::u32 i = 0; i < asset.images.size(); ++i) {
            const gltf::Image& image = asset.images[i];
            if (image.data.empty() || !image.uri.empty())
                continue;
            const std::string path = wem::GltfConverter::ImagePath(asset, i);
            for (::whiteout::u32 t = 0; t < document.textures.size(); ++t) {
                if (document.textures[t].path != path)
                    continue;
                if (folder.empty())
                    folder = EmbeddedFolder(data);
                PlaceEmbedded(document, t, folder, image.data, imported.diagnostics);
                break;
            }
        }
    }
    // glTF is in metres by definition (GLTF_DESIGN §3).
    const f64 metres = wem::CentimetresPer(wem::LengthUnit::Metre);
    return Finish(std::move(imported), std::move(name), "gltf", FileUnits{UnitSource::Format, metres, 1.0});
}

// ---- after the derive --------------------------------------------------------

namespace {

/// A texture by its own magic: the formats an interchange file names.
std::optional<::whiteout::textures::Texture> DecodeImage(std::span<const ::whiteout::u8> bytes) {
    namespace tx = ::whiteout::textures;
    const std::string ext = MagicExtension(bytes);
    if (ext == ".png")
        return tx::png::Parser().parse(bytes);
    if (ext == ".jpg")
        return tx::jpeg::Parser().parse(bytes);
    if (ext == ".dds")
        return tx::dds::Parser().parse(bytes);
    if (ext == ".blp")
        return tx::blp::Parser().parse(bytes);
    if (ext == ".tif")
        return tx::tiff::Parser().parse(bytes);
    if (ext == ".bmp")
        return tx::bmp::Parser().parse(bytes);
    // TGA has no magic; it is the one left.
    return tx::tga::Parser().parse(bytes);
}

/// One unpacked map's red channel, RGBA8, or nothing.
struct ScalarMap {
    std::optional<::whiteout::textures::Texture> texture;

    float at(::whiteout::u32 x, ::whiteout::u32 y, ::whiteout::u32 width, ::whiteout::u32 height) const {
        const ::whiteout::u32 w = texture->width();
        const ::whiteout::u32 h = texture->height();
        const ::whiteout::u32 sx = std::min(w - 1, x * w / width);
        const ::whiteout::u32 sy = std::min(h - 1, y * h / height);
        return texture->mipData(0)[(static_cast<std::size_t>(sy) * w + sx) * 4] / 255.0f;
    }
};

} // namespace

::whiteout::u32 SynthesizeOrm(wem::Document& document, wem::ProfileId profile, IContentProvider* provider,
                              wem::Diagnostics& diagnostics) {
    namespace tx = ::whiteout::textures;
    ::whiteout::u32 made = 0;
    std::unordered_map<std::string, ::whiteout::u32> madeFor; // recipe -> its texture
    for (wem::Model& model : document.models) {
        wem::ProfileMaterialSet* set = model.setFor(profile);
        if (set == nullptr)
            continue;
        for (wem::Material& material : set->materials) {
            const wem::PbrDeferredBody* body = material.Common().pbr();
            if (body == nullptr || body->find(wem::PbrSlot::Orm) != nullptr)
                continue;
            const wem::TextureInput* inputs[3] = {body->find(wem::PbrSlot::AmbientOcclusion),
                                                  body->find(wem::PbrSlot::Roughness),
                                                  body->find(wem::PbrSlot::Metallic)};
            // The packed map samples as its first source does.
            // Rough and bare is the renderer's own neutral map already.
            if (inputs[0] == nullptr && inputs[1] == nullptr && inputs[2] == nullptr &&
                body->roughnessFactor >= 1.0f && body->metallicFactor <= 0.0f)
                continue;
            const wem::TextureInput* layout = nullptr;
            ScalarMap maps[3];
            std::string recipe = std::to_string(body->roughnessFactor) + "/" + std::to_string(body->metallicFactor);
            for (int c = 0; c < 3; ++c) {
                const wem::TextureInput* input = inputs[c];
                if (input == nullptr || input->texture >= document.textures.size())
                    continue;
                const std::string& path = document.textures[input->texture].path;
                recipe += "/" + std::to_string(c) + ":" + path;
                std::optional<std::vector<::whiteout::u8>> bytes =
                    provider != nullptr ? provider->ReadFile(ContentRef::FromPath(path)) : std::nullopt;
                if (bytes)
                    maps[c].texture = DecodeImage(*bytes);
                if (!maps[c].texture) {
                    diagnostics.warn(wem::DiagCode::TextureUnresolved,
                                     material.name + ": '" + path + "' could not be read into its packed map; "
                                                     "its factor stands alone");
                    continue;
                }
                maps[c].texture->format(tx::PixelFormat::RGBA8);
                layout = layout != nullptr ? layout : input;
            }
            wem::TextureInput orm = layout != nullptr ? *layout : wem::TextureInput{};
            orm.colorSpace = wem::ColorSpace::Linear;
            if (const auto found = madeFor.find(recipe); found != madeFor.end()) {
                orm.texture = found->second;
                material.MutableCommon().pbr()->set(wem::PbrSlot::Orm, orm);
                ++made;
                continue;
            }
            ::whiteout::u32 width = 4;
            ::whiteout::u32 height = 4;
            for (const ScalarMap& map : maps) {
                if (map.texture) {
                    width = std::max(width, map.texture->width());
                    height = std::max(height, map.texture->height());
                }
            }
            tx::Texture packed = tx::Texture::create2D(tx::PixelFormat::RGBA8, width, height, 1);
            const std::span<::whiteout::u8> texels = packed.mipData(0);
            const float factors[3] = {1.0f, body->roughnessFactor, body->metallicFactor};
            for (::whiteout::u32 y = 0; y < height; ++y) {
                for (::whiteout::u32 x = 0; x < width; ++x) {
                    ::whiteout::u8* texel = texels.data() + (static_cast<std::size_t>(y) * width + x) * 4;
                    for (int c = 0; c < 3; ++c) {
                        const float value = (maps[c].texture ? maps[c].at(x, y, width, height) : 1.0f) * factors[c];
                        texel[c] = static_cast<::whiteout::u8>(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
                    }
                    texel[3] = 0; // no team colour
                }
            }
            tx::png::Writer writer;
            const std::vector<::whiteout::u8> png = writer.write(packed);
            if (png.empty())
                continue;

            // Named by what made it, so equal recipes share one file.
            const std::filesystem::path folder = EmbeddedFolder(std::span<const ::whiteout::u8>(
                reinterpret_cast<const ::whiteout::u8*>(recipe.data()), recipe.size()));
            const ::whiteout::u32 index = static_cast<::whiteout::u32>(document.textures.size());
            wem::TextureRef ref;
            ref.path = "orm.png";
            ref.declaredSpace = wem::ColorSpace::Linear;
            document.textures.push_back(std::move(ref));
            if (!PlaceEmbedded(document, index, folder, png, diagnostics)) {
                document.textures.pop_back();
                continue;
            }
            orm.texture = index;
            material.MutableCommon().pbr()->set(wem::PbrSlot::Orm, orm);
            madeFor.emplace(recipe, index);
            ++made;
        }
    }
    if (made != 0) {
        diagnostics.info(wem::DiagCode::Unspecified,
                         std::to_string(made) + " packed occlusion/roughness/metalness map(s) built from "
                                                "the materials' factors and unpacked maps");
    }
    return made;
}

::whiteout::u32 DropHeightNormals(wem::Document& document, wem::ProfileId profile, IContentProvider* provider,
                                  wem::Diagnostics& diagnostics) {
    if (provider == nullptr)
        return 0;
    ::whiteout::u32 dropped = 0;
    std::unordered_map<::whiteout::u32, bool> grey; // by texture, each image read once
    for (wem::Model& model : document.models) {
        wem::ProfileMaterialSet* set = model.setFor(profile);
        if (set == nullptr)
            continue;
        for (wem::Material& material : set->materials) {
            const wem::PbrDeferredBody* body = material.Common().pbr();
            const wem::TextureInput* normal = body != nullptr ? body->find(wem::PbrSlot::Normal) : nullptr;
            if (normal == nullptr || normal->texture >= document.textures.size())
                continue;
            auto known = grey.find(normal->texture);
            if (known == grey.end()) {
                bool isGrey = false;
                std::optional<std::vector<::whiteout::u8>> bytes =
                    provider->ReadFile(ContentRef::FromPath(document.textures[normal->texture].path));
                std::optional<::whiteout::textures::Texture> image = bytes ? DecodeImage(*bytes) : std::nullopt;
                if (image && image->width() > 0 && image->height() > 0) {
                    image->format(::whiteout::textures::PixelFormat::RGBA8);
                    // A grid of samples: every channel within a few steps of
                    // the others nearly everywhere.
                    const std::span<const ::whiteout::u8> texels = image->mipData(0);
                    const ::whiteout::u32 w = image->width();
                    const ::whiteout::u32 h = image->height();
                    ::whiteout::u32 samples = 0;
                    ::whiteout::u32 flat = 0;
                    for (::whiteout::u32 y = 0; y < h; y += std::max(1u, h / 64)) {
                        for (::whiteout::u32 x = 0; x < w; x += std::max(1u, w / 64)) {
                            const ::whiteout::u8* t = texels.data() + (static_cast<std::size_t>(y) * w + x) * 4;
                            ++samples;
                            flat += std::abs(t[0] - t[1]) <= 6 && std::abs(t[1] - t[2]) <= 6 ? 1u : 0u;
                        }
                    }
                    isGrey = samples != 0 && flat * 100 >= samples * 98;
                }
                known = grey.emplace(normal->texture, isGrey).first;
            }
            if (!known->second)
                continue;
            std::vector<std::pair<wem::PbrSlot, wem::TextureInput>>& slots = material.MutableCommon().pbr()->slots;
            std::erase_if(slots, [](const auto& slot) { return slot.first == wem::PbrSlot::Normal; });
            diagnostics.info(wem::DiagCode::LayerDropped,
                             material.name + ": '" + document.textures[known->first].path +
                                 "' is a height map bound as a normal map; the profile has no height slot");
            ++dropped;
        }
    }
    return dropped;
}

namespace {

/// What each file on disk was restated to, by its path, size and time: an
/// edited document stages itself at every rebuild. Empty: it stands as it is.
struct RestatedFiles {
    std::mutex mutex;
    std::unordered_map<std::string, std::string> to;

    /// The key of @p path; empty for one that is no file on disk.
    static std::string KeyOf(const std::string& path) {
        std::error_code ec;
        const std::filesystem::path file = FsPathFromUtf8(path);
        if (!file.is_absolute())
            return {};
        const auto size = std::filesystem::file_size(file, ec);
        if (ec)
            return {};
        const auto time = std::filesystem::last_write_time(file, ec);
        // Of 128 bits in libc++, which `to_string` does not take.
        const i64 ticks = static_cast<i64>(time.time_since_epoch().count());
        return ec ? std::string{} : path + '|' + std::to_string(size) + '|' + std::to_string(ticks);
    }
    std::optional<std::string> Find(const std::string& key) {
        const std::lock_guard lock(mutex);
        const auto found = to.find(key);
        return key.empty() || found == to.end() ? std::nullopt : std::optional(found->second);
    }
    void Keep(const std::string& key, std::string restated) {
        const std::lock_guard lock(mutex);
        if (!key.empty())
            to[key] = std::move(restated);
    }
};

} // namespace

::whiteout::u32 RestateOrms(wem::Document& document, wem::ProfileId profile, IContentProvider* provider,
                            wem::Diagnostics& diagnostics) {
    if (provider == nullptr)
        return 0;
    static RestatedFiles files;
    ::whiteout::u32 restated = 0;
    std::unordered_map<::whiteout::u32, bool> done; // by texture, each read once
    for (wem::Model& model : document.models) {
        wem::ProfileMaterialSet* set = model.setFor(profile);
        if (set == nullptr)
            continue;
        for (wem::Material& material : set->materials) {
            const wem::PbrDeferredBody* body = material.Common().pbr();
            const wem::TextureInput* orm = body != nullptr ? body->find(wem::PbrSlot::Orm) : nullptr;
            if (orm == nullptr || orm->texture >= document.textures.size() ||
                !done.emplace(orm->texture, true).second)
                continue;
            const ::whiteout::u32 texture = orm->texture;
            const std::string path = document.textures[texture].path;
            const std::string file = RestatedFiles::KeyOf(path);
            if (const std::optional<std::string> known = files.Find(file);
                known && (known->empty() || !RestatedFiles::KeyOf(*known).empty())) {
                if (!known->empty()) {
                    document.textures[texture].path = *known;
                    document.textures[texture].key = wem::TexturePath{*known};
                    ++restated;
                }
                continue;
            }
            const std::optional<std::vector<::whiteout::u8>> bytes = provider->ReadFile(ContentRef::FromPath(path));
            std::optional<::whiteout::textures::Texture> image;
            bool glow = false;
#if WDX_ENABLE_D2R
            glow = D2rIsCascPath(path);
            if (bytes && glow)
                image = ::whiteout::textures::d2r_texture::Parser().parse(*bytes);
#endif
            if (bytes && !glow)
                image = DecodeImage(*bytes);
            if (!image) {
                if (glow)
                    diagnostics.warn(wem::DiagCode::TextureUnresolved,
                                     material.name + ": '" + path +
                                         "' could not be read; its glow mask stands as team colour");
                continue;
            }
            image->format(::whiteout::textures::PixelFormat::RGBA8);
            const std::span<::whiteout::u8> texels = image->mipData(0);
            const auto opaque = [&] {
                for (std::size_t i = 3; i < texels.size(); i += 4)
                    if (texels[i] != 255)
                        return false;
                return true;
            };
            if (!glow && !opaque()) {
                files.Keep(file, {});
                continue;
            }
            for (std::size_t i = 3; i < texels.size(); i += 4)
                texels[i] = 0;
            const std::vector<::whiteout::u8> png = ::whiteout::textures::png::Writer().write(*image);
            if (!PlaceEmbedded(document, texture, EmbeddedFolder(*bytes), png, diagnostics))
                continue;
            files.Keep(file, document.textures[texture].path);
            ++restated;
        }
    }
    return restated;
}

::whiteout::u32 RestateOverwatchMaps(wem::Document& document, wem::ProfileId profile, IContentProvider* provider,
                                     wem::Diagnostics& diagnostics) {
#if WDX_ENABLE_OVERWATCH
    // A folder per recipe, which a finished file in it answers for.
    const OwPlaceMap place = [&](const OwMadeMap& map) -> ::whiteout::u32 {
        const std::filesystem::path folder = EmbeddedFolder(
            std::span(reinterpret_cast<const ::whiteout::u8*>(map.recipe.data()), map.recipe.size()));
        if (folder.empty())
            return wem::kInvalidIndex;
        const std::filesystem::path path = folder / FsPathFromUtf8(map.stem + ".png");
        std::error_code ec;
        if (!std::filesystem::exists(path, ec)) {
            const std::optional<::whiteout::textures::Texture> pixels = map.pixels();
            const std::vector<::whiteout::u8> png =
                pixels ? ::whiteout::textures::png::Writer().write(*pixels) : std::vector<::whiteout::u8>();
            if (png.empty())
                return wem::kInvalidIndex;
            std::filesystem::create_directories(folder, ec);
            const std::filesystem::path unfinished = folder / FsPathFromUtf8(map.stem + ".part");
            std::ofstream file(unfinished, std::ios::binary);
            file.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
            file.close();
            if (file)
                std::filesystem::rename(unfinished, path, ec);
            if (!file || ec)
                return wem::kInvalidIndex;
        }
        wem::TextureRef ref;
        ref.path = Slashed(PathToUtf8(path));
        ref.key = wem::TexturePath{ref.path};
        document.textures.push_back(std::move(ref));
        return static_cast<::whiteout::u32>(document.textures.size() - 1);
    };
    return RestateOwMaps(document, profile, {.forWc3 = true}, provider, place, diagnostics);
#else
    (void)document, (void)profile, (void)provider, (void)diagnostics;
    return 0;
#endif
}

// ---- any of them -------------------------------------------------------------

bool ReadUnitsAs(WemDocument& document, f64 centimetres) {
    if (document.units.source == UnitSource::None || !std::isfinite(centimetres) || centimetres <= 0.0)
        return false;
    const f64 factor = centimetres / document.units.readAs;
    if (factor != 1.0) {
        const wem::RescaleResult rescaled = wem::RescaleDocument(document.document, static_cast<f32>(factor));
        document.diagnostics.append(rescaled.diagnostics);
        if (!rescaled.ok)
            return false;
    }
    document.units.readAs = centimetres;
    return true;
}

bool LooksLikeInterchangePath(const std::filesystem::path& path) {
    return LooksLikeObjPath(path) || LooksLikeFbxPath(path);
}

std::shared_ptr<WemDocument> ParseInterchangeFile(const std::filesystem::path& path,
                                                  const ParseCancelled& cancelled) {
    if (LooksLikeObjPath(path))
        return ParseObjFile(path);
    if (LooksLikeFbxPath(path))
        return ParseFbxFile(path, cancelled);
    return nullptr;
}

} // namespace whiteout::flakes::io
