#pragma once

// A colour that reads the team's, as a factor on it (P1.2).

#include "fit_common.h"

#include <cstdlib>

namespace whiteout::flakes::corn_fit {

constexpr std::array<f32, 4> kTeamWhite{1.0f, 1.0f, 1.0f, 1.0f};

constexpr std::array<f32, 4> kPlayerTwo{0.0f, 66.0f / 255.0f, 1.0f, 1.0f};

/// The team each lane alone: a colour read with each is its colour per unit
/// of team lane by lane, where white is no player's colour (a saturation
/// pushed up reads white as red).
constexpr std::array<std::array<f32, 4>, 3> kTeamLanes{
    {{1.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f, 1.0f}}};

/// How far `c` times the team misses a colour as players one and two show it
/// (P1.2), sample by sample: within 2% of `c`'s peak it is the team's times
/// `c`; nearer each player's reading than the other player's is, the team's
/// times `c` still shows each player's colour better than one player's does.
struct TeamMiss {
    f64 peak = 1e-6, off = 0.0, apart = 0.0;
    void Add(const Lanes& c, const Lanes& one, const Lanes& two,
             const std::array<f32, 4>& oneTeam) {
        for (std::size_t k = 0; k < 4; ++k) {
            const f64 a = k < 3 ? oneTeam[k] : 1.0, b = k < 3 ? kPlayerTwo[k] : 1.0;
            peak = std::max(peak, std::abs(c[k]));
            off = std::max({off, std::abs(one[k] - c[k] * a), std::abs(two[k] - c[k] * b)});
            apart = std::max(apart, std::abs(one[k] - two[k]));
        }
    }
    bool Exact() const {
        return off <= 0.02 * peak;
    }
    bool Near() const {
        return off < apart;
    }
    /// The miss over the peak; 0 within 2% of it.
    f64 Lost() const {
        return Exact() ? 0.0 : off / peak;
    }
};

/// The team's colour (P1.2). @p played is the colour read with player one's;
/// read again with the team white and with player two's blue, it is the
/// team's times one colour of its own when each reading is that colour (the
/// white one) times its team, within 2% of the peak, alpha alike. Otherwise
/// that colour is read lane by lane (`kTeamLanes`), and whichever misses less
/// crosses when it is near (`TeamMiss`): `off` says by how much. Then the
/// material's team layer shows each player's colour. `reads` is false when
/// the team never reaches the colour.
struct TeamReading {
    bool reads = false;
    std::optional<corn_dag::StreamReading> times;
    f64 off = 0.0;
};

TeamReading TeamTimes(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                      corn_dag::ClassifyOptions options, const corn_dag::StreamReading& played,
                      const std::array<f32, 4>& playedTeam,
                      std::optional<std::pair<f64, f64>> window);

/// The ledger's line for a colour the team's layer shows, @p off its miss.
std::string TeamLine(f64 off);

} // namespace whiteout::flakes::corn_fit
