#include "io/smart/name_pattern.h"

#include <algorithm>
#include <memory>

namespace whiteout::flakes::io {

namespace {

constexpr u32 kEndless = 0xFFFFFFFFu;

bool IsWordByte(u8 c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c >= 0x80;
}

} // namespace

struct NamePattern::Node {
    enum class Kind : u8 { Nothing, Set, Row, Either, Repeat, Group, Begin, End, Edge, NoEdge, Look };
    Kind kind = Kind::Nothing;
    Bytes set;
    std::vector<std::unique_ptr<Node>> parts;
    u32 least = 0, most = 0;
    bool greedy = true;
    u32 group = 0;                    ///< 0 for one that keeps nothing.
    bool ahead = true, found = true;  ///< Of Look.

    /// What it can begin with; true when it can also take nothing.
    bool First(Bytes& out) const {
        switch (kind) {
        case Kind::Set:
            out |= set;
            return false;
        case Kind::Row:
            for (const auto& part : parts)
                if (!part->First(out))
                    return false;
            return true;
        case Kind::Either: {
            bool empty = false;
            for (const auto& part : parts)
                empty |= part->First(out);
            return empty;
        }
        case Kind::Repeat:
            return parts[0]->First(out) || least == 0;
        case Kind::Group:
            return parts[0]->First(out);
        default:
            return true;
        }
    }
    bool OnlyAtStart() const {
        switch (kind) {
        case Kind::Begin:
            return true;
        case Kind::Row:
            return !parts.empty() && parts[0]->OnlyAtStart();
        case Kind::Group:
            return parts[0]->OnlyAtStart();
        case Kind::Either:
            return std::all_of(parts.begin(), parts.end(), [](const auto& part) { return part->OnlyAtStart(); });
        default:
            return false;
        }
    }
    /// How many bytes it takes, for looking back; kEndless where that differs.
    u32 Width() const {
        switch (kind) {
        case Kind::Set:
            return 1;
        case Kind::Row: {
            u32 sum = 0;
            for (const auto& part : parts) {
                const u32 one = part->Width();
                if (one == kEndless)
                    return kEndless;
                sum += one;
            }
            return sum;
        }
        case Kind::Either: {
            const u32 one = parts[0]->Width();
            for (const auto& part : parts)
                if (part->Width() != one)
                    return kEndless;
            return one;
        }
        case Kind::Group:
            return parts[0]->Width();
        case Kind::Repeat: {
            const u32 one = parts[0]->Width();
            return least == most && one != kEndless ? one * least : kEndless;
        }
        default:
            return 0;
        }
    }
};

class NamePattern::Parser {
public:
    Parser(std::string_view text, bool anyCase) : text_(text), anyCase_(anyCase) {}

    std::unique_ptr<Node> Run() {
        if (text_.substr(0, 4) == "(?i)") {
            anyCase_ = true;
            at_ = 4;
        }
        auto node = Either();
        return good_ && at_ == text_.size() ? std::move(node) : nullptr;
    }

private:
    static std::unique_ptr<Node> Make(Node::Kind kind) {
        auto node = std::make_unique<Node>();
        node->kind = kind;
        return node;
    }
    bool More() const {
        return good_ && at_ < text_.size();
    }
    bool Take(std::string_view word) {
        if (text_.substr(at_, word.size()) != word)
            return false;
        at_ += word.size();
        return true;
    }
    std::unique_ptr<Node> Bad() {
        good_ = false;
        return Make(Node::Kind::Nothing);
    }

    std::unique_ptr<Node> Either() {
        auto first = Row();
        if (!More() || text_[at_] != '|')
            return first;
        auto node = Make(Node::Kind::Either);
        node->parts.push_back(std::move(first));
        while (Take("|"))
            node->parts.push_back(Row());
        return node;
    }

    std::unique_ptr<Node> Row() {
        auto node = Make(Node::Kind::Row);
        while (More() && text_[at_] != '|' && text_[at_] != ')')
            node->parts.push_back(Counted());
        return node;
    }

    u32 Number() {
        u32 n = 0;
        while (More() && text_[at_] >= '0' && text_[at_] <= '9')
            n = n * 10 + static_cast<u32>(text_[at_++] - '0');
        return n;
    }

