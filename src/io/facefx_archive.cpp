#include "facefx_archive.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace whiteout::flakes::io {

namespace {

constexpr u32 kNone = 0xFFFFFFFFu;
// An AVL tree is as deep as the log of its size; one that nests deeper is not
// the SDK's.
constexpr u32 kMaxDepth = 64;
// What `operator<<(FxArchive&, T*&)` writes after the class name: its sizeof.
constexpr u32 kAnimSize = 336;
constexpr u32 kEditorDataSize = 528;

/// The SDK's string hash: `h = h * 33 + c` from 5381 over signed chars, cut to
/// a table's bins (7 bits for classes, 11 for the graph's node table).
u32 Djb(std::string_view text, u32 bits) {
    u32 h = 5381;
    for (const char c : text)
        h = h * 33u + static_cast<u32>(static_cast<i32>(static_cast<signed char>(c)));
    return h & ((1u << bits) - 1u);
}

// ============================================================================
// Reading (tools/facefx_oracle/ffx_read.py)
// ============================================================================

class Reader {
public:
    explicit Reader(std::span<const u8> bytes) : bytes_(bytes) {}

    bool Ok() const {
        return ok_;
    }
    const std::string& Error() const {
        return error_;
    }
    usize At() const {
        return at_;
    }
    void Fail(std::string why) {
        if (ok_) {
            ok_ = false;
            error_ = std::move(why);
        }
    }

    // ---- primitives ----
    bool Has(usize count) {
        if (ok_ && count > bytes_.size() - at_)
            Fail("read past the end at byte " + std::to_string(at_));
        return ok_;
    }
    usize Left() const {
        return bytes_.size() - at_;
    }
    template <class T>
    T Raw() {
        T value{};
        if (Has(sizeof(T))) {
            std::memcpy(&value, bytes_.data() + at_, sizeof(T));
            at_ += sizeof(T);
        }
        return value;
    }
    u8 U8() {
        return Raw<u8>();
    }
    u16 U16() {
        return Raw<u16>();
    }
    i16 I16() {
        return Raw<i16>();
    }
    u32 U32() {
        return Raw<u32>();
    }
    i32 I32() {
        return Raw<i32>();
    }
    i64 I64() {
        return Raw<i64>();
    }
    f32 F32() {
        return Raw<f32>();
    }
    bool Bool() {
        const u32 value = U32();
        if (value > 1)
            Fail("a bool of " + std::to_string(value));
        return value == 1;
    }
    template <usize N>
    std::array<f32, N> F32s() {
        std::array<f32, N> out{};
        for (f32& value : out)
            value = F32();
        return out;
    }
    std::string String() {
        const u32 length = U32();
        std::string out;
        if (Has(length)) {
            out.assign(reinterpret_cast<const char*>(bytes_.data() + at_), length);
            at_ += length;
        }
        return out;
    }
    std::u16string Wide() {
        const u32 length = U32();
        std::u16string out;
        if (ok_ && length > Left() / 2)
            Fail("a wide string past the end at byte " + std::to_string(at_));
        if (ok_) {
            out.resize(length);
            std::memcpy(out.data(), bytes_.data() + at_, static_cast<usize>(length) * 2);
            at_ += static_cast<usize>(length) * 2;
        }
        return out;
    }
    /// `FxArray<T>`: a count, then each element. Every element takes a byte at
    /// least, so a count past what is left is not the SDK's.
    template <class T, class Element>
    std::vector<T> Array(Element&& element) {
        const u32 count = U32();
        std::vector<T> out;
        if (ok_ && count > Left())
            Fail("an array of " + std::to_string(count) + " past the end");
        if (!ok_)
            return out;
        out.reserve(count);
        for (u32 i = 0; i < count && ok_; ++i)
            out.push_back(element());
        return out;
    }

