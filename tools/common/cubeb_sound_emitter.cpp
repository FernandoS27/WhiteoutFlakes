#include "cubeb_sound_emitter.h"
#include "audio_decode.h"

#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/event_data.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <numbers>
#include <optional>
#include <random>
#include <string>

#include <cubeb/cubeb.h>

namespace whiteout::flakes {

using namespace whiteout::flakes::io;
using namespace whiteout::flakes::renderer;

namespace {

// ---- Sound file resolution -------------------------------------------------
// Asks the content provider for each path shape one of the SndEntry's names can
// take (tools::SoundPathCandidates). Which extension answers is the provider's
// call, made inside each art tier. Returns the raw bytes of the first hit;
// decoding is separate so every format goes through one path.
std::optional<std::vector<u8>> ResolveSoundBytes(IContentProvider& cp, const io::SndEntry& entry,
                                                 std::string* attemptedOut) {
    if (entry.filePaths.empty())
        return std::nullopt;

    static thread_local std::mt19937 rng{std::random_device{}()};
    const usize n = entry.filePaths.size();
    const usize start = (n == 1) ? 0 : (rng() % n);
    for (usize i = 0; i < n; ++i) {
        for (const auto& path : tools::SoundPathCandidates(entry.filePaths[(start + i) % n])) {
            if (auto bytes = cp.ReadFile(path, nullptr))
                return bytes;
            if (attemptedOut) {
                if (!attemptedOut->empty())
                    attemptedOut->append(", ");
                attemptedOut->append(path);
            }
        }
    }
    return std::nullopt;
}

// ---- Channel fold + resample ----------------------------------------------
// Folds an N-channel interleaved buffer down to interleaved stereo: mono is
// duplicated to both sides, stereo passes through, >2 channels keep the first
// two (front L/R) — good enough for WC3 SFX preview.
std::vector<f32> FoldToStereo(const tools::DecodedPcm& src) {
    const usize frames = src.interleaved.size() / src.channels;
    std::vector<f32> out(frames * 2);
    if (src.channels == 1) {
        for (usize i = 0; i < frames; ++i) {
            const f32 m = src.interleaved[i];
            out[i * 2 + 0] = m;
            out[i * 2 + 1] = m;
        }
    } else {
        for (usize i = 0; i < frames; ++i) {
            out[i * 2 + 0] = src.interleaved[i * src.channels + 0];
            out[i * 2 + 1] = src.interleaved[i * src.channels + 1];
        }
    }
    return out;
}

// Linear-interpolation resampler, interleaved stereo in → interleaved stereo
// out. Linear is plenty for preview-quality SFX and keeps the emitter free of
// any resampler dependency.
std::vector<f32> ResampleStereo(const std::vector<f32>& src, u32 srcRate, u32 dstRate) {
    if (srcRate == dstRate || src.size() < 4)
        return src;
    const usize srcFrames = src.size() / 2;
    const f64 step = static_cast<f64>(srcRate) / static_cast<f64>(dstRate);
    const usize dstFrames = static_cast<usize>(static_cast<f64>(srcFrames) / step);
    std::vector<f32> dst(dstFrames * 2);
    for (usize i = 0; i < dstFrames; ++i) {
        const f64 pos = static_cast<f64>(i) * step;
        const usize i0 = static_cast<usize>(pos);
        const usize i1 = std::min(i0 + 1, srcFrames - 1);
        const f32 frac = static_cast<f32>(pos - static_cast<f64>(i0));
        for (i32 c = 0; c < 2; ++c) {
            const f32 a = src[i0 * 2 + c];
            const f32 b = src[i1 * 2 + c];
            dst[i * 2 + c] = a + (b - a) * frac;
        }
    }
    return dst;
}

// ---- 3D spatialisation -----------------------------------------------------
// Computes a voice's target per-channel gains from the live listener pose:
// clamped inverse-distance attenuation, then a constant-power stereo pan from
// the emitter's projection onto the listener's right axis.
//
// kRefDist is the full-volume radius in *previewer* units (MDX model space).
// The SndEntry's SLK MinDistance / MaxDistance live in WC3 game-map units —
// a completely different scale — so feeding them into the curve produced a
// "full, then abruptly silent" band. A fixed reference plus a pure 1/r tail
// (no hard far-cutoff) gives a falloff that actually reads as fading: the
// sound just keeps getting quieter the further the camera pulls away.
constexpr f32 kRefDist = 300.0f;

// Per-voice base-level headroom. SLK Volume values cluster near 1.0, and at
// close range (within kRefDist) attenuation is already 1.0 — so without this
// a nearby unit's SFX hit the mix at near-unity and felt overbearing once 3D
// panning was added. ~-9 dB pulls every voice down to a comfortable preview
// level; the Settings sound-volume slider still scales on top.
constexpr f32 kBaseGain = 0.35f;

// A spoken line plays at the level it was recorded: one at a time and not
// placed in the scene, it needs none of that headroom.
constexpr f32 kLineGain = 1.0f;

// The Settings sound-volume slider stores a raw 0..1 value (persisted to the
// INI, shown on the slider), but the master gain applied in the mix is
// slider^kVolumeCurveExp. The exponent is tuned so the comfortable level
// sits at mid-travel: solving 0.5^k = 0.04 (the effective gain that felt
// right when the slider sat near 0.25 under the previous, gentler curve)
// gives k = ln(0.04)/ln(0.5) ≈ 4.6438. 1.0 still maps to full volume.
constexpr f32 kVolumeCurveExp = 4.6438f;

void ComputeVoiceGains(const CubebSoundEmitter::Voice& v, const Vector3f& lpos,
                       const Vector3f& lright, bool haveListener, f32& outL, f32& outR) {
    if (!haveListener) {
        outL = v.entryVolume * kBaseGain;
        outR = v.entryVolume * kBaseGain;
        return;
    }

    const f32 dx = v.worldPos.x - lpos.x;
    const f32 dy = v.worldPos.y - lpos.y;
    const f32 dz = v.worldPos.z - lpos.z;
    const f32 dist = std::sqrt(dx * dx + dy * dy + dz * dz);

    // Clamped inverse-distance: 1.0 within kRefDist, ~1/r beyond, asymptotic
    // to zero but never a hard cliff.
    const f32 atten = kRefDist / std::max(dist, kRefDist);

    // Constant-power pan: -1 (full left) .. +1 (full right) mapped onto a
    // [0, pi/2] quarter-circle so L^2 + R^2 stays constant across the pan.
    f32 panNorm = 0.0f;
    if (dist > 1e-4f) {
        const f32 inv = 1.0f / dist;
        panNorm = std::clamp((dx * lright.x + dy * lright.y + dz * lright.z) * inv, -1.0f, 1.0f);
    }
    const f32 angle = (panNorm * 0.5f + 0.5f) * (std::numbers::pi_v<f32> * 0.5f);
    const f32 g = atten * v.entryVolume * kBaseGain;
    outL = g * std::cos(angle);
    outR = g * std::sin(angle);
}

} // namespace

// ---- Voice lines -----------------------------------------------------------
// A line is decoded whole and mixed while started. Its position is what the
// device has played of it: the frames mixed, less those still queued in the
// device (frames the stream has written - cubeb_stream_get_position).

struct VoiceLine {
    std::vector<f32> samples; // interleaved stereo at the stream's rate
    std::atomic<u64> cursor{0};
    std::atomic<bool> paused{false};
    std::atomic<bool> muted{false};
    std::atomic<bool> stopped{false};
};

struct CubebSoundEmitter::Lines {
    std::mutex mu; // guards live; taken by the audio callback
    std::vector<std::shared_ptr<VoiceLine>> live;
    std::atomic<u64> written{0};
    u32 rate = 48000;
    // Its own lock, never taken by the callback: cubeb may hold its own lock
    // around the callback while get_position takes it.
    std::mutex streamMu;
    cubeb_stream* stream = nullptr;
};

namespace {

class CubebVoice final : public IVoice {
public:
    CubebVoice(std::shared_ptr<CubebSoundEmitter::Lines> lines, std::shared_ptr<VoiceLine> line)
        : lines_(std::move(lines)), line_(std::move(line)) {}
    ~CubebVoice() override {
        Stop();
    }

