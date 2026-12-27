#include "cfx_tree.h"

#include <algorithm>
#include <cctype>

namespace whiteout::flakes {

namespace {

bool IdentStart(char c) {
    return std::isalpha(static_cast<unsigned char>(c)) != 0 || c == '_';
}

bool IdentPart(char c) {
    return IdentStart(c) || std::isdigit(static_cast<unsigned char>(c)) != 0;
}

/// The lines of one block, up to its `}` or the end; false when they are not
/// in the writer's form.
bool ReadKids(std::string_view text, std::size_t& at, u32 depth, CfxTree& out) {
    while (at < text.size()) {
        const std::size_t end = text.find('\n', at);
        if (end == std::string_view::npos)
            return false;
        std::string_view line = text.substr(at, end - at);
        at = end + 1;
        const std::size_t indent = std::min(line.find_first_not_of(' '), line.size());
        line.remove_prefix(indent);
        if (line == "}")
            return depth > 0 && indent == (depth - 1) * 4;
        if (!line.empty() && indent != depth * 4)
            return false;
        CfxNode& node = out.emplace_back();
        node.block = line.size() > 2 && line.ends_with(" {");
        node.text = std::string(node.block ? line.substr(0, line.size() - 2) : line);
        if (node.block && !ReadKids(text, at, depth + 1, node.kids))
            return false;
    }
    return depth == 0;
}

void WriteKids(const CfxTree& kids, u32 depth, std::string& out) {
    const std::string indent(depth * 4, ' ');
    for (const CfxNode& node : kids) {
        if (node.block) {
            out += indent + node.text + " {\n";
            WriteKids(node.kids, depth + 1, out);
            out += indent + "}\n";
        } else if (node.text.empty()) {
            out += '\n';
        } else {
            out += indent + node.text + '\n';
        }
    }
}

template <typename Tree>
auto FindBlock(Tree& kids, std::string_view head) -> decltype(kids.data()) {
    const auto found = std::find_if(kids.begin(), kids.end(),
                                    [&](const CfxNode& n) { return n.block && n.text == head; });
    return found == kids.end() ? nullptr : &*found;
}

} // namespace

CfxNode* CfxNode::Block(std::string_view head) {
    return FindBlock(kids, head);
}

const CfxNode* CfxNode::Block(std::string_view head) const {
    return FindBlock(kids, head);
}

CfxNode* CfxBlock(CfxTree& tree, std::string_view head) {
    return FindBlock(tree, head);
}

const CfxNode* CfxBlock(const CfxTree& tree, std::string_view head) {
    return FindBlock(tree, head);
}

std::optional<CfxTree> ReadCfx(std::string_view text) {
    CfxTree tree;
    std::size_t at = 0;
    if (!ReadKids(text, at, 0, tree) || WriteCfx(tree) != text)
        return std::nullopt;
    return tree;
}

std::string WriteCfx(const CfxTree& tree) {
    std::string out;
    WriteKids(tree, 0, out);
    return out;
}

void ForEachCfxStatement(CfxNode& layer, const std::function<void(CfxNode& program, CfxNode& line)>& visit) {
    const std::function<void(CfxNode&, CfxNode&)> walk = [&](CfxNode& program, CfxNode& block) {
        for (CfxNode& kid : block.kids) {
            if (!kid.block)
                visit(program, kid);
            else if (kid.text != "needs")
                walk(program, kid);
        }
    };
    for (CfxNode& kid : layer.kids)
        if (kid.block && (kid.text == "init" || kid.text == "evolve"))
            walk(kid, kid);
}

std::string RenameCfx(std::string_view text,
                      const std::function<std::optional<std::string>(std::string_view name)>& rename) {
    std::string out;
    std::size_t at = 0;
    while (at < text.size()) {
        if (!IdentPart(text[at])) {
            out += text[at++];
            continue;
        }
        std::size_t end = at;
        while (end < text.size() && IdentPart(text[end]))
            ++end;
        const std::string_view word = text.substr(at, end - at);
        const std::optional<std::string> to = IdentStart(word.front()) ? rename(word) : std::nullopt;
        out += to ? std::string_view(*to) : word;
        at = end;
    }
    return out;
}

bool CfxNames(std::string_view text, std::string_view name) {
    for (std::size_t at = text.find(name); at != std::string_view::npos; at = text.find(name, at + 1)) {
        const std::size_t end = at + name.size();
        if ((at == 0 || !IdentPart(text[at - 1])) && (end == text.size() || !IdentPart(text[end])))
            return true;
    }
    return false;
}

std::string CfxHeadName(std::string_view head, std::string_view kind) {
    if (!head.starts_with(kind) || head.size() <= kind.size() || head[kind.size()] != ' ')
        return {};
    head.remove_prefix(kind.size() + 1);
    std::size_t end = 0;
    while (end < head.size() && IdentPart(head[end]))
        ++end;
    return std::string(head.substr(0, end));
}

} // namespace whiteout::flakes