    std::unique_ptr<Node> Counted() {
        auto one = Atom();
        if (!More())
            return one;
        u32 least = 0, most = kEndless;
        if (Take("*")) {
        } else if (Take("+"))
            least = 1;
        else if (Take("?"))
            most = 1;
        else if (text_[at_] == '{') {
            ++at_;
            least = most = Number();
            if (Take(","))
                most = More() && text_[at_] != '}' ? Number() : kEndless;
            if (!Take("}"))
                return Bad();
        } else
            return one;
        auto node = Make(Node::Kind::Repeat);
        node->least = least;
        node->most = most;
        node->greedy = !Take("?");
        node->parts.push_back(std::move(one));
        return node;
    }

    std::unique_ptr<Node> Atom() {
        const char c = text_[at_++];
        switch (c) {
        case '^':
            return Make(Node::Kind::Begin);
        case '$':
            return Make(Node::Kind::End);
        case '.': {
            auto node = Make(Node::Kind::Set);
            node->set.set();
            node->set.reset('\n');
            return node;
        }
        case '(':
            return Group();
        case '[':
            return Class();
        case '\\': {
            if (!More())
                return Bad();
            if (Take("b"))
                return Make(Node::Kind::Edge);
            if (Take("B"))
                return Make(Node::Kind::NoEdge);
            auto node = Make(Node::Kind::Set);
            Escape(node->set);
            return node;
        }
        case '*':
        case '+':
        case '?':
            return Bad();
        default: {
            auto node = Make(Node::Kind::Set);
            Add(node->set, static_cast<u8>(c));
            return node;
        }
        }
    }

    std::unique_ptr<Node> Group() {
        auto node = Make(Node::Kind::Group);
        const bool before = anyCase_;
        if (Take("?:")) {
        } else if (Take("?i:"))
            anyCase_ = true;
        else if (Take("?=") || Take("?!") || Take("?<=") || Take("?<!")) {
            node->kind = Node::Kind::Look;
            node->found = text_[at_ - 1] == '=';
            node->ahead = text_[at_ - 2] == '?';
        } else if (text_.substr(at_, 1) == "?")
            return Bad();
        else if (++groups_ < kGroups)
            node->group = groups_;
        node->parts.push_back(Either());
        anyCase_ = before;
        return Take(")") ? std::move(node) : Bad();
    }

    std::unique_ptr<Node> Class() {
        auto node = Make(Node::Kind::Set);
        const bool other = Take("^");
        for (bool first = true; More() && (first || text_[at_] != ']'); first = false) {
            if (Take("\\")) {
                Escape(node->set);
                continue;
            }
            const u8 from = static_cast<u8>(text_[at_++]);
            if (at_ + 1 < text_.size() && text_[at_] == '-' && text_[at_ + 1] != ']') {
                const u8 to = static_cast<u8>(text_[at_ + 1]);
                at_ += 2;
                for (u32 c = from; c <= to; ++c)
                    Add(node->set, static_cast<u8>(c));
            } else
                Add(node->set, from);
        }
        if (!Take("]"))
            return Bad();
        if (other)
            node->set.flip();
        return node;
    }

    void Escape(Bytes& out) {
        if (!More()) {
            good_ = false;
            return;
        }
        const char c = text_[at_++];
        Bytes set;
        switch (c) {
        case 'd':
        case 'D':
            for (u32 b = '0'; b <= '9'; ++b)
                set.set(b);
            break;
        case 'w':
        case 'W':
            for (u32 b = 0; b < 256; ++b)
                set[b] = IsWordByte(static_cast<u8>(b));
            break;
        case 's':
        case 'S':
            for (const char b : {' ', '\t', '\n', '\r', '\f', '\v'})
                set.set(static_cast<u8>(b));
            break;
        case 't':
            set.set('\t');
            break;
        case 'n':
            set.set('\n');
            break;
        case 'r':
            set.set('\r');
            break;
        default:
            // A letter would be an escape this does not know.
            good_ = good_ && !IsWordByte(static_cast<u8>(c));
            Add(set, static_cast<u8>(c));
        }
        if (c == 'D' || c == 'W' || c == 'S')
            set.flip();
        out |= set;
    }

    void Add(Bytes& out, u8 c) const {
        out.set(c);
        if (anyCase_ && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')))
            out.set(c ^ 0x20u);
    }

    std::string_view text_;
    usize at_ = 0;
    bool anyCase_;
    bool good_ = true;
    u32 groups_ = 0;
};

class NamePattern::Compiler {
public:
    explicit Compiler(NamePattern& out) : out_(out) {}

