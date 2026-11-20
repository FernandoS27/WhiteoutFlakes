// What each drawn stream of a layer is: the first form, of a list, that its
// table reads as.

#include "classifier.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::corn_dag {

bool Close(const Lanes& a, const Lanes& b, u8 width, f64 tolerance) {
    for (std::size_t k = 0; k < width && k < 4; ++k) {
        const f64 scale = std::max({1.0, std::abs(a[k]), std::abs(b[k])});
        if (!(std::abs(a[k] - b[k]) <= tolerance * scale))
            return false;
    }
    return true;
}

/// Is every sample one point of lo + (hi − lo)·u for a single scalar u? Fits
/// the line through the extremes of the lane with the widest range and checks
/// every other lane against it.
bool AffineInOne(const std::vector<Lanes>& samples, u8 width, f64 tolerance, Lanes& lo, Lanes& hi) {
    if (samples.empty())
        return false;
    std::size_t lead = 0;
    f64 widest = -1.0;
    for (std::size_t k = 0; k < width && k < 4; ++k) {
        f64 least = samples[0][k], most = samples[0][k];
        for (const Lanes& sample : samples) {
            least = std::min(least, sample[k]);
            most = std::max(most, sample[k]);
        }
        if (most - least > widest) {
            widest = most - least;
            lead = k;
        }
    }
    std::size_t lowest = 0, highest = 0;
    for (std::size_t i = 0; i < samples.size(); ++i) {
        if (samples[i][lead] < samples[lowest][lead])
            lowest = i;
        if (samples[i][lead] > samples[highest][lead])
            highest = i;
    }
    lo = samples[lowest];
    hi = samples[highest];
    const f64 span = hi[lead] - lo[lead];
    if (span <= 0.0)
        return true;
    for (const Lanes& sample : samples) {
        const f64 u = (sample[lead] - lo[lead]) / span;
        Lanes predicted{};
        for (std::size_t k = 0; k < 4; ++k)
            predicted[k] = lo[k] + (hi[k] - lo[k]) * u;
        if (!Close(sample, predicted, width, tolerance))
            return false;
    }
    return true;
}

namespace {

/// The least a table's peak is read as, where two are compared.
constexpr f64 kLeastPeak = 1e-12;
/// Two tables agree where no value is farther apart than this of the first's
/// peak.
constexpr f64 kSameTolerance = 1e-4;
/// A clock-alone stream is read off births this late in the effect, where
/// births at `kLateChecks` draw it alike; it settles from the first of
/// `kSettleTimes` whose births do too.
constexpr f64 kLate = 4.0;
constexpr std::array<f64, 2> kLateChecks{2.0, 3.1};
constexpr std::array<f64, 6> kSettleTimes{0.0, 0.1, 0.25, 0.5, 1.0, 2.0};
/// How many times a grid is read between its rows, and how far off the line
/// through its neighbours, of the table's peak, a row between must stand to
/// be kept.
constexpr u32 kRefinements = 6;
constexpr f64 kStrayTolerance = 0.01;
/// A value this small is no value to read a row's scale off.
constexpr f64 kLeastScaled = 1e-9;

/// Whether two tables agree, row for row.
bool Same(const std::vector<std::vector<Lanes>>& x, const std::vector<std::vector<Lanes>>& y,
          u8 width) {
    f64 peak = kLeastPeak;
    for (const auto& row : x)
        for (const Lanes& v : row)
            for (std::size_t lane = 0; lane < width; ++lane)
                peak = std::max(peak, std::abs(v[lane]));
    for (std::size_t i = 0; i < x.size() && i < y.size(); ++i)
        for (std::size_t k = 0; k < x[i].size() && k < y[i].size(); ++k)
            for (std::size_t lane = 0; lane < width; ++lane)
                if (std::abs(x[i][k][lane] - y[i][k][lane]) > kSameTolerance * peak)
                    return false;
    return true;
}

} // namespace

