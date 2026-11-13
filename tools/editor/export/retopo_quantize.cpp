#include "retopo_quantize.h"

#if WDX_HAVE_SATSUMA
#include <libsatsuma/Extra/Highlevel.hh>
#include <libsatsuma/Problems/BiMDF.hh>
#endif

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace retopo = ::whiteout::models::wem::geom::retopo;

#if WDX_HAVE_SATSUMA

/// An arc's cost as libSatsuma takes it: the quadratic pull toward its target
/// plus the price of every unit under one. Convex, with its least value inside
/// the bounds, which is all the solver asks of a cost.
struct ArcCost final : Satsuma::CostFunction::BaseObjective {
    double target = 0.0;
    double weight = 1.0;
    double penalty = 0.0;
    double operator()(double x) const override {
        const double off = x - target;
        return weight * off * off + penalty * std::max(0.0, 1.0 - x);
    }
    double get_guess() const override {
        return std::max(target, penalty > 0.0 ? 1.0 : 0.0);
    }
};

retopo::QuantizeSolution SolveWithSatsuma(const retopo::QuantizeProblem& problem) {
    retopo::QuantizeSolution solution;
    // Every bound the library hands over is zero, so the problem always has an
    // answer: libSatsuma throws on one that has none, and nothing here may
    // catch. An arc with a nonzero lower bound is refused rather than risked.
    for (const retopo::QuantizeArc& arc : problem.arcs) {
        if (arc.lower > 0 || arc.nodeA >= problem.nodeCount || arc.nodeB >= problem.nodeCount) {
            return retopo::SolveQuantizeDoubleCover(problem);
        }
    }
    // An arc no node constrains -- both ends at the free node, or a loop whose
    // head and tail cancel -- takes its own best length here: the solver's
    // simplification does not take such loops.
    std::vector<i32> lengths(problem.arcs.size(), 0);
    std::vector<u8> settled(problem.arcs.size(), 0);
    for (std::size_t e = 0; e < problem.arcs.size(); ++e) {
        const retopo::QuantizeArc& arc = problem.arcs[e];
        const bool loose = (arc.nodeA == problem.freeNode && arc.nodeB == problem.freeNode) ||
                           (arc.nodeA == arc.nodeB && arc.headA != arc.headB);
        if (!loose) {
            continue;
        }
        auto cost = [&](i32 x) {
            const double off = x - arc.target;
            return arc.weight * off * off + arc.zeroPenalty * std::max(0.0, 1.0 - x);
        };
        i32 best = std::max(0, static_cast<i32>(std::lround(arc.target)));
        while (best > 0 && cost(best - 1) < cost(best)) {
            --best;
        }
        while (cost(best + 1) < cost(best)) {
            ++best;
        }
        lengths[e] = std::min(best, arc.upper);
        settled[e] = 1;
    }
    // Only nodes an arc reaches: each node alone is a component the solver
    // splits off, and LEMON's network simplex calls an empty one infeasible.
    Satsuma::BiMDF bimdf;
    std::vector<Satsuma::BiMDF::Node> nodes(problem.nodeCount);
    std::vector<u8> used(problem.nodeCount, 0);
    bool any = false;
    for (std::size_t e = 0; e < problem.arcs.size(); ++e) {
        if (!settled[e]) {
            used[problem.arcs[e].nodeA] = used[problem.arcs[e].nodeB] = 1;
            any = true;
        }
    }
    if (!any) {
        solution.solved = retopo::QuantizeFeasible(problem, lengths);
        solution.cost = retopo::QuantizeCost(problem, lengths);
        solution.lengths = std::move(lengths);
        return solution;
    }
    for (u32 n = 0; n < problem.nodeCount; ++n) {
        if (used[n]) {
            nodes[n] = bimdf.add_node();
        }
    }
    if (problem.freeNode < problem.nodeCount && used[problem.freeNode]) {
        // Every edge ends at the free node with a head; a free double-tail
        // loop lets it give back any even amount.
        const Satsuma::BiMDF::Node free = nodes[problem.freeNode];
        bimdf.add_edge({.u = free, .v = free, .u_head = false, .v_head = false,
                        .cost_function = Satsuma::CostFunction::Zero{}});
    }
    std::vector<Satsuma::BiMDF::Edge> edges(problem.arcs.size());
    for (std::size_t e = 0; e < problem.arcs.size(); ++e) {
        const retopo::QuantizeArc& arc = problem.arcs[e];
        if (settled[e]) {
            continue;
        }
        auto cost = std::make_shared<ArcCost>();
        cost->target = arc.target;
        cost->weight = arc.weight;
        cost->penalty = arc.zeroPenalty;
        Satsuma::BiMDF::EdgeInfo info{.u = nodes[arc.nodeA],
                                      .v = nodes[arc.nodeB],
                                      .u_head = arc.headA,
                                      .v_head = arc.headB,
                                      .cost_function = Satsuma::CostFunction::VirtualObjective{cost},
                                      .lower = 0,
                                      .upper = arc.upper == retopo::kUnbounded ? Satsuma::BiMDF::inf() : arc.upper};
        edges[e] = bimdf.add_edge(info);
    }
    // The double cover moves an arc in steps of two from its rounded guess.
    // The default T-join rounding can leave odd guesses on arcs a one-sided
    // node forces to zero, and then no flow exists; even guesses keep zero,
    // and so the all-zero flow, always reachable. The refinement fixes parity.
    Satsuma::BiMDFSolverConfig config;
    config.verbosity = 0;
    config.double_cover.verbosity = 0;
    config.double_cover.evening_mode = Satsuma::EveningMode::RoundToEven;
    const Satsuma::BiMDFFullResult result = Satsuma::solve_bimdf(bimdf, config);
    if (!result.solution) {
        return solution;
    }
    for (std::size_t e = 0; e < edges.size(); ++e) {
        if (!settled[e]) {
            lengths[e] = (*result.solution)[edges[e]];
        }
    }
    solution.lengths = std::move(lengths);
    solution.solved = retopo::QuantizeFeasible(problem, solution.lengths);
    solution.cost = retopo::QuantizeCost(problem, solution.lengths);
    return solution;
}

#endif

} // namespace

retopo::QuantizeSolver MakeRetopoQuantizer() {
#if WDX_HAVE_SATSUMA
    return SolveWithSatsuma;
#else
    return {};
#endif
}

bool RetopoQuantizerAvailable() {
#if WDX_HAVE_SATSUMA
    return true;
#else
    return false;
#endif
}

} // namespace whiteout::flakes
