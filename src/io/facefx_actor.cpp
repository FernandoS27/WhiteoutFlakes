#include "facefx_actor.h"

#include "whiteout/flakes/content_provider.h"

#include <cctype>
#include <cstring>
#include <unordered_map>
#include <unordered_set>

namespace whiteout::flakes::io {

namespace {

constexpr u32 kNoObject = 0xFFFFFFFFu;
// An AVL tree is as deep as the log of its size; a file that nests deeper is
// not one the SDK wrote.
constexpr u32 kMaxDepth = 64;
constexpr u32 kMaxBones = 4096;

/// A little-endian cursor. A read past the end clears `ok`, and every read
/// after that answers zero.
struct Cursor {
    std::span<const u8> bytes;
    usize at = 0;
    bool ok = true;

    bool Has(usize count) {
        ok = ok && count <= bytes.size() - at;
        return ok;
    }
    void Skip(usize count) {
        if (Has(count)) {
            at += count;
        }
    }
    template <class T>
    T Raw() {
        T value{};
        if (Has(sizeof(T))) {
            std::memcpy(&value, bytes.data() + at, sizeof(T));
            at += sizeof(T);
        }
        return value;
    }
    u16 U16() {
        return Raw<u16>();
    }
    u32 U32() {
        return Raw<u32>();
    }
    /// A length, then that many characters.
    std::string String() {
        const u32 length = U32();
        std::string out;
        if (Has(length)) {
            out.assign(reinterpret_cast<const char*>(bytes.data() + at), length);
            at += length;
        }
        return out;
    }
};

/// The archive while it is read: every object is written once, where it is
/// first pointed at, and by its id after that.
struct Archive {
    Cursor in;
    std::unordered_set<u32> seen;
    u32 nodes = 0;
};

template <class Pair>
void ReadNode(Archive& archive, u32 depth, Pair& pair);

template <class Pair>
void ReadPointer(Archive& archive, u32 depth, Pair& pair) {
    const u32 id = archive.in.U32();
    if (!archive.in.ok || id == kNoObject || !archive.seen.insert(id).second) {
        return;
    }
    ReadNode(archive, depth + 1, pair);
}

/// One `FxAVLNode`: its key and value, a count, then its parent, left and
/// right as object pointers, and its balance.
template <class Pair>
void ReadNode(Archive& archive, u32 depth, Pair& pair) {
    if (depth > kMaxDepth) {
        archive.in.ok = false;
        return;
    }
    pair(archive.in);
    archive.in.U32();
    ++archive.nodes;
    for (int link = 0; link < 3 && archive.in.ok; ++link) {
        ReadPointer(archive, depth, pair);
    }
    archive.in.Skip(sizeof(u16));
}

/// A tree: its node count, then its root.
template <class Pair>
void ReadTree(Archive& archive, Pair&& pair) {
    const u32 count = archive.in.U32();
    archive.nodes = 0;
    ReadPointer(archive, 0, pair);
    archive.in.ok = archive.in.ok && archive.nodes == count;
}

bool EndsWithNoCase(std::string_view text, std::string_view tail) {
    if (text.size() < tail.size()) {
        return false;
    }
    for (usize i = 0; i < tail.size(); ++i) {
        const auto a = static_cast<unsigned char>(text[text.size() - tail.size() + i]);
        if (std::tolower(a) != static_cast<unsigned char>(tail[i])) {
            return false;
        }
    }
    return true;
}

constexpr std::string_view kActorExt = ".facefx";
constexpr std::string_view kPublishedExt = ".facefx_ingame";

} // namespace

std::optional<FaceFxActor> ReadFaceFxActor(std::span<const u8> bytes) {
    Archive archive;
    Cursor& in = archive.in;
    in.bytes = bytes;

    // `FxArchive::_openRead`. A big-endian archive ends its tag in 'B'.
    if (!in.Has(4) || std::memcmp(bytes.data(), "FACE", 4) != 0) {
        return std::nullopt;
    }
    in.Skip(4);
    const u32 sdk = in.U32();
    if (sdk < 1720) {
        return std::nullopt; // Before the format version, and inline class versions.
    }
    const u32 format = in.U32();
    if (format < 3 || format > 13) {
        return std::nullopt;
    }
    in.String(); // licensee
    in.String(); // project
    in.U32();    // licensee version

    // The directory: the version each class was written at, by name, in a
    // hash table of trees; then the names, by index and back.
    if (in.U16() < 2) {
        return std::nullopt;
    }
    std::unordered_map<std::string, u16> classes;
    in.U32(); // entries
    const u32 bins = in.U32();
    for (u32 b = 0; b < bins && in.ok; ++b) {
        in.U32(); // which bin
        ReadTree(archive, [&](Cursor& at) {
            std::string name = at.String();
            classes[std::move(name)] = at.U16();
        });
    }
    std::unordered_map<u32, std::string> names;
    ReadTree(archive, [&](Cursor& at) {
        const u32 index = at.U32();
        names[index] = at.String();
    });
    ReadTree(archive, [&](Cursor& at) {
        at.String();
        at.U32();
    });
    if (!in.ok) {
        return std::nullopt;
    }
    const auto version = [&](const char* name, u16 unlisted) {
        const auto found = classes.find(name);
        return found != classes.end() ? found->second : unlisted;
    };
    // `operator<<(FxArchive&, FxName&)`: a string before the name table, an
    // index into it since.
    const bool indexed = version("FxName", 1) != 0;
    const auto name = [&]() -> std::string {
        if (!indexed) {
            return in.String();
        }
        const auto found = names.find(in.U32());
        in.ok = in.ok && found != names.end();
        return in.ok ? found->second : std::string();
    };

    // `FxActor::Serialize`: its name, whether it is published, its bones.
    FaceFxActor actor;
    actor.name = name();
    if (version("FxActor", 0) >= 5) {
        in.U32();
    }
    // The bone list's own reader. An entry before version 5 holds a whole
    // bone per link, which nothing shipped is written with.
    const u16 list = version("FxMasterBoneList", 7);
    if (list < 5 || list > 7) {
        return std::nullopt;
    }
    constexpr usize kTransform = 10 * sizeof(f32); // position, rotation, scale
    const u32 count = in.U32();
    if (!in.ok || count > kMaxBones) {
        return std::nullopt;
    }
    actor.bones.reserve(count);
    for (u32 b = 0; b < count && in.ok; ++b) {
        if (list >= 6) {
            in.U32();
        }
        actor.bones.push_back(name());
        in.Skip(kTransform); // the bone
        in.Skip(kTransform); // its reference transform
        if (list < 7) {
            in.U32();
        }
        in.Skip(sizeof(f32)); // weight
        const u32 links = in.U32();
        in.Skip(static_cast<usize>(links) * (sizeof(u32) + kTransform));
    }
    if (!in.ok) {
        return std::nullopt;
    }
    return actor;
}

std::string WarcraftFaceFxBoneName(std::string_view actorBone) {
    const usize scope = actorBone.rfind(':');
    if (scope != std::string_view::npos) {
        actorBone.remove_prefix(scope + 1);
    }
    static constexpr std::string_view kRenames[][2] = {
        {"spine_04_bind_jnt", "bone_chest"},
        {"head_bind_jnt", "bone_head"},
        {"spine_01_bind_jnt", "bone_turret"},
    };
    for (const auto& rename : kRenames) {
        if (actorBone == rename[0]) {
            return std::string(rename[1]);
        }
    }
    return std::string(actorBone);
}

std::vector<std::string> FaceFxActorPaths(std::string_view storedPath) {
    std::string_view stem = storedPath;
    if (EndsWithNoCase(stem, kPublishedExt)) {
        stem.remove_suffix(kPublishedExt.size());
    } else if (EndsWithNoCase(stem, kActorExt)) {
        stem.remove_suffix(kActorExt.size());
    } else {
        return {std::string(storedPath)};
    }
    return {std::string(stem) + std::string(kActorExt), std::string(stem) + std::string(kPublishedExt)};
}

std::optional<std::vector<std::string>> WarcraftFaceFxBones(IContentProvider& provider,
                                                            std::string_view storedPath) {
    for (const std::string& path : FaceFxActorPaths(storedPath)) {
        const std::optional<std::vector<u8>> bytes = provider.ReadFile(path);
        if (!bytes) {
            continue;
        }
        // The first that opens is the one the game takes, read or not.
        const std::optional<FaceFxActor> actor = ReadFaceFxActor(*bytes);
        if (!actor) {
            return std::nullopt;
        }
        std::vector<std::string> bones;
        bones.reserve(actor->bones.size());
        for (const std::string& bone : actor->bones) {
            bones.push_back(WarcraftFaceFxBoneName(bone));
        }
        return bones;
    }
    return std::nullopt;
}

} // namespace whiteout::flakes::io