    void Start() override {
        std::lock_guard<std::mutex> lk(lines_->mu);
        line_->cursor.store(0, std::memory_order_relaxed);
        line_->paused.store(false, std::memory_order_relaxed);
        line_->stopped.store(false, std::memory_order_relaxed);
        heard_ = 0.0;
        started_ = true;
        if (std::find(lines_->live.begin(), lines_->live.end(), line_) == lines_->live.end())
            lines_->live.push_back(line_);
    }
    void Pause() override {
        line_->paused.store(true, std::memory_order_relaxed);
    }
    void Resume() override {
        line_->paused.store(false, std::memory_order_relaxed);
    }
    void Stop() override {
        line_->stopped.store(true, std::memory_order_relaxed);
        std::lock_guard<std::mutex> lk(lines_->mu);
        std::erase(lines_->live, line_);
    }
    f64 Position() const override {
        if (!started_)
            return 0.0;
        const i64 cursor = static_cast<i64>(line_->cursor.load(std::memory_order_relaxed));
        i64 queued = 0;
        {
            std::lock_guard<std::mutex> lk(lines_->streamMu);
            u64 played = 0;
            if (lines_->stream && cubeb_stream_get_position(lines_->stream, &played) == CUBEB_OK)
                queued = (std::max)(static_cast<i64>(lines_->written.load(std::memory_order_relaxed)) -
                                        static_cast<i64>(played),
                                    i64{0});
        }
        const f64 heard = static_cast<f64>((std::max)(cursor - queued, i64{0})) / lines_->rate;
        heard_ = (std::max)(heard_, (std::min)(heard, Length()));
        return heard_;
    }
    f64 Length() const override {
        return static_cast<f64>(line_->samples.size() / 2) / lines_->rate;
    }
    bool Ended() const override {
        if (line_->stopped.load(std::memory_order_relaxed))
            return true;
        {
            // The emitter is gone: nothing will play the rest.
            std::lock_guard<std::mutex> lk(lines_->streamMu);
            if (!lines_->stream)
                return true;
        }
        return started_ && Position() >= Length();
    }
    void SetMuted(bool muted) override {
        line_->muted.store(muted, std::memory_order_relaxed);
    }

private:
    std::shared_ptr<CubebSoundEmitter::Lines> lines_;
    std::shared_ptr<VoiceLine> line_;
    bool started_ = false;
    mutable f64 heard_ = 0.0;
};

// ---- cubeb callbacks -------------------------------------------------------
long DataCb(cubeb_stream* /*stream*/, void* user, const void* /*input*/, void* output,
            long nframes) {
    auto* self = static_cast<CubebSoundEmitter*>(user);
    self->MixVoices(static_cast<f32*>(output), nframes);
    return nframes; // always-on stream — never drains
}

void StateCb(cubeb_stream* /*stream*/, void* /*user*/, cubeb_state /*state*/) {
    // Persistent stream: nothing to do on started/stopped/drained/error.
    // An error here just means the device went away; voices keep queueing
    // harmlessly and the next stream re-init (none today) would recover.
}

} // namespace

CubebSoundEmitter::CubebSoundEmitter(IContentProvider* content) : content_(content) {
    // Before the stream: its callback mixes the lines from the first buffer.
    lines_ = std::make_shared<Lines>();
    if (cubeb_init(&ctx_, "WhiteoutFlakes", nullptr) != CUBEB_OK || !ctx_) {
        std::fprintf(stderr, "[cubeb] cubeb_init failed — audio disabled\n");
        ctx_ = nullptr;
        return;
    }

    u32 preferred = 0;
    if (cubeb_get_preferred_sample_rate(ctx_, &preferred) == CUBEB_OK && preferred != 0)
        streamRate_ = preferred;

    cubeb_stream_params params{};
    params.format = CUBEB_SAMPLE_FLOAT32NE;
    params.rate = streamRate_;
    params.channels = 2;
    params.layout = CUBEB_LAYOUT_STEREO;
    params.prefs = CUBEB_STREAM_PREF_NONE;

    u32 latencyFrames = 0;
    if (cubeb_get_min_latency(ctx_, &params, &latencyFrames) != CUBEB_OK || latencyFrames == 0)
        latencyFrames = streamRate_ / 50; // ~20 ms fallback

    if (cubeb_stream_init(ctx_, &stream_, "WhiteoutFlakes SFX", nullptr, nullptr, nullptr, &params,
                          latencyFrames, &DataCb, &StateCb, this) != CUBEB_OK ||
        !stream_) {
        std::fprintf(stderr, "[cubeb] cubeb_stream_init failed — audio disabled\n");
        stream_ = nullptr;
        cubeb_destroy(ctx_);
        ctx_ = nullptr;
        return;
    }

    if (cubeb_stream_start(stream_) != CUBEB_OK)
        std::fprintf(stderr, "[cubeb] cubeb_stream_start failed\n");

    lines_->rate = streamRate_;
    std::lock_guard<std::mutex> lk(lines_->streamMu);
    lines_->stream = stream_;
}

CubebSoundEmitter::~CubebSoundEmitter() {
    if (lines_) {
        // Before the stream goes: a handle that outlives the emitter asks it
        // nothing more.
        std::lock_guard<std::mutex> lk(lines_->streamMu);
        lines_->stream = nullptr;
    }
    if (stream_) {
        cubeb_stream_stop(stream_);
        cubeb_stream_destroy(stream_);
        stream_ = nullptr;
    }
    if (ctx_) {
        cubeb_destroy(ctx_);
        ctx_ = nullptr;
    }
}

void CubebSoundEmitter::SetVolume(f32 v) {
    volume_.store(std::clamp(v, 0.0f, 1.0f), std::memory_order_relaxed);
}

f32 CubebSoundEmitter::GetVolume() const {
    return volume_.load(std::memory_order_relaxed);
}

void CubebSoundEmitter::SetListener(const Vector3f& pos, const Vector3f& forward,
                                    const Vector3f& up) {
    // right = forward x up, normalised. A degenerate basis (forward ∥ up, or
    // either zero) just leaves the previous right axis in place.
    const f32 rx = forward.y * up.z - forward.z * up.y;
    const f32 ry = forward.z * up.x - forward.x * up.z;
    const f32 rz = forward.x * up.y - forward.y * up.x;
    const f32 len = std::sqrt(rx * rx + ry * ry + rz * rz);

    std::lock_guard<std::mutex> lk(mu_);
    listenerPos_ = pos;
    if (len > 1e-6f)
        listenerRight_ = {rx / len, ry / len, rz / len};
    haveListener_ = true;
}

void CubebSoundEmitter::MixVoices(f32* out, i64 frames) {
    std::memset(out, 0, static_cast<usize>(frames) * 2 * sizeof(f32));

    {
        std::lock_guard<std::mutex> lk(mu_);
        const Vector3f lpos = listenerPos_;
        const Vector3f lright = listenerRight_;
        const bool haveListener = haveListener_;

        for (auto& v : voices_) {
            const usize total = v.samples.size() / 2;
            const usize avail = total - v.cursor;
            const usize n = std::min<usize>(avail, static_cast<usize>(frames));
            if (n == 0)
                continue;

            f32 tgtL = 0.0f, tgtR = 0.0f;
            ComputeVoiceGains(v, lpos, lright, haveListener, tgtL, tgtR);
            if (!v.gainPrimed) {
                v.curGainL = tgtL;
                v.curGainR = tgtR;
                v.gainPrimed = true;
            }
            // Ramp the per-channel gain across the buffer so a moving camera
            // pans the voice smoothly instead of stepping once per buffer.
            const f32 startL = v.curGainL;
            const f32 startR = v.curGainR;
            const f32 stepL = (tgtL - startL) / static_cast<f32>(n);
            const f32 stepR = (tgtR - startR) / static_cast<f32>(n);
            const f32* src = v.samples.data() + v.cursor * 2;
            for (usize i = 0; i < n; ++i) {
                const f32 gl = startL + stepL * static_cast<f32>(i);
                const f32 gr = startR + stepR * static_cast<f32>(i);
                out[i * 2 + 0] += src[i * 2 + 0] * gl;
                out[i * 2 + 1] += src[i * 2 + 1] * gr;
            }
            v.curGainL = tgtL;
            v.curGainR = tgtR;
            v.cursor += n;
        }
        voices_.erase(
            std::remove_if(voices_.begin(), voices_.end(),
                           [](const Voice& v) { return v.cursor * 2 >= v.samples.size(); }),
            voices_.end());
    }

    if (lines_) {
        std::lock_guard<std::mutex> lk(lines_->mu);
        for (const auto& line : lines_->live) {
            if (line->paused.load(std::memory_order_relaxed))
                continue;
            const u64 total = line->samples.size() / 2;
            const u64 cursor = line->cursor.load(std::memory_order_relaxed);
            const u64 n = std::min<u64>(total - (std::min)(cursor, total), static_cast<u64>(frames));
            if (!line->muted.load(std::memory_order_relaxed)) {
                const f32* src = line->samples.data() + cursor * 2;
                for (u64 i = 0; i < n * 2; ++i)
                    out[i] += src[i] * kLineGain;
            }
            line->cursor.store(cursor + n, std::memory_order_relaxed);
        }
        lines_->written.fetch_add(static_cast<u64>(frames), std::memory_order_relaxed);
    }

    // Master gain: the stored slider value run through the perceptual curve
    // (see kVolumeCurveExp) so the slider's sweet spot sits mid-travel.
    const f32 sliderVol = volume_.load(std::memory_order_relaxed);
    const f32 gain = std::pow(sliderVol, kVolumeCurveExp);
    if (gain != 1.0f) {
        for (i64 i = 0; i < frames * 2; ++i)
            out[i] *= gain;
    }
    // Hard-clip — overlapping voices can sum past [-1, 1].
    for (i64 i = 0; i < frames * 2; ++i)
        out[i] = std::clamp(out[i], -1.0f, 1.0f);
}

void CubebSoundEmitter::Play(const io::SndEntry& entry, const Vector3f& worldPos) {
    if (!content_ || !stream_)
        return;

    std::string attempted;
    auto bytes = ResolveSoundBytes(*content_, entry, &attempted);
    if (!bytes) {
        std::fprintf(stderr, "[cubeb] missing -- %zu source path(s); probed: %s\n",
                     entry.filePaths.size(), attempted.empty() ? "<none>" : attempted.c_str());
        return;
    }

    auto decoded = tools::DecodeAudio(*bytes);
    if (!decoded) {
        std::fprintf(stderr, "[cubeb] decode failed for SND entry (%s, %zu bytes)\n",
                     tools::DescribeAudio(*bytes), bytes->size());
        return;
    }

    // Decode + fold + resample on the caller's thread so the audio callback
    // only ever does a gain-ramped mix.
    std::vector<f32> stereo = FoldToStereo(*decoded);
    stereo = ResampleStereo(stereo, decoded->sampleRate, streamRate_);
    if (stereo.empty())
        return;

    Voice voice;
    voice.samples = std::move(stereo);
    voice.cursor = 0;
    voice.worldPos = worldPos;
    voice.entryVolume = entry.volume;

    std::lock_guard<std::mutex> lk(mu_);
    if (voices_.size() >= kMaxVoices)
        voices_.erase(voices_.begin()); // drop the oldest
    voices_.push_back(std::move(voice));
}

std::unique_ptr<IVoice> CubebSoundEmitter::OpenVoice(std::span<const u8> bytes) {
    if (!stream_ || !lines_ || bytes.empty())
        return nullptr;
    auto decoded = tools::DecodeAudio(bytes);
    if (!decoded) {
        std::fprintf(stderr, "[cubeb] voice line does not decode (%zu bytes)\n", bytes.size());
        return nullptr;
    }
    auto line = std::make_shared<VoiceLine>();
    line->samples = ResampleStereo(FoldToStereo(*decoded), decoded->sampleRate, streamRate_);
    if (line->samples.empty())
        return nullptr;
    return std::make_unique<CubebVoice>(lines_, std::move(line));
}

} // namespace whiteout::flakes
