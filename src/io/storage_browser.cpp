#include "io/storage_browser.h"

#include "io/d2r/d2r_paths.h"
#include "io/d4/d4_paths.h"
#if WDX_ENABLE_OVERWATCH
#include "io/ow/ow_heroes.h"
#include "io/ow/ow_paths.h"
#endif
#include "io/product_detect.h"
#include "io/progress.h"
#include "io/storage/storage_paths.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <filesystem>
#include <system_error>

#include <algorithm>
#include <cstdio>
#include <cctype>

namespace whiteout::flakes::io {

namespace {

std::string ToLower(std::string s) {
    for (char& c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

} // namespace

StorageKind ClassifyStorage(const std::string& path) {
    std::error_code ec;
    const std::filesystem::path p = FsPathFromUtf8(path);
    if (!std::filesystem::is_directory(p, ec))
        return StorageKind::Mpq; // a file is one archive

    // One walk, two questions: are there archives at the root, and is this a
    // downgraded install? War3LegacyInstaller is the marker for the second,
    // and the only thing that separates the generations — a classic install
    // laid back over a Reforged one keeps the Data/ tree and the .build.info
    // of what it replaced. Match on the stem; the extension varies.
    bool anyMpq = false;
    bool legacy = false;
    for (const auto& entry : std::filesystem::directory_iterator(
             p, std::filesystem::directory_options::skip_permission_denied, ec)) {
        if (!entry.is_regular_file(ec))
            continue;
        const std::string name = ToLower(PathToUtf8(entry.path().filename()));
        if (name.size() > 4 && name.compare(name.size() - 4, 4, ".mpq") == 0)
            anyMpq = true;
        else if (name.compare(0, 19, "war3legacyinstaller") == 0)
            legacy = true;
    }

    // Checking Data/ as well as the root matches what OpenCasc itself accepts.
    const bool casc = std::filesystem::exists(p / ".build.info", ec) ||
                      std::filesystem::exists(p / "Data" / ".build.info", ec);

    // A real CASC install owns its content; .mpq files beside one are leftovers
    // of an older patch and are ignored. This is the Reforged answer, and also
    // World of Warcraft's — its archives live one level down in Data/ and were
    // never seen by the walk above.
    if (casc && !legacy)
        return StorageKind::Casc;
    // Classic, where the archives ARE the game.
    if (anyMpq)
        return StorageKind::MpqSet;
    // A downgraded install whose archives have been moved away is still a CASC
    // directory; better to open it and show what it has than to walk it as a
    // folder of loose files it does not have.
    if (casc)
        return StorageKind::Casc;
    return StorageKind::Folder;
}

namespace {

// `…_NNN` or `…_NNN_lodN`: the listfile's names for a root's group files.
bool IsWmoGroupName(std::string_view stem) {
    const auto digits = [](std::string_view s) {
        return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
    };
    if (stem.size() > 5 && stem[stem.size() - 5] == '_' && (stem[stem.size() - 4] == 'l' ||
                                                             stem[stem.size() - 4] == 'L') &&
        (stem[stem.size() - 3] == 'o' || stem[stem.size() - 3] == 'O') &&
        (stem[stem.size() - 2] == 'd' || stem[stem.size() - 2] == 'D') &&
        digits(stem.substr(stem.size() - 1)))
        stem.remove_suffix(5);
    return stem.size() > 4 && stem[stem.size() - 4] == '_' && digits(stem.substr(stem.size() - 3));
}

// `<name>_lodN` with N anything but 0.
bool IsLesserLodName(std::string_view stem) {
    const auto lod = stem.rfind("_lod");
    if (lod == std::string_view::npos || lod + 4 >= stem.size())
        return false;
    const std::string_view n = stem.substr(lod + 4);
    return std::all_of(n.begin(), n.end(), [](char c) { return c >= '0' && c <= '9'; }) &&
           n.find_first_not_of('0') != std::string_view::npos;
}

// A `.json` directly in `data/hd/character/{enemy,npc,player}/`.
bool IsD2rUnitPath(std::string_view path) {
    std::string_view segs[5];
    usize found = 0;
    usize end = path.size();
    while (found < 5) {
        const auto cut = end == 0 ? std::string_view::npos : path.find_last_of("/\\:", end - 1);
        const usize begin = cut == std::string_view::npos ? 0 : cut + 1;
        if (begin < end)
            segs[found++] = path.substr(begin, end - begin);
        if (cut == std::string_view::npos)
            break;
        end = cut;
    }
    if (found < 5)
        return false;
    const std::string cls = ToLower(std::string(segs[1]));
    return ToLower(std::string(segs[2])) == "character" && ToLower(std::string(segs[3])) == "hd" &&
           ToLower(std::string(segs[4])) == "data" &&
           (cls == "enemy" || cls == "npc" || cls == "player");
}

// Diablo IV's tier folder (`meta`, `payload`, `paylow`, `paymed`, `child`) and
// group folder, from `base:<tier>\<Group>\<name>` or the same with the root
// dropped for display; empty when the path is not shaped so.
struct D4Folders {
    std::string tier, group;
};
D4Folders D4FoldersOf(std::string_view path) {
    if (D4IsCascPath(path))
        path.remove_prefix(kD4CascRoot.size());
    const auto tierEnd = path.find_first_of("/\\");
    if (tierEnd == std::string_view::npos)
        return {};
    const std::string tier = ToLower(std::string(path.substr(0, tierEnd)));
    if (tier != "meta" && tier != "payload" && tier != "paylow" && tier != "paymed" && tier != "child")
        return {};
    const std::string_view rest = path.substr(tierEnd + 1);
    const auto groupEnd = rest.find_first_of("/\\");
    if (groupEnd == std::string_view::npos)
        return {};
    return {tier, ToLower(std::string(rest.substr(0, groupEnd)))};
}

} // namespace

BrowseType BrowseTypeOfFile(std::string_view fileName) {
#if WDX_ENABLE_OVERWATCH
    // Ahead of the extensions: one of them, `.model`, is another game's too.
    if (OwIsCascPath(fileName)) {
        switch (ow::assetType(ow::guidOfPath(fileName))) {
        case ow::AssetType::Hero:
            return BrowseType::OwHero;
        case ow::AssetType::Model:
        case ow::AssetType::HeroModel:
            return BrowseType::OwModel;
        case ow::AssetType::Texture:
            return BrowseType::Textures;
        default:
            return BrowseType::None;
        }
    }
#endif
    const auto dot = fileName.find_last_of('.');
    if (dot == std::string_view::npos)
        return BrowseType::None;
    const std::string ext = ToLower(std::string(fileName.substr(dot + 1)));
    if (ext == "mdx" || ext == "mdl")
        return BrowseType::Models;
    if (ext == "pkb" || ext == "pkfx")
        return BrowseType::Effects;
    if (ext == "particles")
        return BrowseType::D2rEffect;
    if (ext == "m2")
        return BrowseType::M2;
    // A root only: its groups, `<root>_NNN.wmo` and `<root>_NNN_lodN.wmo`, are
    // pieces the root loads, not models of their own.
    if (ext == "wmo")
        return IsWmoGroupName(fileName.substr(0, dot)) ? BrowseType::None : BrowseType::Wmo;
    if (ext == "m3")
        return BrowseType::M3;
    // Both halves of a Diablo III drawable: the `.acr` is what a host names,
    // the `.app` is what actually holds geometry and is worth opening alone.
    // Diablo IV's are the same, in the meta tier: the other tiers hold the same
    // names again as bulk data.
    if (ext == "acr" || ext == "app") {
        const D4Folders d4 = D4FoldersOf(fileName);
        return d4.tier.empty() || d4.tier == "meta" ? BrowseType::Actor : BrowseType::None;
    }
    // A Diablo IV particle system opens alone. Diablo III's `.prt` is named
    // by id and has no tier, so it stays out.
    if (ext == "prt")
        return D4FoldersOf(fileName).tier == "meta" ? BrowseType::Actor : BrowseType::None;
    // Diablo IV's textures, by their meta file. Diablo III's `.tex` is named by
    // id, and is not browsed.
    if (ext == "tex") {
        const D4Folders d4 = D4FoldersOf(fileName);
        return d4.tier == "meta" && d4.group == "texture" ? BrowseType::Textures : BrowseType::None;
    }
    // The image containers Blizzard actually ships, and the ones the texture
    // parsers dispatch on. `.png` / `.tif` are deliberately absent: nothing in
    // a shipped archive is one, so listing them would only ever surface a
    // user's own loose files in a Folder browse.
    if (ext == "blp" || ext == "dds" || ext == "tga")
        return BrowseType::Textures;
    // An actor ships under either name; a model stores the first for both.
    if (ext == "facefx" || ext == "facefx_ingame")
        return BrowseType::FaceFx;
    if (ext == "texture")
        return BrowseType::Textures;
    if (ext == "model")
        return IsLesserLodName(fileName.substr(0, dot)) ? BrowseType::None : BrowseType::D2rModel;
    if (ext == "json")
        return IsD2rUnitPath(fileName) ? BrowseType::D2rUnit : BrowseType::None;
    return BrowseType::None;
}

BrowseType BrowseTypesFor(ProductId game) {
    // Every product ships textures, so Textures is in every set below. What
    // keeps that from making each tree an order of magnitude larger is
    // StorageBrowser::SetOpenTypes: a host that shows one kind walks for one.
    switch (game) {
    case ProductId::Wc3:
        return BrowseType::Models | BrowseType::Effects | BrowseType::Textures | BrowseType::FaceFx;
    case ProductId::Wow:
        // `.m2`, `.wmo` roots and textures. A WoW install also ships `.adt`
        // and the rest of a world, none of which this draws, so offering a
        // filter for them would be offering an empty grid.
        return BrowseType::M2 | BrowseType::Wmo | BrowseType::Textures;
    case ProductId::Sc2:
        return BrowseType::M3 | BrowseType::Textures;
    case ProductId::D3:
        return BrowseType::Actor | BrowseType::Textures;
    case ProductId::D2r:
        return BrowseType::D2rModel | BrowseType::D2rUnit | BrowseType::D2rEffect | BrowseType::Textures;
    case ProductId::D4:
        return BrowseType::Actor | BrowseType::Textures;
    case ProductId::Overwatch:
        return BrowseType::OwHero | BrowseType::OwModel | BrowseType::Textures;
    default:
        // Nobody said, which is what a loose folder is: show everything rather
        // than guess which half of a mixed directory was meant.
        return BrowseType::Models | BrowseType::Effects | BrowseType::M2 | BrowseType::Wmo |
               BrowseType::M3 | BrowseType::Actor | BrowseType::Textures | BrowseType::FaceFx |
               BrowseType::D2rModel | BrowseType::D2rUnit | BrowseType::D2rEffect | BrowseType::OwHero |
               BrowseType::OwModel;
    }
}

BrowseType DefaultEnabledTypes(BrowseType available) {
    const BrowseType drawables = available & ~(BrowseType::Textures | BrowseType::FaceFx);
    // A browse walked for images alone is a texture picker; there, hiding them
    // leaves nothing to pick.
    return Any(drawables) ? drawables : available;
}

namespace {

// `*` (any run) / `?` (any one char) against the whole string, both already
// lowercased. Iterative with one backtrack point, so a pattern of nothing but
// stars can't blow the stack on a long name.
bool GlobMatch(std::string_view pat, std::string_view s) {
    std::size_t pi = 0, si = 0, star = std::string_view::npos, mark = 0;
    while (si < s.size()) {
        if (pi < pat.size() && (pat[pi] == '?' || pat[pi] == s[si])) {
            ++pi;
            ++si;
        } else if (pi < pat.size() && pat[pi] == '*') {
            star = pi++;
            mark = si;
        } else if (star != std::string_view::npos) {
            pi = star + 1;
            si = ++mark;
        } else {
            return false;
        }
    }
    while (pi < pat.size() && pat[pi] == '*')
        ++pi;
    return pi == pat.size();
}

std::string_view Trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t'))
        s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t'))
        s.remove_suffix(1);
    return s;
}

} // namespace

bool MatchesFilter(std::string_view name, std::string_view pattern) {
    const std::string hay = ToLower(std::string(name));
    bool anyInclude = false;
    bool included = false;
    for (std::size_t i = 0; i <= pattern.size();) {
        const std::size_t comma = pattern.find(',', i);
        std::string_view term = Trim(pattern.substr(i, comma - i));
        i = comma == std::string_view::npos ? pattern.size() + 1 : comma + 1;
        const bool exclude = !term.empty() && term.front() == '-';
        if (exclude)
            term.remove_prefix(1);
        if (term.empty())
            continue;
        const std::string needle = ToLower(std::string(term));
        const bool hit = needle.find_first_of("*?") == std::string::npos
                             ? hay.find(needle) != std::string::npos
                             : GlobMatch(needle, hay);
        if (exclude) {
            if (hit)
                return false; // an exclusion beats every include
        } else {
            anyInclude = true;
            included = included || hit;
        }
    }
    return !anyInclude || included;
}

const char* BrowseTypeLabel(BrowseType one) {
    switch (one) {
    case BrowseType::Models:
        return "Models (.mdx/.mdl)";
    case BrowseType::Effects:
        return "Effects (.pkb/.pkfx)";
    case BrowseType::M2:
        return "Models (.m2)";
    case BrowseType::Wmo:
        return "World objects (.wmo)";
    case BrowseType::M3:
        return "Models (.m3)";
    case BrowseType::Actor:
        return "Actors (.acr/.app)";
    case BrowseType::Textures:
        return "Textures"; // one checkbox for every game's image container
    case BrowseType::FaceFx:
        return "FaceFX actors (.facefx)";
    case BrowseType::D2rModel:
        return "Models (.model)";
    case BrowseType::D2rUnit:
        return "Units (.json)";
    case BrowseType::D2rEffect:
        return "Effects (.particles)";
    case BrowseType::OwHero:
        return "Heroes";
    case BrowseType::OwModel:
        return "Models (.model)";
    default:
        return "";
    }
}

namespace {

// Reforged's root listed most of its content twice: once per mod
// ("war3.w3mod:units\human\footman\footman.mdx" for the classic model,
// "war3.w3mod:_hd.w3mod:..." for the Reforged one) and once under a bare name
// that was the chain already resolved. 3.0.0 dropped the bare spelling — five
// entries in the whole root still have one — and nothing here changes for
// that: the chained spelling was always the one worth keeping, because it is
// the only one that says which mod the bytes came from, and it is what a
// picker hands back. HasWc3ModChain itself lives in storage_paths.h, which the
// read side shares.

// Display form of an archive path: drop the leading "war3.w3mod:" mod root and
// treat ':' as a folder separator like '\', so each overlay browses as a
// top-level folder ("_de.w3mod\units\...") instead of being flattened away.
// Flattening them would collapse three different files into one entry.
// Diablo II Resurrected's `data:` root drops too: every name carries it, and so
// does Diablo IV's `base:`.
std::string CascToDisplay(std::string_view archivePath, ProductId product) {
    if (product == ProductId::D2r && archivePath.starts_with(kD2rCascRoot))
        archivePath.remove_prefix(kD2rCascRoot.size());
    if (product == ProductId::D4 && D4IsCascPath(archivePath))
        archivePath.remove_prefix(kD4CascRoot.size());
    std::string p(StripWc3ModRoot(archivePath));
    for (char& c : p)
        if (c == ':' || c == '/')
            c = '\\';
    return p;
}

void SplitSegments(const std::string& path, std::vector<std::string>& out) {
    out.clear();
    std::string seg;
    for (char c : path) {
        if (c == '\\' || c == '/') {
            if (!seg.empty()) {
                out.push_back(seg);
                seg.clear();
            }
        } else {
            seg.push_back(c);
        }
    }
    if (!seg.empty())
        out.push_back(seg);
}

// Join a folder path and one of its entries, both in display form.
std::string ChildDisplay(const std::string& path, const std::string& name) {
    return path.empty() ? name : path + '\\' + name;
}

std::string JoinSegments(const std::vector<std::string>& segs) {
    std::string out;
    for (const auto& s : segs) {
        if (!out.empty())
            out.push_back('\\');
        out += s;
    }
    return out;
}

} // namespace

void StorageBrowser::ResetForOpen(StorageKind kind) {
    open_ = false;
    kind_ = kind;
    product_ = ProductId::Neutral;
    heroes_ = false;
    available_ = BrowseType::None;
    storage_.reset();
    tree_ = Node{};
    currentPath_.clear();
}

void StorageBrowser::FinishOpen() {
    open_ = true;
    // Everything the game offers except its images, until the host says
    // otherwise (DefaultEnabledTypes).
    enabled_ = DefaultEnabledTypes(available_);
    treeCacheDirty_ = true;
    Refresh();
}

bool StorageBrowser::Open(const std::string& root, StorageKind kind, std::string* error,
                          ProgressMonitor* progress) {
    ResetForOpen(kind);

    bool ok = false;
    switch (kind) {
    case StorageKind::Casc:
        ok = OpenCasc(root, error, progress);
        break;
    case StorageKind::Mpq:
        ok = OpenMpq(root, error);
        break;
    case StorageKind::MpqSet:
        ok = OpenMpqSet(root, error);
        break;
    case StorageKind::Folder:
        ok = OpenFolder(root, error);
        break;
    }
    if (!ok)
        return false;

    FinishOpen();
    return true;
}

bool OpenWithArchives(StorageBrowser& browser, const std::string& root,
                      std::optional<StorageKind> kind,
                      const std::vector<std::string>& archives, std::string* error,
                      ProgressMonitor* progress) {
    // Resolve the kind up front - the same call OpenAuto would have made - so
    // the decision below is about what `root` IS rather than about what the
    // caller happened to pass.
    const StorageKind resolved = kind ? *kind : ClassifyStorage(root);

    if (!archives.empty() && resolved == StorageKind::MpqSet)
        return browser.OpenArchives(root, archives, error);

    const bool ok = kind ? browser.Open(root, *kind, error, progress)
                         : browser.OpenAuto(root, error);
    if (ok && !archives.empty() && browser.Kind() == StorageKind::Casc)
        browser.AddArchives(archives);
    return ok;
}

bool StorageBrowser::OpenArchives(const std::string& root,
                                  const std::vector<std::string>& archiveFiles,
                                  std::string* error) {
    ResetForOpen(StorageKind::MpqSet);
    root_ = root;
    // Same statement about the format OpenMpq makes: MPQ carries no build
    // config, and the only game whose archives this browses is Warcraft III.
    product_ = ProductId::Wc3;
    heroes_ = false;
    available_ = ResolveAvailable(product_);

    std::size_t opened = 0;
    std::string lastErr;
    for (const std::string& file : archiveFiles) {
        std::string err;
        InsertMpqEntries(file, &err);
        if (err.empty())
            ++opened;
        else
            lastErr = std::move(err);
    }

    if (opened == 0) {
        if (error)
            *error = lastErr.empty() ? "none of the listed .mpq archives could be read"
                                     : lastErr;
        return false;
    }
    FinishOpen();
    return true;
}

std::size_t StorageBrowser::AddArchives(const std::vector<std::string>& archiveFiles) {
    // available_ is what InsertMpqEntries filters against and it is only set by
    // an open, so there is nothing sensible to merge into a closed browser.
    if (!open_)
        return 0;

    std::size_t inserted = 0;
    for (const std::string& file : archiveFiles) {
        std::string err;
        inserted += InsertMpqEntries(file, &err);
        // One unreadable archive costs that archive, not the browse: a saved
        // list outlives the files it names, and a stale entry should not turn
        // an install the user can still browse into an error box.
        if (!err.empty())
            std::printf("[StorageBrowser] skipping archive '%s': %s\n", file.c_str(),
                        err.c_str());
    }
    if (inserted > 0) {
        treeCacheDirty_ = true;
        Refresh();
    }
    return inserted;
}

BrowseType StorageBrowser::ResolveAvailable(ProductId product) const {
    const BrowseType all = BrowseTypesFor(product);
    // A mask naming nothing this game has is a host asking for a type that was
    // never on offer here — a texture picker pointed at a product with no
    // images, say. Falling back to the full set says "not narrowed" rather
    // than handing back an empty tree that reads as an empty install.
    const BrowseType narrowed = all & openTypes_;
    return Any(narrowed) ? narrowed : all;
}

void StorageBrowser::SetCascKeys(std::string listfilePath, std::string tactKeyPath) {
    listfilePath_ = std::move(listfilePath);
    tactKeyPath_ = std::move(tactKeyPath);
}

void StorageBrowser::SetCascProductCode(std::string code) {
    cascProductCode_ = std::move(code);
}

bool StorageBrowser::HasListfile() const {
    return storage_ && storage_->HasListfile();
}

void StorageBrowser::SetEnabledTypes(BrowseType types) {
    // Only what the open storage actually has: a host that offers a stale
    // checkbox must not be able to ask for a type nothing was walked for.
    types = types & available_;
    if (types == enabled_)
        return;
    enabled_ = types;
    treeCacheDirty_ = true;
    Refresh();
}

void StorageBrowser::SetFilter(std::string pattern) {
    if (pattern == filter_)
        return;
    filter_ = std::move(pattern);
    treeCacheDirty_ = true;
    Refresh();
}

bool StorageBrowser::OpenAuto(const std::string& path, std::string* error) {
    std::error_code ec;
    if (!std::filesystem::exists(FsPathFromUtf8(path), ec)) {
        if (error)
            *error = "no such file or directory: " + path;
        return false;
    }
    return Open(path, ClassifyStorage(path), error);
}

void StorageBrowser::Insert(const std::string& original, const std::string& display,
                            bool authoritative) {
    Insert(original, display, BrowseTypeOfFile(display), authoritative);
}

void StorageBrowser::Insert(const std::string& original, const std::string& display, BrowseType type,
                            bool authoritative) {
    std::vector<std::string> segs;
    SplitSegments(display, segs);
    if (segs.empty())
        return;
    Node* node = &tree_;
    for (size_t i = 0; i + 1 < segs.size(); ++i) {
        const std::string key = ToLower(segs[i]);
        node->folderDisplay.emplace(key, segs[i]);
        node = &node->folders[key];
        node->holds = node->holds | type;
    }
    const std::string key = ToLower(segs.back());
    auto [it, fresh] =
        node->files.emplace(key, Node::File{segs.back(), original, type, authoritative});
    // Already there under another spelling. Take this one only when it is the
    // better-identified of the two — see the parameter's note.
    if (!fresh && authoritative && !it->second.authoritative)
        it->second = Node::File{segs.back(), original, type, authoritative};
}

bool StorageBrowser::OpenCasc(const std::string& root, std::string* error,
                              ProgressMonitor* progress) {
    ProgressMonitor inert;
    ProgressMonitor& m = progress ? *progress : inert;
    // The open dominates in wall-clock, but the walk is the part that used
    // to look like a hang: it reports nothing, holds the calling thread and
    // on StarCraft II runs for seconds after the open has finished.
    m.Begin("Opening storage", 4);
    // Through the registry, so browsing an install a scene is already reading
    // costs nothing and shows exactly what that scene sees.
    CascOpenKey key;
    key.root = root;
    key.productCode = cascProductCode_;
    key.listfilePath = listfilePath_;
    key.tactKeyFile = tactKeyPath_;
    // Always on, matching StorageBuilder::Build — and it has to match, or the
    // browser would key a *second* storage of the same install out of the
    // registry. See the note there for why it is not tied to the key list.
    key.zeroFillEncrypted = true;
    std::string err;
    std::shared_ptr<const SharedCasc> s;
    {
        ProgressMonitor step = m.Split(3);
        s = AcquireSharedCasc(key, err, &step);
        if (!s && !m.Cancelled()) {
            std::string err2;
            key.root = root + "/Data";
            s = AcquireSharedCasc(key, err2, &step);
            if (!s) {
                if (error)
                    *error = err.empty() ? err2 : err;
                return false;
            }
        }
    }
    if (!s) {
        if (error)
            *error = m.Cancelled() ? "Open cancelled" : err;
        return false;
    }
    storage_ = std::move(s);
    root_ = storage_->Root();

    // The only place a product is genuinely *detected*. `product()` can be
    // nullopt (a storage that carries no build config), and an unrecognised
    // build-product string normalises to Neutral — both mean "we don't know",
    // which is a better answer than a confident wrong one.
    if (auto prod = storage_->Storage().product()) {
        product_ = ProductIdFromBuildProduct(prod->name);
        heroes_ = IsHeroesBuildProduct(prod->name);
    }

    // Everything the game has, not just what is enabled: the walk is the
    // expensive part (three quarters of a million entries on StarCraft II), so
    // it happens once and a filter change re-lists rather than re-enumerates.
    available_ = ResolveAvailable(product_);

    ProgressMonitor walk = m.Split(1);
    // entryCount() is what makes this a bar rather than a marquee. It is also
    // the only reason the library grew an accessor for it.
    walk.Begin("Indexing storage", storage_->Storage().entryCount());
    // Batched: at three quarters of a million entries a per-entry report would
    // cost more than the classification it is reporting on, and 4096 entries is
    // far below one frame's worth of walk.
    u64 seen = 0;
    bool cancelled = false;
#if WDX_ENABLE_OVERWATCH
    std::vector<ow::Guid> heroes;
    std::string locale;
#endif
    storage_->Storage().enumerate([&](const storages::casc::EnumerateEntry& e) {
        const BrowseType type = BrowseTypeOfFile(e.path) & available_;
#if WDX_ENABLE_OVERWATCH
        if (product_ == ProductId::Overwatch) {
            if (type == BrowseType::OwHero)
                heroes.push_back(ow::guidOfPath(e.path));
            else if (Any(type))
                Insert(std::string(e.path), OwDisplayPath(ow::guidOfPath(e.path)), type, true);
            if (locale.empty())
                locale = OwLocaleOfPath(e.path);
        } else
#endif
            if (Any(type))
            // A chain-less Warcraft III entry is the mod chain already resolved
            // — it reaches the file but does not say which mod it came from —
            // so it yields to the chained spelling of the same path when the
            // walk turns that up. No other product spells a mod chain at all,
            // which makes every one of its entries equal here and leaves the
            // old first-wins behaviour exactly as it was.
            Insert(std::string(e.path), CascToDisplay(e.path, product_), HasWc3ModChain(e.path));
        if ((++seen & 0xFFF) == 0) {
            walk.Worked(0x1000);
            if (walk.Cancelled()) {
                cancelled = true;
                return false;
            }
        }
        return true;
    });
    if (cancelled) {
        if (error)
            *error = "Open cancelled";
        storage_.reset();
        tree_ = Node{};
        return false;
    }
#if WDX_ENABLE_OVERWATCH
    const auto read = [this](const std::string& path) {
        auto bytes = storage_->Storage().readFile(std::string(OwLookupPath(path)));
        return bytes ? std::move(*bytes) : std::vector<u8>{};
    };
    for (const OwHeroEntry& hero : OwListHeroes(heroes, locale, read))
        Insert(OwAssetPath(hero.guid), (hero.playable ? "Heroes\\" : "Heroes\\Other\\") + hero.name,
               BrowseType::OwHero, true);
#endif
    return true;
}

std::size_t StorageBrowser::InsertMpqEntries(const std::string& archiveFile, std::string* error) {
#if WHITEOUT_HAS_MPQ
    std::string err;
    std::optional<storages::mpq::Storage> s = storages::mpq::Storage::open(archiveFile, &err);
    if (!s) {
        if (error)
            *error = err.empty() ? ("could not open MPQ: " + archiveFile) : err;
        return 0;
    }
    // MPQ paths are already '\'-separated and carry no mod prefix, so the
    // display form is the stored form.
    std::size_t inserted = 0;
    for (const auto& name : s->listFiles()) {
        if (Any(BrowseTypeOfFile(name) & available_)) {
            Insert(name, name);
            ++inserted;
        }
    }
    return inserted;
#else
    (void)archiveFile;
    if (error)
        *error = "this build has no MPQ support (enable the `mpq` feature)";
    return 0;
#endif
}

bool StorageBrowser::OpenMpq(const std::string& path, std::string* error) {
    root_ = path;
    // MPQ has no build config and therefore no product record at all, but
    // the only games that ship MPQs we can browse are Warcraft III and its
    // maps. Reporting Wc3 unconditionally is a statement about the format,
    // not a guess about this particular archive.
    product_ = ProductId::Wc3;
    heroes_ = false;
    available_ = ResolveAvailable(product_);
    std::string err;
    if (InsertMpqEntries(path, &err) == 0 && !err.empty()) {
        if (error)
            *error = err;
        return false;
    }
    // An archive that opened and held nothing browsable is still an open
    // archive — a map with no models in it is a legitimate answer, and the
    // empty-tree hint a host draws is a better one than a failure box.
    return true;
}

// Every .mpq in one directory, merged. What a pre-Reforged Warcraft III
// install is: War3.mpq holds the base game, War3x.mpq the expansion,
// War3Patch.mpq whatever a patch replaced — and no single one of them is a
// browsable game.
//
// A path present in two archives collapses to one entry, and which archive was
// read first does not matter: an MPQ stores no mod prefix, so both spell it
// identically and the tree records the same string either way. Which COPY a
// reader gets is decided when it reads, by whatever load order it walks the
// archives in — not here.
bool StorageBrowser::OpenMpqSet(const std::string& directory, std::string* error) {
    std::error_code ec;
    const std::filesystem::path base = FsPathFromUtf8(directory);
    if (!std::filesystem::is_directory(base, ec)) {
        if (error)
            *error = "not a directory: " + directory;
        return false;
    }

    // Load order, lowest priority first: the Warcraft III archives in the
    // order the game itself layers them, then anything else the directory
    // holds — a mod's archive, a renamed patch — so an install that does not
    // look like a retail one still browses. A name that is not present is
    // simply skipped; which of these ship depends on the version and on
    // whether the install is Reign of Chaos or The Frozen Throne.
    static const char* kKnownOrder[] = {"deprecated.mpq",  "war3.mpq",
                                        "war3x.mpq",       "war3local.mpq",
                                        "war3xlocal.mpq",  "war3patch.mpq"};
    std::vector<std::filesystem::path> known(std::size(kKnownOrder));
    std::vector<std::filesystem::path> extra;
    for (const auto& entry : std::filesystem::directory_iterator(
             base, std::filesystem::directory_options::skip_permission_denied, ec)) {
        if (!entry.is_regular_file(ec))
            continue;
        const std::string name = ToLower(PathToUtf8(entry.path().filename()));
        if (name.size() < 5 || name.compare(name.size() - 4, 4, ".mpq") != 0)
            continue;
        const auto it = std::find_if(std::begin(kKnownOrder), std::end(kKnownOrder),
                                     [&](const char* k) { return name == k; });
        if (it != std::end(kKnownOrder))
            known[static_cast<std::size_t>(it - std::begin(kKnownOrder))] = entry.path();
        else
            extra.push_back(entry.path());
    }
    std::sort(extra.begin(), extra.end());

    root_ = directory;
    product_ = ProductId::Wc3;
    heroes_ = false;
    available_ = ResolveAvailable(product_);

    std::size_t opened = 0;
    std::string lastErr;
    auto take = [&](const std::filesystem::path& p) {
        if (p.empty())
            return;
        std::string err;
        InsertMpqEntries(PathToUtf8(p), &err);
        if (err.empty())
            ++opened;
        else
            lastErr = std::move(err);
    };
    for (const auto& p : known)
        take(p);
    for (const auto& p : extra)
        take(p);

    if (opened == 0) {
        if (error)
            *error = lastErr.empty() ? ("no readable .mpq archives in " + directory) : lastErr;
        return false;
    }
    return true;
}

bool StorageBrowser::OpenFolder(const std::string& path, std::string* error) {
    std::error_code ec;
    const std::filesystem::path base = FsPathFromUtf8(path);
    if (!std::filesystem::is_directory(base, ec)) {
        if (error)
            *error = "not a directory: " + path;
        return false;
    }
    root_ = path;
    // A loose directory has no product record, and now that `.m2` and `.m3`
    // are browsable it cannot be assumed to be Warcraft III's either. Neutral
    // is the honest answer, and BrowseTypesFor turns it into "show everything"
    // — which is what a directory of mixed content deserves.
    product_ = ProductId::Neutral;
    heroes_ = false;
    available_ = ResolveAvailable(product_);

    // Skip-on-error so one unreadable subdirectory does not abort the walk —
    // a system folder the user pointed at may well contain some.
    std::filesystem::recursive_directory_iterator it(
        base, std::filesystem::directory_options::skip_permission_denied, ec);
    if (ec) {
        if (error)
            *error = "could not walk " + path + ": " + ec.message();
        return false;
    }
    // One bad entry must not cost the whole tree. The per-entry work is
    // guarded because converting a name that is not valid UTF-16 throws, and
    // the walk is advanced with the non-throwing overload — a range-for would
    // throw out of operator++.
    const std::filesystem::recursive_directory_iterator end;
    while (it != end) {
        try {
            const std::filesystem::directory_entry& entry = *it;
            std::error_code fe;
            if (entry.is_regular_file(fe) && !fe) {
                // The whole path: a unit file is told by its folder.
                const std::string full = PathToUtf8(entry.path());
                if (Any(BrowseTypeOfFile(full) & available_)) {
                    // Display relative to the root, with the tree's separator;
                    // the original stays absolute so a provider can open it
                    // directly.
                    std::string rel = PathToUtf8(std::filesystem::relative(entry.path(), base, fe));
                    if (!fe && !rel.empty()) {
                        for (char& c : rel)
                            if (c == '/')
                                c = '\\';
                        Insert(full, rel);
                    }
                }
            }
        } catch (...) {
            // Unreadable or unrepresentable: skip it and keep walking.
        }
        it.increment(ec);
        if (ec) {
            // The iterator cannot say where it stopped, so continuing risks
            // looping on the same failure. Keep what was found.
            ec.clear();
            break;
        }
    }
    return true;
}

const StorageBrowser::Node* StorageBrowser::NodeAt(const std::string& displayPath) const {
    std::vector<std::string> segs;
    SplitSegments(displayPath, segs);
    const Node* node = &tree_;
    for (const auto& s : segs) {
        auto it = node->folders.find(ToLower(s));
        if (it == node->folders.end())
            return nullptr;
        node = &it->second;
    }
    return node;
}

bool StorageBrowser::HoldsEnabled(const Node& parent, const std::string& key) const {
    auto it = parent.folders.find(key);
    return it != parent.folders.end() && Any(it->second.holds & enabled_);
}

void StorageBrowser::Refresh() {
    listing_ = Listing{};
    const Node* node = NodeAt(currentPath_);
    if (node) {
        const bool filtered = !filter_.empty();
        for (const auto& [key, disp] : node->folderDisplay) {
            if (!HoldsEnabled(*node, key))
                continue;
            ++listing_.folderTotal;
            if (!filtered || MatchesFilter(disp, filter_))
                listing_.folders.push_back(disp);
        }
        for (const auto& [key, file] : node->files) {
            if (!Any(file.type & enabled_))
                continue;
            ++listing_.fileTotal;
            if (!filtered || MatchesFilter(file.display, filter_))
                listing_.modelFiles.push_back(file.display);
        }
        auto ci = [](const std::string& a, const std::string& b) {
            return ToLower(a) < ToLower(b);
        };
        std::sort(listing_.folders.begin(), listing_.folders.end(), ci);
        std::sort(listing_.modelFiles.begin(), listing_.modelFiles.end(), ci);
    }
    SplitSegments(currentPath_, breadcrumb_);
}

void StorageBrowser::Descend(const std::string& folderName) {
    if (folderName.empty())
        return;
    if (!currentPath_.empty())
        currentPath_.push_back('\\');
    currentPath_ += folderName;
    Refresh();
}

void StorageBrowser::Ascend() {
    std::vector<std::string> segs;
    SplitSegments(currentPath_, segs);
    if (segs.empty())
        return;
    segs.pop_back();
    currentPath_ = JoinSegments(segs);
    Refresh();
}

void StorageBrowser::NavigateTo(const std::string& displayPath) {
    std::vector<std::string> segs;
    SplitSegments(displayPath, segs);
    currentPath_ = JoinSegments(segs);
    Refresh();
}

void StorageBrowser::EnsureTreeCache() const {
    if (!treeCacheDirty_)
        return;
    treeCacheDirty_ = false;
    treeKeep_.clear();
    treeMatches_ = 0;
    if (!filter_.empty())
        MarkTreeMatches(tree_, {});
}

bool StorageBrowser::MarkTreeMatches(const Node& node, const std::string& path) const {
    bool any = false;
    for (const auto& [key, disp] : node.folderDisplay) {
        auto sub = node.folders.find(key);
        if (sub == node.folders.end())
            continue;
        const std::string child = ChildDisplay(path, disp);
        if (MarkTreeMatches(sub->second, child)) {
            treeKeep_.insert(ToLower(child));
            any = true;
        }
    }
    for (const auto& [key, file] : node.files) {
        // The type mask first: a `.wmo` beside a matching `.m2` must not keep a
        // folder alive that has nothing browsable in it.
        if (!Any(file.type & enabled_))
            continue;
        if (MatchesFilter(ChildDisplay(path, file.display), filter_)) {
            ++treeMatches_;
            any = true;
        }
    }
    return any;
}

StorageBrowser::TreeListing StorageBrowser::TreeChildren(const std::string& displayPath) const {
    TreeListing out;
    const Node* node = NodeAt(displayPath);
    if (!node)
        return out;
    const bool filtered = !filter_.empty();
    if (filtered)
        EnsureTreeCache();
    for (const auto& [key, disp] : node->folderDisplay) {
        if (!HoldsEnabled(*node, key))
            continue;
        if (filtered && !treeKeep_.count(ToLower(ChildDisplay(displayPath, disp))))
            continue;
        out.folders.push_back(disp);
    }
    for (const auto& [key, file] : node->files) {
        if (!Any(file.type & enabled_))
            continue;
        if (filtered && !MatchesFilter(ChildDisplay(displayPath, file.display), filter_))
            continue;
        out.files.push_back(file.display);
    }
    // folderDisplay is already keyed by the lowercase name; the files are not.
    auto ci = [](const std::string& a, const std::string& b) { return ToLower(a) < ToLower(b); };
    std::sort(out.files.begin(), out.files.end(), ci);
    return out;
}

std::string StorageBrowser::ChildPathAt(const std::string& displayPath,
                                        const std::string& fileName) const {
    const Node* node = NodeAt(displayPath);
    if (!node)
        return {};
    auto it = node->files.find(ToLower(fileName));
    return it != node->files.end() ? it->second.archive : std::string{};
}

std::size_t StorageBrowser::TreeVisibleFolderCount() const {
    EnsureTreeCache();
    return treeKeep_.size();
}

std::size_t StorageBrowser::TreeMatchCount() const {
    EnsureTreeCache();
    return treeMatches_;
}

std::string StorageBrowser::ChildPath(const std::string& fileName) const {
    const Node* node = NodeAt(currentPath_);
    if (!node)
        return {};
    auto it = node->files.find(ToLower(fileName));
    return it != node->files.end() ? it->second.archive : std::string{};
}

} // namespace whiteout::flakes::io