    bool Run(const Node& node) {
        Emit(node);
        Put({.op = Op::Done});
        return good_;
    }

private:
    u32 Put(Step step) {
        out_.steps_.push_back(step);
        return static_cast<u32>(out_.steps_.size() - 1);
    }
    u32 Next() const {
        return static_cast<u32>(out_.steps_.size());
    }
    u32 SetOf(const Bytes& set) {
        const auto it = std::find(out_.sets_.begin(), out_.sets_.end(), set);
        if (it != out_.sets_.end())
            return static_cast<u32>(it - out_.sets_.begin());
        out_.sets_.push_back(set);
        return static_cast<u32>(out_.sets_.size() - 1);
    }
    /// The set of a node that is one byte, else null.
    static const Bytes* OneByte(const Node& node) {
        if (node.kind == Node::Kind::Set)
            return &node.set;
        const bool wraps = (node.kind == Node::Kind::Group && node.group == 0) || node.kind == Node::Kind::Row;
        return wraps && node.parts.size() == 1 ? OneByte(*node.parts[0]) : nullptr;
    }

    void Emit(const Node& node) {
        switch (node.kind) {
        case Node::Kind::Nothing:
            break;
        case Node::Kind::Set:
            if (node.set.count() == 1) {
                u32 byte = 0;
                while (!node.set[byte])
                    ++byte;
                Put({.op = Op::Byte, .byte = static_cast<u8>(byte)});
            } else
                Put({.op = Op::Set, .x = SetOf(node.set)});
            break;
        case Node::Kind::Row:
            for (const auto& part : node.parts)
                Emit(*part);
            break;
        case Node::Kind::Either:
            Either(node);
            break;
        case Node::Kind::Repeat:
            Repeat(node);
            break;
        case Node::Kind::Group:
            if (node.group != 0)
                Put({.op = Op::Save, .x = 2 * node.group});
            Emit(*node.parts[0]);
            if (node.group != 0)
                Put({.op = Op::Save, .x = 2 * node.group + 1});
            break;
        case Node::Kind::Begin:
            Put({.op = Op::Begin});
            break;
        case Node::Kind::End:
            Put({.op = Op::End});
            break;
        case Node::Kind::Edge:
            Put({.op = Op::Edge});
            break;
        case Node::Kind::NoEdge:
            Put({.op = Op::NoEdge});
            break;
        case Node::Kind::Look: {
            const u32 back = node.ahead ? 0 : node.parts[0]->Width();
            if (back == kEndless) {
                good_ = false;
                return;
            }
            const u32 look = Put({.op = Op::Look, .greedy = node.found, .least = back});
            Emit(*node.parts[0]);
            Put({.op = Op::Done});
            out_.steps_[look].x = Next();
            break;
        }
        }
    }

    void Either(const Node& node) {
        std::vector<u32> starts, ends;
        const u32 at = Put({.op = Op::Switch, .x = static_cast<u32>(out_.branches_.size())});
        out_.branches_.emplace_back();
        for (const auto& part : node.parts) {
            starts.push_back(Next());
            Emit(*part);
            ends.push_back(Put({.op = Op::Jump}));
        }
        for (const u32 end : ends)
            out_.steps_[end].x = Next();
        Branches& branches = out_.branches_[out_.steps_[at].x];
        std::vector<Bytes> first(node.parts.size());
        std::vector<bool> empty(node.parts.size());
        for (usize i = 0; i < node.parts.size(); ++i)
            empty[i] = node.parts[i]->First(first[i]);
        for (usize byte = 0; byte <= 256; ++byte) {
            branches.start[byte] = static_cast<u16>(branches.order.size());
            for (usize i = 0; i < node.parts.size(); ++i)
                if (empty[i] || (byte < 256 && first[i][byte]))
                    branches.order.push_back(starts[i]);
        }
        good_ = good_ && branches.order.size() < 0xFFFF;
        branches.start[257] = static_cast<u16>(branches.order.size());
    }

    void Repeat(const Node& node) {
        const Node& body = *node.parts[0];
        if (const Bytes* set = OneByte(body)) {
            Put({.op = Op::Count, .greedy = node.greedy, .x = SetOf(*set), .least = node.least, .most = node.most});
            return;
        }
        for (u32 i = 0; i < node.least; ++i)
            Emit(body);
        const auto split = [&] { return Put({.op = Op::Split}); };
        const auto aim = [&](u32 at, u32 in, u32 past) {
            out_.steps_[at].x = node.greedy ? in : past;
            out_.steps_[at].y = node.greedy ? past : in;
        };
        if (node.most == kEndless) {
            Bytes unused;
            const bool empty = body.First(unused);
            const u32 slot = 2 * kGroups + loops_;
            const u32 at = split();
            if (empty) {
                good_ = good_ && slot < kSlots;
                ++loops_;
                Put({.op = Op::Save, .x = slot});
            }
            Emit(body);
            if (empty)
                Put({.op = Op::Moved, .x = slot});
            Put({.op = Op::Jump, .x = at});
            aim(at, at + 1, Next());
            return;
        }
        std::vector<u32> splits;
        for (u32 i = node.least; i < node.most; ++i) {
            splits.push_back(split());
            Emit(body);
        }
        for (const u32 at : splits)
            aim(at, at + 1, Next());
    }