    // ---- the archive's shapes ----
    /// A name: an index into the directory's name table.
    std::string Name() {
        const u32 index = U32();
        const auto found = names_.find(index);
        if (ok_ && found == names_.end())
            Fail("name " + std::to_string(index) + " is not in the table");
        return ok_ ? found->second : std::string();
    }
    /// The class must have been written at @p version, the one the game's SDK
    /// writes; anything else is a layout this reader does not know.
    void Need(const char* name, u16 version) {
        const auto found = classes_.find(name);
        if (found == classes_.end() || found->second != version)
            Fail(std::string(name) + " is " +
                 (found == classes_.end() ? std::string("not listed") : "v" + std::to_string(found->second)) +
                 ", not v" + std::to_string(version));
    }
    /// An object id met for the first time: the next one, in a file the SDK
    /// wrote (ids are handed out from 0 in write order).
    bool Define(u32 id) {
        if (id != nextId_) {
            Fail("object id " + std::to_string(id) + " out of order");
            return false;
        }
        ++nextId_;
        return true;
    }
    bool Seen(u32 id) const {
        return id < nextId_;
    }
    /// `FxTreeBase`: a count, then the root as a pointer. A node is its key and
    /// value (@p entry, handed its depth), its height, its parent (an id
    /// already read), its left and right inline, and its balance.
    template <class Entry>
    void Tree(Entry&& entry) {
        const u32 count = U32();
        u32 nodes = 0;
        TreePointer(entry, 0, nodes);
        if (ok_ && nodes != count)
            Fail("a tree of " + std::to_string(count) + " holds " + std::to_string(nodes));
    }
    /// `operator<<(FxArchive&, T*&)`: an id; the first time, the class's name,
    /// its size and the object, which @p body reads. False for a null pointer.
    template <class Body>
    bool Polymorphic(const char* cls, u32 size, Body&& body) {
        const u32 id = U32();
        if (!ok_ || id == kNone)
            return false;
        if (Seen(id)) {
            Fail(std::string("a shared ") + cls);
            return false;
        }
        if (!Define(id))
            return false;
        const std::string name = Name();
        const u32 stored = U32();
        if (ok_ && (name != cls || stored != size))
            Fail("a " + name + " of " + std::to_string(stored) + " bytes where a " + cls + " was expected");
        if (ok_)
            body();
        return ok_;
    }

    // ---- header and directory ----
    void Header(FaceFxArchiveHeader& header) {
        if (!Has(4) || std::memcmp(bytes_.data(), "FACE", 4) != 0) {
            Fail("not a little-endian FaceFX archive");
            return;
        }
        at_ += 4;
        header.sdk = U32();
        header.format = U32();
        if (ok_ && (header.sdk < 1700 || header.format != 13))
            Fail("SDK " + std::to_string(header.sdk) + ", file format " + std::to_string(header.format));
        header.licensee = String();
        header.project = String();
        header.licenseeVersion = U32();
    }
    void Directory() {
        const u16 version = U16();
        if (ok_ && version != 2)
            Fail("directory v" + std::to_string(version));
        U32(); // classes over all bins
        const u32 bins = U32();
        for (u32 b = 0; b < bins && ok_; ++b) {
            U32(); // which bin
            Tree([&](u32) {
                std::string name = String();
                classes_[std::move(name)] = U16();
            });
        }
        Tree([&](u32) {
            const u32 index = U32();
            names_[index] = String();
        });
        Tree([&](u32) {
            String();
            U32();
        });
        // `operator<<(FxArchive&, FxName&)` reads a string inline before v1.
        Need("FxName", 1);
    }