void LayerClassifier::ReadStreams() {
    BuildLifeGrid();
    // Every field on the common grid from one run: evolve leaves a field it
    // does not store as it was born, and runs only when it stores one.
    bool anyEvolves = false;
    for (const std::string& field : fields_)
        anyEvolves = anyEvolves || (evolve_ && evolve_->program().StoreOf(field) >= 0);
    commonTables_ = TabulateFields(fields_, lifeGrid_, anyEvolves);
    for (std::size_t index = 0; index < fields_.size(); ++index)
        ReadStream(index);
    clockFrom_ = 0.0;
}

// A stream is the first of these it reads as: each says so, or passes.
const LayerClassifier::FormRule LayerClassifier::kFormRules[] = {
    &LayerClassifier::ReadAsItsMean,    &LayerClassifier::ReadsOutside,
    &LayerClassifier::ReadsUnsupported, &LayerClassifier::IsConstant,
    &LayerClassifier::IsFixedForLife,   &LayerClassifier::LivesUntilKilled,
    &LayerClassifier::RefineGrid,       &LayerClassifier::IsLifeCurve,
    &LayerClassifier::IsLifeTimesDraw,  &LayerClassifier::IsLinePerParticle,
    &LayerClassifier::IsPerParticle,
};

void LayerClassifier::ReadStream(std::size_t index) {
    clockFrom_ = 0.0;
    StreamDraft d;
    d.stream.field = fields_[index];
    d.index = index;
    d.evolves = evolve_ && evolve_->program().StoreOf(d.stream.field) >= 0;
    for (const FormRule rule : kFormRules)
        if ((this->*rule)(d))
            break;
    reading_.streams.push_back(std::move(d.stream));
}

/// The stream at the life fractions of @p grid, a row a birth.
std::vector<std::vector<Lanes>> LayerClassifier::Tabulate(StreamDraft& d,
                                                          const std::vector<f64>& grid) {
    StreamReading& stream = d.stream;
    const std::string& field = d.stream.field;
    const bool evolves = d.evolves;
    std::vector<std::string>& missing = d.missing;
    Tables tables = TabulateFields({field}, grid, evolves);
    stream.width = std::max(stream.width, tables.width[0]);
    for (const std::string& name : tables.missing)
        if (std::find(missing.begin(), missing.end(), name) == missing.end())
            missing.push_back(name);
    return std::move(tables.values[0]);
}

// An immortal particle's stream that repeats on another period than the
// window's.
bool LayerClassifier::ReadAsItsMean(StreamDraft& d) {
    StreamReading& stream = d.stream;
    const std::string& field = d.stream.field;
    if (const auto mean = persistMeans_.find(field); mean != persistMeans_.end()) {
        stream.depends = DeepDepends(field);
        stream.form = Form::Constant;
        stream.lo = stream.hi = mean->second.mean;
        stream.loss = mean->second.note;
        stream.width = mean->second.width;
        return true;
    }
    return false;
}