    NamePattern& out_;
    u32 loops_ = 0;
    bool good_ = true;
};

/// One attempt after the other on one name.
class NamePattern::Run {
public:
    Run(const NamePattern& pattern, std::string_view s, bool whole) : p_(pattern), s_(s), whole_(whole) {}

    bool At(usize start) {
        slots_.fill(-1);
        slots_[0] = static_cast<i32>(start);
        return Go(0, start, true);
    }
    Match Result() const {
        Match match;
        std::copy_n(slots_.begin(), match.at.size(), match.at.begin());
        match.of = s_;
        return match;
    }

private:
    struct Back {
        u32 step;  ///< Where to go on, or kSlot + a slot to set back.
        i32 at;
        i32 least; ///< Of a count: down to here (greedy) or up to here.
        u8 kind;   ///< 0 a branch, 1 a greedy count, 2 a lazy one, 3 a slot.
    };

    bool Edge(usize at) const {
        const bool before = at > 0 && IsWordByte(static_cast<u8>(s_[at - 1]));
        const bool after = at < s_.size() && IsWordByte(static_cast<u8>(s_[at]));
        return before != after;
    }
    void Set(u32 slot, i32 value, std::vector<Back>& stack) {
        stack.push_back({slot, slots_[slot], 0, 3});
        slots_[slot] = value;
    }

    bool Go(u32 step, usize at, bool outer) {
        static thread_local std::vector<Back> stack;
        const usize floor = stack.size();
        const auto kept = slots_;
        const bool done = Walk(step, at, outer, stack, floor);
        stack.resize(floor);
        if (!outer)
            slots_ = kept; // What is only looked at keeps no groups.
        return done;
    }

    bool Walk(u32 step, usize at, bool outer, std::vector<Back>& stack, usize floor) {
        for (;;) {
            const Step& s = p_.steps_[step];
            bool good = true;
            switch (s.op) {
            case Op::Byte:
                good = at < s_.size() && static_cast<u8>(s_[at]) == s.byte;
                ++at, ++step;
                break;
            case Op::Set:
                good = at < s_.size() && p_.sets_[s.x][static_cast<u8>(s_[at])];
                ++at, ++step;
                break;
            case Op::Count: {
                const Bytes& set = p_.sets_[s.x];
                const usize most = std::min<usize>(s.most, s_.size() - at);
                const usize wanted = s.greedy ? most : std::min<usize>(s.least, most);
                usize n = 0;
                while (n < wanted && set[static_cast<u8>(s_[at + n])])
                    ++n;
                good = n >= s.least;
                if (good && s.greedy && n > s.least)
                    stack.push_back({step + 1, static_cast<i32>(at + n - 1), static_cast<i32>(at + s.least), 1});
                if (good && !s.greedy && n < most)
                    stack.push_back({step, static_cast<i32>(at + n), static_cast<i32>(at + most), 2});
                at += n, ++step;
                break;
            }
            case Op::Split:
                stack.push_back({s.y, static_cast<i32>(at), 0, 0});
                step = s.x;
                break;
            case Op::Switch: {
                const Branches& branches = p_.branches_[s.x];
                const usize byte = at < s_.size() ? static_cast<u8>(s_[at]) : 256;
                const u32 first = branches.start[byte], last = branches.start[byte + 1];
                good = first != last;
                for (u32 i = last; good && i > first + 1; --i)
                    stack.push_back({branches.order[i - 1], static_cast<i32>(at), 0, 0});
                if (good)
                    step = branches.order[first];
                break;
            }
            case Op::Jump:
                step = s.x;
                break;
            case Op::Save:
                Set(s.x, static_cast<i32>(at), stack);
                ++step;
                break;
            case Op::Moved:
                good = slots_[s.x] != static_cast<i32>(at);
                ++step;
                break;
            case Op::Begin:
                good = at == 0;
                ++step;
                break;
            case Op::End:
                good = at == s_.size();
                ++step;
                break;
            case Op::Edge:
            case Op::NoEdge:
                good = Edge(at) == (s.op == Op::Edge);
                ++step;
                break;
            case Op::Look:
                good = (at >= s.least && Go(step + 1, at - s.least, false)) == s.greedy;
                step = s.x;
                break;
            case Op::Done:
                if (!outer)
                    return true;
                good = !whole_ || at == s_.size();
                if (good) {
                    slots_[1] = static_cast<i32>(at);
                    return true;
                }
                break;
            }
            if (!good && !Resume(step, at, stack, floor))
                return false;
        }
    }