    // ---- the actor ----
    FaceFxTransform Transform() {
        FaceFxTransform t;
        t.pos = F32s<3>();
        t.rot = F32s<4>();
        t.scale = F32s<3>();
        return t;
    }
    void Bones(std::vector<FaceFxBone>& bones) {
        Need("FxMasterBoneList", 7);
        bones = Array<FaceFxBone>([&] {
            FaceFxBone bone;
            bone.weightNode = I32();
            bone.name = Name();
            bone.bind = Transform();
            bone.weighted = Transform();
            bone.weight = F32();
            bone.links = Array<FaceFxBoneLink>([&] {
                FaceFxBoneLink link;
                link.node = U32();
                link.delta = Transform();
                return link;
            });
            return bone;
        });
    }
    FaceFxBitset Bitset() {
        FaceFxBitset set;
        set.bits = U32();
        const u32 words = (set.bits + 31u) / 32u;
        if (ok_ && words > Left() / 4)
            Fail("a bitset past the end");
        for (u32 w = 0; w < words && ok_; ++w)
            set.words.push_back(U32());
        return set;
    }
    void Graph(FaceFxGraph& graph) {
        Need("FxCompiledFaceGraph", 5);
        graph.nodes = Array<FaceFxGraphNode>([&] {
            FaceFxGraphNode node;
            node.type = I32();
            node.min = F32();
            node.invMin = F32();
            node.max = F32();
            node.invMax = F32();
            node.inputOp = I32();
            node.links = Array<FaceFxGraphLink>([&] {
                FaceFxGraphLink link;
                link.input = U32();
                link.pad = F32();
                link.function = I32();
                link.params = Array<f32>([&] { return F32(); });
                return link;
            });
            return node;
        });
        graph.names = Array<std::string>([&] { return Name(); });
        graph.userProps = Array<std::vector<FaceFxUserProperty>>([&] {
            return Array<FaceFxUserProperty>([&] {
                FaceFxUserProperty property;
                property.name = Name();
                property.type = I32();
                property.intValue = I32();
                property.floatValue = F32();
                property.choices = Array<std::string>([&] { return String(); });
                return property;
            });
        });
        graph.alwaysOn = Bitset();
        graph.pvs = Array<FaceFxBitset>([&] { return Bitset(); });
        graph.defaults = Array<f32>([&] { return F32(); });
        // The node table: derived from the names, and rebuilt on write.
        U32();
        const u32 bins = U32();
        for (u32 b = 0; b < bins && ok_; ++b) {
            U32();
            Tree([&](u32) {
                String();
                U32();
            });
        }
        graph.flag = Bool();
    }
    void AnimGroup(FaceFxAnimGroup& group) {
        Need("FxAnimGroup", 1);
        group.name = Name();
        // Kept in level order: inserting an AVL tree's nodes level by level
        // grows the same tree again, whatever order it was first built in.
        std::vector<std::pair<u32, FaceFxAnim>> anims;
        Tree([&](u32 depth) {
            const std::string key = Name();
            FaceFxAnim anim;
            Polymorphic("FxAnim", kAnimSize, [&] { Anim(anim); });
            // The writer files each animation under its own name.
            if (ok_ && key != anim.name)
                Fail("animation '" + anim.name + "' filed as '" + key + "'");
            anims.emplace_back(depth, std::move(anim));
        });
        std::stable_sort(anims.begin(), anims.end(),
                         [](const auto& a, const auto& b) { return a.first < b.first; });
        for (auto& [depth, anim] : anims)
            group.anims.push_back(std::move(anim));
        Tree([&](u32) { Fail("nested animation groups"); });
    }
    void PhonemeMap(FaceFxPhonemeMap& map) {
        Need("FxPhonemeMap", 3);
        map.map = Array<FaceFxPhonemeMap::Entry>([&] {
            FaceFxPhonemeMap::Entry entry;
            entry.phoneme = I32();
            entry.target = Name();
            entry.amount = F32();
            return entry;
        });
        map.targets = Array<FaceFxPhonemeMap::Target>([&] {
            FaceFxPhonemeMap::Target target;
            target.name = Name();
            target.value = I32();
            return target;
        });
    }
    void Actor(FaceFxArchive& archive) {
        Need("FxActor", 5);
        archive.name = Name();
        archive.published = Bool();
        Bones(archive.bones);
        Graph(archive.graph);
        AnimGroup(archive.defaultGroup);
        archive.groups = Array<FaceFxAnimGroup>([&] {
            FaceFxAnimGroup group;
            AnimGroup(group);
            return group;
        });
        PhonemeMap(archive.phonemes);
        archive.userData = String();
    }