// On the common grid; refused for what it reads but itself and the draws.
bool LayerClassifier::ReadsOutside(StreamDraft& d) {
    StreamReading& stream = d.stream;
    const std::string& field = d.stream.field;
    const std::size_t fieldIndex = d.index;
    const bool evolves = d.evolves;
    std::vector<std::string>& missing = d.missing;
    std::vector<f64>& grid = d.grid;
    std::vector<std::vector<Lanes>>& table = d.table;
    grid = lifeGrid_;
    table = commonTables_.values[fieldIndex];
    stream.width = std::max(stream.width, commonTables_.width[fieldIndex]);
    if (evolves)
        missing = commonTables_.missing;
    stream.depends = DeepDepends(field);
    // What it depends on first: a turbulence or spatial sample the
    // evaluator does not run reads the world either way.
    // A spatial query is dropped for the motion's fit (D§9.7) and nowhere
    // else: a stream that reads one reads the world. A windowed immortal
    // particle's clock is its age; with `emitterAtRest` the emitter's
    // frame is read at rest.
    u32 refused = kClock | kCamera | kEmitter | kWorld | kPayload | kSpatial;
    if (lifetime_.windowed)
        refused &= ~kClock;
    // A rider is handed its parent's elements as their means (`payload`),
    // any other layer the means of what its spawners hand.
    if ((options_.riding && !options_.payload.empty()) ||
        (!options_.riding && !handed_.means.empty())) {
        refused &= ~kPayload;
        // Births take their own spawn's elements where the lifetime reads
        // them; a step still reads the means.
        if ((stream.depends & kPayload) != 0 && !options_.riding &&
            (handed_.spawns.empty() ||
             (evolve_ && (evolve_->StoreDepends(field) & kPayload) != 0))) {
            reading_.handedMeans = true;
            reading_.handedFlying = handed_.flying;
        }
    }
    if (options_.emitterAtRest && (stream.depends & refused) == kEmitter) {
        refused &= ~kEmitter;
        stream.atRest = true;
    }
    // The clock alone, where births late in the effect all draw it
    // alike (a ramp as the effect starts): read off those, and how soon
    // they settle.
    if ((stream.depends & refused) == kClock && (stream.depends & kUnsupported) == 0 &&
        !lifetime_.windowed) {
        std::vector<std::vector<Lanes>> late = TabulateFrom(field, evolves, grid, kLate);
        bool settled = true;
        for (const f64 seconds : kLateChecks)
            settled = settled && Same(TabulateFrom(field, evolves, grid, seconds), late, 4);
        if (settled) {
            for (const f64 seconds : kSettleTimes)
                if (seconds == 0.0 ? Same(table, late, 4)
                                   : Same(TabulateFrom(field, evolves, grid, seconds), late, 4)) {
                    stream.settles = seconds;
                    break;
                }
            TabulateFrom(field, evolves, grid, kLate);
            table = std::move(late);
            refused &= ~kClock;
        }
    }
    if ((stream.depends & refused) != 0) {
        stream.why = "depends on the clock, the camera, the emitter, the world or the payload";
        if ((stream.depends & kUnsupported) == 0)
            stream.held = HeldMean(field, evolves);
        return true;
    }
    return false;
}

bool LayerClassifier::ReadsUnsupported(StreamDraft& d) {
    StreamReading& stream = d.stream;
    std::vector<std::string>& missing = d.missing;
    if ((stream.depends & kUnsupported) != 0) {
        stream.why = "an operation this evaluator does not run";
        for (const std::string& name : missing)
            stream.why += ": " + name;
        return true;
    }
    return false;
}

bool LayerClassifier::IsConstant(StreamDraft& d) {
    StreamReading& stream = d.stream;
    std::vector<std::vector<Lanes>>& table = d.table;
    // Constant?
    bool constant = true;
    for (const auto& row : table)
        for (const Lanes& v : row)
            constant = constant && Close(v, table[0][0], stream.width, options_.tolerance);
    if (constant) {
        stream.form = Form::Constant;
        stream.lo = stream.hi = table[0][0];
        return true;
    }
    return false;
}

bool LayerClassifier::IsFixedForLife(StreamDraft& d) {
    StreamReading& stream = d.stream;
    std::vector<f64>& grid = d.grid;
    std::vector<std::vector<Lanes>>& table = d.table;
    // Fixed for life, affine in one draw?
    bool fixedForLife = true;
    for (const auto& row : table)
        for (const Lanes& v : row)
            fixedForLife = fixedForLife && Close(v, row[0], stream.width, options_.tolerance);
    if (fixedForLife) {
        std::vector<Lanes> births;
        for (const auto& row : table)
            births.push_back(row[0]);
        if (AffineInOne(births, stream.width, kFitTolerance, stream.lo, stream.hi)) {
            stream.form = Form::AffineRandom;
            for (std::size_t k = stream.width; k < 4; ++k)
                stream.lo[k] = stream.hi[k] = 0.0;
            std::size_t lead = 0;
            for (std::size_t k = 1; k < stream.width; ++k)
                if (std::abs(stream.hi[k] - stream.lo[k]) >
                    std::abs(stream.hi[lead] - stream.lo[lead]))
                    lead = k;
            const f64 span = stream.hi[lead] - stream.lo[lead];
            for (std::size_t i = 0; i < options_.seeds && span != 0.0; ++i)
                stream.draws.push_back((births[i][lead] - stream.lo[lead]) / span);
            std::sort(stream.draws.begin(), stream.draws.end());
        } else {
            // Several draws (an HSV variation): each particle its own
            // value, kept as the sampled births' rows.
            stream.form = Form::PerParticle;
            stream.at = grid;
            for (std::size_t i = 0; i < options_.seeds && i < table.size(); ++i)
                stream.rows.push_back(table[i]);
        }
        return true;
    }
    return false;
}