    bool Resume(u32& step, usize& at, std::vector<Back>& stack, usize floor) {
        while (stack.size() > floor) {
            Back& back = stack.back();
            if (back.kind == 3) {
                slots_[back.step] = back.at;
                stack.pop_back();
                continue;
            }
            at = static_cast<usize>(back.at);
            step = back.step;
            if (back.kind == 1) {
                if (--back.at < back.least)
                    stack.pop_back();
                return true;
            }
            if (back.kind == 2) {
                // One more than last time.
                if (!p_.sets_[p_.steps_[step].x][static_cast<u8>(s_[at])]) {
                    stack.pop_back();
                    continue;
                }
                ++step, ++at;
                if (++back.at >= back.least)
                    stack.pop_back();
                return true;
            }
            stack.pop_back();
            return true;
        }
        return false;
    }

    const NamePattern& p_;
    std::string_view s_;
    bool whole_;
    std::array<i32, kSlots> slots_{};
};

NamePattern::NamePattern(std::string_view pattern, Letters letters) {
    const auto node = Parser(pattern, letters == Letters::AnyCase).Run();
    valid_ = node && Compiler(*this).Run(*node);
    if (!valid_)
        return;
    anywhere_ = node->First(first_);
    atStart_ = node->OnlyAtStart();
}

std::optional<NamePattern::Match> NamePattern::Find(std::string_view s, usize from) const {
    if (!valid_)
        return std::nullopt;
    Run run(*this, s, false);
    const usize last = atStart_ ? 0 : s.size();
    for (usize at = from; at <= last; ++at) {
        if (!anywhere_) {
            while (at < s.size() && !first_[static_cast<u8>(s[at])] && at < last)
                ++at;
            if (at >= s.size() || !first_[static_cast<u8>(s[at])])
                return std::nullopt;
        }
        if (run.At(at))
            return run.Result();
    }
    return std::nullopt;
}

std::optional<NamePattern::Match> NamePattern::FindAtStart(std::string_view s) const {
    if (!valid_ || (!anywhere_ && (s.empty() || !first_[static_cast<u8>(s[0])])))
        return std::nullopt;
    Run run(*this, s, false);
    return run.At(0) ? std::optional(run.Result()) : std::nullopt;
}

bool NamePattern::Whole(std::string_view s) const {
    return valid_ && Run(*this, s, true).At(0);
}

std::string NamePattern::Replace(std::string_view s, std::string_view with, usize most) const {
    std::string out;
    usize from = 0, done = 0;
    for (usize at = 0; at <= s.size() && (most == 0 || done < most); ++done) {
        const auto match = Find(s, at);
        if (!match)
            break;
        out.append(s.substr(from, match->Begin() - from));
        for (usize i = 0; i < with.size(); ++i)
            if (with[i] == '\\' && i + 1 < with.size() && with[i + 1] >= '0' && with[i + 1] <= '9')
                out.append((*match)[static_cast<usize>(with[++i] - '0')]);
            else
                out += with[i];
        from = match->End();
        at = match->End() + (match->End() == match->Begin() ? 1 : 0);
    }
    out.append(s.substr(std::min(from, s.size())));
    return out;
}

std::vector<std::string_view> NamePattern::All(std::string_view s) const {
    std::vector<std::string_view> out;
    for (usize at = 0; at <= s.size();) {
        const auto match = Find(s, at);
        if (!match)
            break;
        out.push_back((*match)[0]);
        at = match->End() + (match->End() == match->Begin() ? 1 : 0);
    }
    return out;
}

std::vector<std::string_view> NamePattern::Split(std::string_view s) const {
    std::vector<std::string_view> out;
    usize from = 0;
    for (usize at = 0; at <= s.size();) {
        const auto match = Find(s, at);
        if (!match)
            break;
        if (match->End() == match->Begin()) {
            at = match->End() + 1;
            continue;
        }
        out.push_back(s.substr(from, match->Begin() - from));
        from = at = match->End();
    }
    out.push_back(s.substr(from));
    return out;
}

} // namespace whiteout::flakes::io