    // ---- animations ----
    FaceFxEvent Event() {
        Need("FxEvent", 3);
        FaceFxEvent event;
        event.a = Name();
        event.b = Name();
        event.f = F32s<5>();
        event.flag = Bool();
        event.c = Name();
        event.u0 = U32();
        event.u1 = U32();
        event.id = I64();
        event.u2 = U32();
        return event;
    }
    FaceFxEventList EventList() {
        Need("FxEventList", 3);
        FaceFxEventList list;
        list.events = Array<FaceFxEvent>([&] { return Event(); });
        list.times = Array<f32>([&] { return F32(); });
        list.more = Array<FaceFxEvent>([&] { return Event(); });
        list.names = Array<std::string>([&] { return Name(); });
        return list;
    }
    FaceFxEventTemplate EventTemplate() {
        Need("FxEventTemplate", 2);
        FaceFxEventTemplate t;
        t.groups = Array<FaceFxChildEventGroup>([&] {
            FaceFxChildEventGroup group;
            group.events = Array<FaceFxChildEvent>([&] {
                Need("FxChildEvent", 2);
                FaceFxChildEvent e;
                e.u = U32();
                e.a = Name();
                e.b = Name();
                for (auto& range : e.ranges)
                    range = F32s<2>();
                e.c = Name();
                e.byte = U8();
                e.f = F32();
                for (auto& range : e.ranges2)
                    range = F32s<2>();
                return e;
            });
            group.weights = Array<f32>([&] { return F32(); });
            return group;
        });
        t.id = I64();
        t.next = U32();
        return t;
    }
    void Anim(FaceFxAnim& anim) {
        Need("FxAnim", 10);
        anim.name = Name();
        anim.curves = Array<FaceFxCurve>([&] {
            Need("FxAnimCurve", 3);
            FaceFxCurve curve;
            curve.name = Name();
            curve.keys = Array<std::array<f32, 4>>([&] { return F32s<4>(); });
            return curve;
        });
        if (U32() != 0)
            Fail("compressed animation curves");
        anim.audioPath = String();
        anim.s1 = String();
        anim.u = U32();
        anim.events = EventList();
        anim.eventTemplate = EventTemplate();
        Need("FxPhonWordList", 4);
        anim.words.phonemes = Array<FaceFxPhoneme>([&] {
            FaceFxPhoneme p;
            p.phoneme = I32();
            p.start = F32();
            p.end = F32();
            p.x = I32();
            return p;
        });
        anim.words.words = Array<FaceFxWord>([&] {
            FaceFxWord word;
            word.text = Wide();
            word.first = U32();
            word.last = U32();
            return word;
        });
        anim.words.f = F32();
        FaceFxEditorData editor;
        if (Polymorphic("FxAnimEditorOnlyData", kEditorDataSize, [&] { EditorData(editor); }))
            anim.editor = std::move(editor);
        anim.times = F32s<5>();
    }
    void EditorData(FaceFxEditorData& d) {
        Need("FxAnimEditorOnlyData", 6);
        d.s0 = String();
        d.s1 = String();
        d.w = Wide();
        d.owners = Array<FaceFxEditorData::Owner>([&] {
            FaceFxEditorData::Owner owner;
            owner.name = Name();
            owner.flag = Bool();
            return owner;
        });
        for (std::string& s : d.strings)
            s = String();
        d.eventTemplate = EventTemplate();
        d.events = EventList();
        d.blob = String();
        Need("FxPreviewAnimationSettings", 0);
        d.preview.i = I32();
        d.preview.s = String();
        d.preview.f = F32s<4>();
        d.preview.flag = Bool();
        d.i = I32();
    }

private:
    template <class Entry>
    void TreePointer(Entry& entry, u32 depth, u32& nodes) {
        const u32 id = U32();
        if (!ok_ || id == kNone || Seen(id))
            return;
        if (depth > kMaxDepth) {
            Fail("a tree nested past " + std::to_string(kMaxDepth));
            return;
        }
        if (!Define(id))
            return;
        entry(depth);
        U32(); // height
        for (int link = 0; link < 3 && ok_; ++link) // parent, left, right
            TreePointer(entry, depth + 1, nodes);
        I16(); // balance
        ++nodes;
    }