bool LayerClassifier::LivesUntilKilled(StreamDraft& d) {
    StreamReading& stream = d.stream;
    // A particle that lives until it is killed has no life ratio to be a
    // curve of: what changes, changes with its age.
    if (!lifetime_.windowed && std::any_of(born_.begin(), born_.end(), [](const Particle& p) {
            return !std::isfinite(p.life);
        })) {
        stream.why = "changes with age, and the particle lives until it is killed";
        return true;
    }
    return false;
}

// No form of its own: the rows the rules below read.
bool LayerClassifier::RefineGrid(StreamDraft& d) {
    StreamReading& stream = d.stream;
    std::vector<f64>& grid = d.grid;
    std::vector<std::vector<Lanes>>& table = d.table;
    // Read between rows wherever the stream strays from the line through
    // them by more than 1% of its peak: a clamp's corner, or a hue coming
    // out of grey, falls between the even rows.
    for (u32 level = 0; level < kRefinements; ++level) {
        std::vector<f64> fine;
        for (std::size_t k = 0; k + 1 < grid.size(); ++k) {
            fine.push_back(grid[k]);
            fine.push_back(0.5 * (grid[k] + grid[k + 1]));
        }
        fine.push_back(grid.back());
        const std::vector<std::vector<Lanes>> between = Tabulate(d, fine);
        f64 peak = kPeakFloor;
        for (const auto& row : between)
            for (const Lanes& v : row)
                for (std::size_t lane = 0; lane < stream.width; ++lane)
                    peak = std::max(peak, std::abs(v[lane]));
        const std::size_t before = grid.size();
        for (std::size_t j = 1; j < fine.size(); j += 2) {
            bool strays = false;
            for (std::size_t i = 0; i < between.size() && !strays; ++i)
                for (std::size_t lane = 0; lane < stream.width && !strays; ++lane)
                    strays = std::abs(between[i][j][lane] -
                                      0.5 * (between[i][j - 1][lane] + between[i][j + 1][lane])) >
                             kStrayTolerance * peak;
            if (strays)
                grid.push_back(fine[j]);
        }
        if (grid.size() == before)
            break;
        std::sort(grid.begin(), grid.end());
        table = Tabulate(d, grid);
    }
    return false;
}

bool LayerClassifier::IsLifeCurve(StreamDraft& d) {
    StreamReading& stream = d.stream;
    std::vector<f64>& grid = d.grid;
    std::vector<std::vector<Lanes>>& table = d.table;
    const std::size_t rows = d.grid.size();
    // A function of life alone?
    bool lifeOnly = true;
    for (const auto& row : table)
        for (std::size_t k = 0; k < rows; ++k)
            lifeOnly = lifeOnly && Close(row[k], table[0][k], stream.width, options_.tolerance);
    if (lifeOnly) {
        stream.form = Form::LifeCurve;
        stream.at = grid;
        stream.table = table[0];
        return true;
    }
    return false;
}

