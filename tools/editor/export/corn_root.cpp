#include "corn_root.h"

namespace whiteout::flakes {

namespace {

constexpr std::string_view kTold = "let w_sig_told : bool = Wc3.Attributes.Scale > 0.0;";

/// How far off, in seconds, a signal that is not due is looked for. An empty
/// span at 0 would find it.
constexpr std::string_view kAway = "1000.0";

} // namespace

std::vector<std::string> CornRootNeeds() {
    return {"\"EventStream\" : samplerEventStreamC;", "\"w_seen\" : f32;", "\"w_acc\" : i32x2;"};
}

bool CornRootLinesStart(std::string_view line) {
    return line == kTold;
}

std::vector<std::string> CornRootLines(std::span<const CornRootSignal> signals) {
    std::vector<std::string> out = {std::string(kTold), "let w_sig_a : f32 = w_seen;",
                                    "let w_sig_b : f32 = select(w_sig_told, effect.age(), 0.0);",
                                    "let w_sig_c : i32x2 = w_acc;"};
    // A `generate` a signal. Never one shared by choosing its key: the game
    // works a page of many nodes' roots at once and reads the first one's key
    // for them all (0x141D45030), so every node would start the first one's.
    for (std::size_t k = 0; k < signals.size(); ++k) {
        const CornRootSignal& s = signals[k];
        const std::string away = "w_sig_o" + s.suffix, generated = "w_sig_g" + s.suffix;
        out.push_back("let " + away + " : f32 = select(w_sig_told" + (s.when.empty() ? "" : " & " + s.when) +
                      ", 0.0, " + std::string(kAway) + ");");
        out.push_back("let " + generated + " : i32x3 = EventStream.generate(w_sig_c, w_sig_a + " + away +
                      ", w_sig_b + " + away + ", 0.0, scene.dt);");
        std::string key = "w_sig_k" + s.suffix;
        out.push_back("let " + key + " : i32 = " + s.event + ".initPayload(" + std::to_string(k) + ", " + generated +
                      ");");
        for (std::size_t f = 0; f < s.fields.size(); ++f) {
            const std::string n = s.suffix + "_" + std::to_string(f);
            out.push_back("let w_sig_e" + n + " : i32 = buildPayloadElement(" + generated + ", " + s.fields[f] + ", " +
                          s.fields[f] + ", 0);");
            out.push_back("let w_sig_p" + n + " : i32 = " + s.event + ".appendPayload(" + key + ", " +
                          std::to_string(f) + ", w_sig_e" + n + ");");
            key = "w_sig_p" + n;
        }
        out.push_back(s.event + ".kick(" + key + ");");
    }
    for (const char* line : {"w_seen = w_sig_b;", "let w_sig_lr : f32 = self.lifeRatio;",
                             "let w_sig_run : bool = effect.isRunning();",
                             "let w_sig_d : f32 = EventStream.duration();",
                             "self.lifeRatio = select(w_sig_run & w_sig_b <= w_sig_d, w_sig_lr, 1.0);"})
        out.emplace_back(line);
    return out;
}

} // namespace whiteout::flakes