    std::span<const u8> bytes_;
    usize at_ = 0;
    bool ok_ = true;
    std::string error_;
    u32 nextId_ = 0;
    std::unordered_map<std::string, u16> classes_;
    std::unordered_map<u32, std::string> names_;
};

// ============================================================================
// Writing (tools/facefx_oracle/ffx_write.py)
// ============================================================================

/// `FxAVLTree`: a node keeps its height, and its balance is height(right) -
/// height(left). Keys compare as numbers or as unsigned bytes.
template <class Key, class Value>
class Avl {
public:
    struct Node {
        Key key;
        Value value;
        i32 left = -1, right = -1, parent = -1;
        u32 height = 1;
    };

    void Insert(const Key& key, const Value& value) {
        root = Into(root, key, value);
        nodes[static_cast<usize>(root)].parent = -1;
    }
    i32 Balance(i32 n) const {
        return static_cast<i32>(Height(At(n).right)) - static_cast<i32>(Height(At(n).left));
    }
    const Node& At(i32 n) const {
        return nodes[static_cast<usize>(n)];
    }

    std::vector<Node> nodes;
    i32 root = -1;
    u32 count = 0;

private:
    Node& At(i32 n) {
        return nodes[static_cast<usize>(n)];
    }
    u32 Height(i32 n) const {
        return n < 0 ? 0u : At(n).height;
    }
    void Fix(i32 n) {
        At(n).height = 1 + std::max(Height(At(n).left), Height(At(n).right));
    }
    i32 Rotate(i32 x, bool left) {
        const i32 y = left ? At(x).right : At(x).left;
        const i32 inner = left ? At(y).left : At(y).right;
        if (left) {
            At(x).right = inner;
            At(y).left = x;
        } else {
            At(x).left = inner;
            At(y).right = x;
        }
        if (inner >= 0)
            At(inner).parent = x;
        At(y).parent = At(x).parent;
        At(x).parent = y;
        Fix(x);
        Fix(y);
        return y;
    }
    i32 Rebalance(i32 n) {
        Fix(n);
        const i32 b = Balance(n);
        if (b > 1) {
            if (Balance(At(n).right) < 0) {
                const i32 turned = Rotate(At(n).right, false);
                At(n).right = turned;
            }
            return Rotate(n, true);
        }
        if (b < -1) {
            if (Balance(At(n).left) > 0) {
                const i32 turned = Rotate(At(n).left, true);
                At(n).left = turned;
            }
            return Rotate(n, false);
        }
        return n;
    }
    i32 Into(i32 n, const Key& key, const Value& value) {
        if (n < 0) {
            ++count;
            nodes.push_back(Node{key, value});
            return static_cast<i32>(nodes.size() - 1);
        }
        if (key < At(n).key) {
            const i32 child = Into(At(n).left, key, value);
            At(n).left = child;
            At(child).parent = n;
        } else if (At(n).key < key) {
            const i32 child = Into(At(n).right, key, value);
            At(n).right = child;
            At(child).parent = n;
        } else {
            return n;
        }
        return Rebalance(n);
    }
};

class Writer {
public:
    std::vector<u8> Write(const FaceFxArchive& archive) {
        // Pass 1 learns the directory and writes nothing.
        writing_ = false;
        nextId_ = 0;
        Actor(archive);
        writing_ = true;
        nextId_ = 0;
        out_.clear();
        const FaceFxArchiveHeader& h = archive.header;
        out_.insert(out_.end(), {'F', 'A', 'C', 'E'});
        U32(h.sdk);
        U32(h.format);
        String(h.licensee);
        String(h.project);
        U32(h.licenseeVersion);
        Directory();
        Actor(archive);
        return std::move(out_);
    }

private:
    // ---- primitives ----
    template <class T>
    void Raw(T value) {
        if (!writing_)
            return;
        const auto* at = reinterpret_cast<const u8*>(&value);
        out_.insert(out_.end(), at, at + sizeof(T));
    }
    void U8(u8 v) {
        Raw(v);
    }
    void U16(u16 v) {
        Raw(v);
    }
    void I16(i16 v) {
        Raw(v);
    }
    void U32(u32 v) {
        Raw(v);
    }
    void I32(i32 v) {
        Raw(v);
    }
    void I64(i64 v) {
        Raw(v);
    }
    void F32(f32 v) {
        Raw(v);
    }
    void Bool(bool v) {
        U32(v ? 1u : 0u);
    }
    template <usize N>
    void F32s(const std::array<f32, N>& values) {
        for (const f32 v : values)
            F32(v);
    }
    void String(const std::string& text) {
        U32(static_cast<u32>(text.size()));
        if (writing_)
            out_.insert(out_.end(), text.begin(), text.end());
    }
    void Wide(const std::u16string& text) {
        U32(static_cast<u32>(text.size()));
        for (const char16_t unit : text)
            Raw(static_cast<u16>(unit));
    }
    template <class T, class Element>
    void Array(const std::vector<T>& items, Element&& element) {
        U32(static_cast<u32>(items.size()));
        for (const T& item : items)
            element(item);
    }

