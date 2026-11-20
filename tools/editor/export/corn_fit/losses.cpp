// The PopcornFX ledger said by loss (P5).

#include "losses.h"

#include "../corn_fit.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <map>
#include <set>
#include <tuple>

namespace whiteout::flakes::corn_fit {

std::string LossOf(const std::string& what) {
    std::string head = what;
    const std::size_t first = head.find(':');
    std::size_t second = first == std::string::npos ? first : head.find(':', first + 1);
    if (second != std::string::npos && head.find("does not", first) != std::string::npos)
        second = head.find(':', second + 1);
    if (second != std::string::npos)
        head.resize(second);
    std::string out;
    for (std::size_t k = 0; k < head.size(); ++k) {
        const bool digit = std::isdigit(static_cast<unsigned char>(head[k])) != 0;
        // A decimal point inside a number is the number's.
        if (!digit && !(head[k] == '.' && !out.empty() && out.back() == '#'))
            out += head[k];
        else if (out.empty() || out.back() != '#')
            out += '#';
    }
    return out;
}

std::vector<CornLoss> GroupLosses(const std::vector<CornNodeFate>& fates) {
    std::map<std::string, CornLoss> byLoss;
    std::set<std::tuple<std::string, std::string, std::string>> said;
    const auto add = [&](const std::string& effect, const std::string& layer,
                         const std::string& what, bool stops) {
        if (!said.emplace(effect, layer, what).second)
            return;
        CornLoss& loss = byLoss[LossOf(what)];
        if (loss.loss.empty()) {
            loss.loss = LossOf(what);
            loss.topic = what.substr(0, std::min(what.find(':'), what.size()));
        }
        loss.stops = loss.stops || stops;
        const std::string name = std::filesystem::path(effect).filename().string();
        loss.layers.push_back(name + ": " + (layer.empty() ? "" : layer + ": ") + what);
    };
    for (const CornNodeFate& fate : fates) {
        for (const LedgerLine& line : fate.ledger)
            add(fate.effect, line.layer, line.what,
                line.what.find("not carried") != std::string::npos);
        // An effect that does not read, or a node stopped before its ledger.
        if (fate.ledger.empty() && !fate.stop.empty())
            add(fate.effect, {}, fate.stop, true);
    }
    std::map<std::string, std::size_t> topicLayers;
    for (const auto& [key, loss] : byLoss)
        topicLayers[loss.topic] += loss.layers.size();
    std::vector<CornLoss> out;
    for (auto& [key, loss] : byLoss)
        out.push_back(std::move(loss));
    std::stable_sort(out.begin(), out.end(), [&](const CornLoss& a, const CornLoss& b) {
        const std::size_t ta = topicLayers[a.topic], tb = topicLayers[b.topic];
        if (ta != tb)
            return ta > tb;
        if (a.topic != b.topic)
            return a.topic < b.topic;
        return a.layers.size() > b.layers.size();
    });
    return out;
}

} // namespace whiteout::flakes::corn_fit