bool LayerClassifier::IsLifeTimesDraw(StreamDraft& d) {
    StreamReading& stream = d.stream;
    std::vector<f64>& grid = d.grid;
    std::vector<std::vector<Lanes>>& table = d.table;
    const std::size_t rows = d.grid.size();
    // A life curve times one draw: every row is the first row scaled.
    bool scaled = true;
    std::vector<f64> factors;
    for (const auto& row : table) {
        f64 factor = 0.0;
        bool found = false;
        for (std::size_t k = 0; k < rows && !found; ++k)
            for (std::size_t lane = 0; lane < stream.width && !found; ++lane)
                if (std::abs(table[0][k][lane]) > kLeastScaled) {
                    factor = row[k][lane] / table[0][k][lane];
                    found = true;
                }
        for (std::size_t k = 0; k < rows && scaled; ++k) {
            Lanes scaledFirst{};
            for (std::size_t lane = 0; lane < 4; ++lane)
                scaledFirst[lane] = table[0][k][lane] * factor;
            scaled = Close(row[k], scaledFirst, stream.width, kFitTolerance);
        }
        factors.push_back(factor);
    }
    if (scaled && !factors.empty()) {
        const auto [least, most] = std::minmax_element(factors.begin(), factors.end());
        // Normalise the table to the middle factor.
        const f64 mid = 0.5 * (*least + *most);
        stream.form = Form::LifeTimesRandom;
        stream.lo = {*least / mid, *least / mid, *least / mid, *least / mid};
        stream.hi = {*most / mid, *most / mid, *most / mid, *most / mid};
        for (std::size_t i = 0; i < options_.seeds && *most > *least; ++i)
            stream.draws.push_back((factors[i] - *least) / (*most - *least));
        std::sort(stream.draws.begin(), stream.draws.end());
        stream.at = grid;
        stream.table = table[0];
        for (Lanes& v : stream.table)
            for (f64& x : v)
                x *= mid / (factors[0] != 0.0 ? factors[0] : 1.0);
        return true;
    }
    return false;
}

bool LayerClassifier::IsLinePerParticle(StreamDraft& d) {
    StreamReading& stream = d.stream;
    std::vector<f64>& grid = d.grid;
    std::vector<std::vector<Lanes>>& table = d.table;
    const std::size_t rows = d.grid.size();
    // A line over life per particle, its start and its change drawn: a
    // spin at a rate of its own (D§9.3).
    const f64 span = grid.back() - grid.front();
    bool lines = span > 0.0;
    stream.lineRange = {kHuge, -kHuge, kHuge, -kHuge};
    for (std::size_t i = 0; i < table.size() && lines; ++i) {
        const auto& row = table[i];
        for (std::size_t lane = 0; lane < stream.width && lines; ++lane) {
            const f64 a = row.front()[lane];
            const f64 b = (row.back()[lane] - a) / span;
            for (std::size_t k = 0; k < rows && lines; ++k) {
                const f64 want = a + b * (grid[k] - grid.front());
                lines = std::abs(row[k][lane] - want) <=
                        kFitTolerance * std::max({1.0, std::abs(want), std::abs(b)});
            }
        }
        const f64 start = row.front()[0] - grid.front() * (row.back()[0] - row.front()[0]) / span;
        const f64 change = (row.back()[0] - row.front()[0]) / span;
        if (i < options_.seeds)
            stream.lines.push_back({start, change});
        stream.lineRange = {
            std::min(stream.lineRange[0], start), std::max(stream.lineRange[1], start),
            std::min(stream.lineRange[2], change), std::max(stream.lineRange[3], change)};
    }
    if (lines) {
        stream.form = Form::LinePerParticle;
        // `lines` holds lane 0 alone: a wider stream (a colour) keeps its
        // sampled births' rows too, as `PerParticle` does.
        if (stream.width > 1) {
            stream.at = grid;
            for (std::size_t i = 0; i < options_.seeds && i < table.size(); ++i)
                stream.rows.push_back(table[i]);
        }
        return true;
    }
    stream.lines.clear();
    stream.lineRange = {};
    return false;
}

bool LayerClassifier::IsPerParticle(StreamDraft& d) {
    StreamReading& stream = d.stream;
    std::vector<f64>& grid = d.grid;
    std::vector<std::vector<Lanes>>& table = d.table;
    // Each particle its own curve over life (an HSV variation, draws
    // times a curve): the sampled births' rows, for a fit of their own.
    stream.form = Form::PerParticle;
    stream.at = grid;
    for (std::size_t i = 0; i < options_.seeds && i < table.size(); ++i)
        stream.rows.push_back(table[i]);
    return true;
}

} // namespace whiteout::flakes::corn_dag