    // ---- the directory, as the serializers meet it ----
    /// `SerializeClassVersion`: a class is listed at its version the first time.
    void Class(const char* name, u16 version) {
        if (classVersion_.emplace(name, version).second)
            classOrder_.emplace_back(name, version);
    }
    /// A name gets the next index the first time it is written (`AddName`).
    void Name(const std::string& text) {
        Class("FxName", 1);
        const auto [at, added] = nameIndex_.emplace(text, static_cast<u32>(names_.size()));
        if (added)
            names_.push_back(text);
        U32(at->second);
    }
    void Object() {
        Class("FxObject", 0);
    }
    void Named(const std::string& name) {
        Object();
        Class("FxNamedObject", 0);
        Name(name);
    }
    u32 NewId() {
        return nextId_++;
    }
    /// Depth first from the root, each node an `FxObject`: its id, @p entry's
    /// key and value, its height, its parent's id, its children, its balance.
    template <class Key, class Value, class Entry>
    void Tree(const Avl<Key, Value>& tree, Entry&& entry) {
        U32(tree.count);
        std::vector<u32> ids(tree.nodes.size(), kNone);
        const auto pointer = [&](auto&& self, i32 n) -> void {
            if (n < 0) {
                U32(kNone);
                return;
            }
            const auto& node = tree.At(n);
            ids[static_cast<usize>(n)] = NewId();
            U32(ids[static_cast<usize>(n)]);
            Object();
            entry(node);
            U32(node.height);
            U32(node.parent >= 0 ? ids[static_cast<usize>(node.parent)] : kNone);
            self(self, node.left);
            self(self, node.right);
            I16(static_cast<i16>(tree.Balance(n)));
        };
        pointer(pointer, tree.root);
    }
    template <class Body>
    void Polymorphic(const std::string& cls, u32 size, Body&& body) {
        U32(NewId());
        Name(cls);
        U32(size);
        body();
    }
    void Directory() {
        U16(2);
        // `SetInternalDataState` lists `FxObject` before the table is written.
        Object();
        std::map<u32, Avl<std::string, u16>> bins;
        for (const auto& [name, version] : classOrder_)
            bins[Djb(name, 7)].Insert(name, version);
        U32(static_cast<u32>(classOrder_.size()));
        U32(static_cast<u32>(bins.size()));
        for (const auto& [bin, tree] : bins) {
            U32(bin);
            Tree(tree, [&](const auto& node) {
                String(node.key);
                U16(node.value);
            });
        }
        Avl<u32, std::string> byIndex;
        Avl<std::string, u32> byName;
        for (u32 i = 0; i < names_.size(); ++i) {
            byIndex.Insert(i, names_[i]);
            byName.Insert(names_[i], i);
        }
        Tree(byIndex, [&](const auto& node) {
            U32(node.key);
            String(node.value);
        });
        Tree(byName, [&](const auto& node) {
            String(node.key);
            U32(node.value);
        });
    }

    // ---- the actor ----
    void Transform(const FaceFxTransform& t) {
        F32s(t.pos);
        F32s(t.rot);
        F32s(t.scale);
    }
    void Actor(const FaceFxArchive& a) {
        Named(a.name);
        Class("FxActor", 5);
        Bool(a.published);
        Class("FxMasterBoneList", 7);
        U32(static_cast<u32>(a.bones.size()));
        for (const FaceFxBone& bone : a.bones) {
            I32(bone.weightNode);
            Named(bone.name);
            Class("FxBone", 0);
            Transform(bone.bind);
            Transform(bone.weighted);
            F32(bone.weight);
            U32(static_cast<u32>(bone.links.size()));
            for (const FaceFxBoneLink& link : bone.links) {
                U32(link.node);
                Transform(link.delta);
            }
        }
        Graph(a.graph);
        AnimGroup(a.defaultGroup);
        Array(a.groups, [&](const FaceFxAnimGroup& group) { AnimGroup(group); });
        Object();
        Class("FxPhonemeMap", 3);
        Array(a.phonemes.map, [&](const FaceFxPhonemeMap::Entry& e) {
            I32(e.phoneme);
            Name(e.target);
            F32(e.amount);
        });
        Array(a.phonemes.targets, [&](const FaceFxPhonemeMap::Target& t) {
            Name(t.name);
            I32(t.value);
        });
        String(a.userData);
    }
    void Bitset(const FaceFxBitset& set) {
        U32(set.bits);
        for (const u32 word : set.words)
            U32(word);
    }
    void Graph(const FaceFxGraph& g) {
        Class("FxCompiledFaceGraph", 5);
        U32(static_cast<u32>(g.nodes.size()));
        for (const FaceFxGraphNode& node : g.nodes) {
            I32(node.type);
            F32(node.min);
            F32(node.invMin);
            F32(node.max);
            F32(node.invMax);
            I32(node.inputOp);
            U32(static_cast<u32>(node.links.size()));
            for (const FaceFxGraphLink& link : node.links) {
                U32(link.input);
                F32(link.pad);
                I32(link.function);
                Array(link.params, [&](f32 v) { F32(v); });
            }
        }
        Array(g.names, [&](const std::string& name) { Name(name); });
        Array(g.userProps, [&](const std::vector<FaceFxUserProperty>& props) {
            Array(props, [&](const FaceFxUserProperty& p) {
                Named(p.name);
                Class("FxFaceGraphNodeUserProperty", 0);
                I32(p.type);
                I32(p.intValue);
                F32(p.floatValue);
                Array(p.choices, [&](const std::string& s) { String(s); });
            });
        });
        Bitset(g.alwaysOn);
        Array(g.pvs, [&](const FaceFxBitset& set) { Bitset(set); });
        Array(g.defaults, [&](f32 v) { F32(v); });
        // `FxHashTable<FxString, u32, 11>`: node name -> index, in node order.
        std::map<u32, Avl<std::string, u32>> bins;
        for (u32 i = 0; i < g.names.size(); ++i)
            bins[Djb(g.names[i], 11)].Insert(g.names[i], i);
        U32(static_cast<u32>(g.names.size()));
        U32(static_cast<u32>(bins.size()));
        for (const auto& [bin, tree] : bins) {
            U32(bin);
            Tree(tree, [&](const auto& node) {
                String(node.key);
                U32(node.value);
            });
        }
        Bool(g.flag);
    }
    void AnimGroup(const FaceFxAnimGroup& g) {
        Named(g.name);
        Class("FxAnimGroup", 1);
        Avl<std::string, u32> anims;
        for (u32 i = 0; i < g.anims.size(); ++i)
            anims.Insert(g.anims[i].name, i);
        Tree(anims, [&](const auto& node) {
            Name(node.key);
            Polymorphic("FxAnim", kAnimSize, [&] { Anim(g.anims[node.value]); });
        });
        Tree(Avl<std::string, u32>{}, [](const auto&) {});
    }

    // ---- animations ----
    void Event(const FaceFxEvent& e) {
        Class("FxEvent", 3);
        Name(e.a);
        Name(e.b);
        F32s(e.f);
        Bool(e.flag);
        Name(e.c);
        U32(e.u0);
        U32(e.u1);
        I64(e.id);
        U32(e.u2);
    }
    void EventList(const FaceFxEventList& l) {
        Class("FxEventList", 3);
        Array(l.events, [&](const FaceFxEvent& e) { Event(e); });
        Array(l.times, [&](f32 v) { F32(v); });
        Array(l.more, [&](const FaceFxEvent& e) { Event(e); });
        Array(l.names, [&](const std::string& n) { Name(n); });
    }
    void EventTemplate(const FaceFxEventTemplate& t) {
        Class("FxEventTemplate", 2);
        Array(t.groups, [&](const FaceFxChildEventGroup& group) {
            Class("FxChildEventGroup", 0);
            Array(group.events, [&](const FaceFxChildEvent& e) {
                Class("FxChildEvent", 2);
                U32(e.u);
                Name(e.a);
                Name(e.b);
                for (const auto& range : e.ranges)
                    F32s(range);
                Name(e.c);
                U8(e.byte);
                F32(e.f);
                for (const auto& range : e.ranges2)
                    F32s(range);
            });
            Array(group.weights, [&](f32 v) { F32(v); });
        });
        I64(t.id);
        U32(t.next);
    }
    void Anim(const FaceFxAnim& a) {
        Named(a.name);
        Class("FxAnim", 10);
        Array(a.curves, [&](const FaceFxCurve& curve) {
            Named(curve.name);
            Class("FxAnimCurve", 3);
            U32(static_cast<u32>(curve.keys.size()));
            for (const auto& key : curve.keys)
                F32s(key);
        });
        U32(0); // compressed curves
        String(a.audioPath);
        String(a.s1);
        U32(a.u);
        EventList(a.events);
        EventTemplate(a.eventTemplate);
        Object();
        Class("FxPhonWordList", 4);
        Array(a.words.phonemes, [&](const FaceFxPhoneme& p) {
            I32(p.phoneme);
            F32(p.start);
            F32(p.end);
            I32(p.x);
        });
        Array(a.words.words, [&](const FaceFxWord& w) {
            Wide(w.text);
            U32(w.first);
            U32(w.last);
        });
        F32(a.words.f);
        if (a.editor)
            Polymorphic("FxAnimEditorOnlyData", kEditorDataSize, [&] { EditorData(*a.editor); });
        else
            U32(kNone);
        F32s(a.times);
    }
    void EditorData(const FaceFxEditorData& d) {
        Object();
        Class("FxAnimEditorOnlyData", 6);
        String(d.s0);
        String(d.s1);
        Wide(d.w);
        Array(d.owners, [&](const FaceFxEditorData::Owner& o) {
            Name(o.name);
            Bool(o.flag);
        });
        for (const std::string& s : d.strings)
            String(s);
        EventTemplate(d.eventTemplate);
        EventList(d.events);
        String(d.blob);
        Object();
        Class("FxPreviewAnimationSettings", 0);
        I32(d.preview.i);
        String(d.preview.s);
        F32s(d.preview.f);
        Bool(d.preview.flag);
        I32(d.i);
    }

    bool writing_ = false;
    std::vector<u8> out_;
    u32 nextId_ = 0;
    std::vector<std::pair<std::string, u16>> classOrder_;
    std::unordered_map<std::string, u16> classVersion_;
    std::vector<std::string> names_;
    std::unordered_map<std::string, u32> nameIndex_;
};

} // namespace

std::optional<FaceFxArchive> ReadFaceFxArchive(std::span<const u8> bytes, std::string* error) {
    Reader in(bytes);
    FaceFxArchive archive;
    in.Header(archive.header);
    if (in.Ok())
        in.Directory();
    if (in.Ok())
        in.Actor(archive);
    if (in.Ok() && in.At() != bytes.size())
        in.Fail(std::to_string(bytes.size() - in.At()) + " byte(s) after the actor");
    if (!in.Ok()) {
        if (error)
            *error = in.Error();
        return std::nullopt;
    }
    return archive;
}

std::vector<u8> WriteFaceFxArchive(const FaceFxArchive& archive) {
    return Writer().Write(archive);
}

} // namespace whiteout::flakes::io
