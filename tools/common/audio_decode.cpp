#include "audio_decode.h"
#include "io/storage/storage_paths.h"
#include "string_util.h"

#include <algorithm>
#include <array>
#include <climits>
#include <cstring>

#define DR_FLAC_IMPLEMENTATION
#include "dr_flac.h"
#define DR_WAV_IMPLEMENTATION
#include "dr_wav.h"
#define DR_MP3_IMPLEMENTATION
#include "dr_mp3.h"

// Declarations only; the implementation is this file's last line. We never
// read Vorbis comments, and NO_COMMENTS drops the parser most of upstream's
// CVEs were in. NO_INTEGER_CONVERSION stays off: this fork does not compile
// with it (externals/stb_vorbis/README.md).
#define STB_VORBIS_HEADER_ONLY
#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_PUSHDATA_API
#define STB_VORBIS_NO_COMMENTS
#include "stb_vorbis.c"

namespace whiteout::flakes::tools {

namespace {

bool StartsWith(std::span<const u8> b, std::string_view sig) {
    return b.size() >= sig.size() && std::memcmp(b.data(), sig.data(), sig.size()) == 0;
}

bool LooksLikeFlac(std::span<const u8> b) {
    return StartsWith(b, "fLaC");
}
bool LooksLikeWav(std::span<const u8> b) {
    return StartsWith(b, "RIFF") && StartsWith(b.subspan(std::min<usize>(8, b.size())), "WAVE");
}
bool LooksLikeMp3(std::span<const u8> b) {
    // ID3 tag or an MPEG-audio frame sync.
    if (StartsWith(b, "ID3"))
        return true;
    return b.size() >= 2 && b[0] == 0xFF && (b[1] & 0xE0) == 0xE0;
}

// Which codec an Ogg stream carries, from the first packet of its first page.
// The page header is 27 bytes plus one lacing byte per segment, so the packet
// starts at 27 + page_segments.
enum class OggCodec { NotOgg, Vorbis, Flac, Opus, Speex, Unknown };

OggCodec SniffOgg(std::span<const u8> b) {
    if (!StartsWith(b, "OggS"))
        return OggCodec::NotOgg;
    if (b.size() < 27)
        return OggCodec::Unknown;
    const usize packetAt = 27 + usize{b[26]};
    if (b.size() < packetAt)
        return OggCodec::Unknown;
    const std::span<const u8> packet = b.subspan(packetAt);
    if (StartsWith(packet, "\x01vorbis"))
        return OggCodec::Vorbis;
    // Split, or the hex escape would swallow the "F".
    if (StartsWith(packet, "\x7F" "FLAC"))
        return OggCodec::Flac;
    if (StartsWith(packet, "OpusHead"))
        return OggCodec::Opus;
    if (StartsWith(packet, "Speex   "))
        return OggCodec::Speex;
    return OggCodec::Unknown;
}

// Does the stream run page by page to exactly its last byte? Neither decoder
// notices a cut: stb_vorbis reads past the end as zeros and flags nothing, and
// dr_flac returns the frames it got. Either way a truncated file would come back
// as a shorter sound instead of a failure.
//
// The end-of-stream flag is not required, though the Ogg spec asks for it:
// Warcraft III's own units\undead\cultassassin\cultassassin_death1.ogg never
// sets it and is otherwise whole. So a cut that lands exactly between two
// pages still plays, short.
bool IsWholeOggStream(std::span<const u8> b) {
    usize at = 0;
    while (at < b.size()) {
        const std::span<const u8> page = b.subspan(at);
        if (page.size() < 27 || !StartsWith(page, "OggS"))
            return false;
        const usize segments = page[26];
        if (page.size() < 27 + segments)
            return false;
        usize body = 0;
        for (usize i = 0; i < segments; ++i)
            body += page[27 + i];
        const usize length = 27 + segments + body;
        if (page.size() < length)
            return false;
        at += length;
    }
    return at != 0;
}

std::optional<DecodedPcm> Finish(DecodedPcm&& out) {
    if (out.channels == 0 || out.sampleRate == 0 || out.interleaved.empty())
        return std::nullopt;
    return std::move(out);
}

// Native FLAC and Ogg FLAC alike: dr_flac picks the container itself.
std::optional<DecodedPcm> DecodeFlac(std::span<const u8> bytes) {
    u32 channels = 0, sampleRate = 0;
    drflac_uint64 frames = 0;
    f32* s = drflac_open_memory_and_read_pcm_frames_f32(bytes.data(), bytes.size(), &channels,
                                                        &sampleRate, &frames, nullptr);
    if (!s)
        return std::nullopt;
    DecodedPcm out;
    out.channels = channels;
    out.sampleRate = sampleRate;
    out.interleaved.assign(s, s + frames * channels);
    drflac_free(s, nullptr);
    return Finish(std::move(out));
}

std::optional<DecodedPcm> DecodeWav(std::span<const u8> bytes) {
    u32 channels = 0, sampleRate = 0;
    drwav_uint64 frames = 0;
    f32* s = drwav_open_memory_and_read_pcm_frames_f32(bytes.data(), bytes.size(), &channels,
                                                       &sampleRate, &frames, nullptr);
    if (!s)
        return std::nullopt;
    DecodedPcm out;
    out.channels = channels;
    out.sampleRate = sampleRate;
    out.interleaved.assign(s, s + frames * channels);
    drwav_free(s, nullptr);
    return Finish(std::move(out));
}

std::optional<DecodedPcm> DecodeMp3(std::span<const u8> bytes) {
    drmp3_config cfg{};
    drmp3_uint64 frames = 0;
    f32* s = drmp3_open_memory_and_read_pcm_frames_f32(bytes.data(), bytes.size(), &cfg, &frames,
                                                       nullptr);
    if (!s)
        return std::nullopt;
    DecodedPcm out;
    out.channels = cfg.channels;
    out.sampleRate = cfg.sampleRate;
    out.interleaved.assign(s, s + frames * cfg.channels);
    drmp3_free(s, nullptr);
    return Finish(std::move(out));
}

void RemapVorbisChannels(DecodedPcm& pcm) {
    const std::span<const u8> map = VorbisToWavOrder(pcm.channels);
    if (map.empty())
        return;
    std::array<f32, 8> frame{};
    for (usize at = 0; at + pcm.channels <= pcm.interleaved.size(); at += pcm.channels) {
        std::copy_n(pcm.interleaved.begin() + at, pcm.channels, frame.begin());
        for (u32 c = 0; c < pcm.channels; ++c)
            pcm.interleaved[at + c] = frame[map[c]];
    }
}

std::optional<DecodedPcm> DecodeVorbis(std::span<const u8> bytes) {
    if (bytes.size() > static_cast<usize>(INT_MAX))
        return std::nullopt;
    int err = 0;
    stb_vorbis* v =
        stb_vorbis_open_memory(bytes.data(), static_cast<int>(bytes.size()), &err, nullptr);
    if (!v)
        return std::nullopt;

    const stb_vorbis_info info = stb_vorbis_get_info(v);
    DecodedPcm out;
    out.channels = static_cast<u32>(info.channels);
    out.sampleRate = info.sample_rate;
    if (info.channels <= 0 || info.sample_rate == 0) {
        stb_vorbis_close(v);
        return std::nullopt;
    }

    // The length comes from the last page's granule position, which a damaged
    // or hostile file can set to anything, so it only sizes the reservation
    // and never past what the input could plausibly expand to.
    const usize declared = stb_vorbis_stream_length_in_samples(v);
    const usize plausible = bytes.size() * 64;
    out.interleaved.reserve(std::min(declared, plausible) * out.channels);
    // Whatever finding that length flagged is not a decode error.
    (void)stb_vorbis_get_error(v);

    constexpr usize kChunkFrames = 4096;
    for (;;) {
        const usize at = out.interleaved.size();
        out.interleaved.resize(at + kChunkFrames * out.channels);
        const int n = stb_vorbis_get_samples_float_interleaved(
            v, info.channels, out.interleaved.data() + at,
            static_cast<int>(kChunkFrames * out.channels));
        out.interleaved.resize(at + static_cast<usize>(std::max(n, 0)) * out.channels);
        if (n <= 0)
            break;
    }
    // The end of the stream flags nothing; a packet the decoder gave up on
    // does, and that is a failure, not a shorter sound.
    const int decodeError = stb_vorbis_get_error(v);
    stb_vorbis_close(v);
    if (decodeError != VORBIS__no_error)
        return std::nullopt;

    RemapVorbisChannels(out);
    return Finish(std::move(out));
}

} // namespace

std::span<const u8> VorbisToWavOrder(u32 channels) {
    // Vorbis I §4.3.9 on one side; WAVE_FORMAT_EXTENSIBLE's default masks (which
    // FLAC's order is) on the other.
    static constexpr u8 k3[] = {0, 2, 1};                   // L C R → L R C
    static constexpr u8 k5[] = {0, 2, 1, 3, 4};             // FL C FR RL RR
    static constexpr u8 k6[] = {0, 2, 1, 5, 3, 4};          // … LFE last → 4th
    static constexpr u8 k7[] = {0, 2, 1, 6, 5, 3, 4};       // FL C FR SL SR RC LFE
    static constexpr u8 k8[] = {0, 2, 1, 7, 5, 6, 3, 4};    // FL C FR SL SR RL RR LFE
    switch (channels) {
    case 3:
        return k3;
    case 5:
        return k5;
    case 6:
        return k6;
    case 7:
        return k7;
    case 8:
        return k8;
    default:
        return {};
    }
}

std::optional<DecodedPcm> DecodeAudio(std::span<const u8> bytes) {
    if (bytes.empty())
        return std::nullopt;

    // An Ogg page says outright what it carries, so an Ogg stream never falls
    // through to guessing: dr_mp3 finds "frame syncs" in anything.
    switch (SniffOgg(bytes)) {
    case OggCodec::NotOgg:
        break;
    case OggCodec::Vorbis:
        return IsWholeOggStream(bytes) ? DecodeVorbis(bytes) : std::nullopt;
    case OggCodec::Flac:
        return IsWholeOggStream(bytes) ? DecodeFlac(bytes) : std::nullopt;
    case OggCodec::Opus: // Neither the game's FMOD Ex nor this reads Opus or Speex.
    case OggCodec::Speex:
    case OggCodec::Unknown:
        return std::nullopt;
    }

    // Prefer the magic-number match; fall back to trying each decoder so a
    // mislabelled file still plays.
    if (LooksLikeFlac(bytes)) {
        if (auto d = DecodeFlac(bytes))
            return d;
    } else if (LooksLikeWav(bytes)) {
        if (auto d = DecodeWav(bytes))
            return d;
    } else if (LooksLikeMp3(bytes)) {
        if (auto d = DecodeMp3(bytes))
            return d;
    }
    if (auto d = DecodeWav(bytes))
        return d;
    if (auto d = DecodeFlac(bytes))
        return d;
    if (auto d = DecodeMp3(bytes))
        return d;
    return std::nullopt;
}

const char* DescribeAudio(std::span<const u8> bytes) {
    switch (SniffOgg(bytes)) {
    case OggCodec::NotOgg:
        break;
    case OggCodec::Vorbis:
        return "Ogg Vorbis";
    case OggCodec::Flac:
        return "Ogg FLAC";
    case OggCodec::Opus:
        return "Ogg Opus";
    case OggCodec::Speex:
        return "Ogg Speex";
    case OggCodec::Unknown:
        return "Ogg";
    }
    if (LooksLikeFlac(bytes))
        return "FLAC";
    if (LooksLikeWav(bytes))
        return "WAV";
    if (LooksLikeMp3(bytes))
        return "MP3";
    return "unknown";
}

std::vector<std::string> SoundPathCandidates(std::string_view name) {
    if (name.empty())
        return {};

    // Only a sound extension counts as one. Anything else stays part of the
    // name: a dotted folder or file name, or the one AnimSounds row that names
    // a model (`WarCryCaster.mdl`), which would otherwise reach a model
    // through the provider's model alternatives and be handed to a decoder.
    const auto sep = name.find_last_of("/\\");
    const usize baseStart = (sep == std::string_view::npos) ? 0 : sep + 1;
    const auto dot = name.rfind('.');
    const bool hasExt =
        dot != std::string_view::npos && dot >= baseStart &&
        io::ClassifyByExtension(ToLowerAscii(name.substr(dot))) == io::AssetKind::Sound;
    const std::string_view dir = name.substr(0, baseStart);
    const std::string_view stem =
        hasExt ? name.substr(baseStart, dot - baseStart) : name.substr(baseStart);
    const std::string_view ext = hasExt ? name.substr(dot) : std::string_view(".flac");

    std::vector<std::string_view> stems{stem};
    usize end = stem.size();
    while (end > 0 && stem[end - 1] >= '0' && stem[end - 1] <= '9')
        --end;
    if (end > 0 && end < stem.size())
        stems.push_back(stem.substr(0, end));

    // The unit tables name files relative to `Sound\`; asset-map hits
    // sometimes already carry it.
    auto hasSoundPrefix = [](std::string_view s) {
        return s.size() >= 7 && (s[5] == '/' || s[5] == '\\') &&
               EqualsIgnoreCase(s.substr(0, 5), "sound");
    };

    std::vector<std::string> out;
    auto push = [&](std::string cand) {
        if (std::find(out.begin(), out.end(), cand) == out.end())
            out.push_back(std::move(cand));
    };
    for (const std::string_view s : stems) {
        std::string base;
        base.append(dir).append(s).append(ext);
        const bool prefixed = hasSoundPrefix(base);
        push(base);
        if (!prefixed)
            push("Sound/" + base);
    }
    return out;
}

} // namespace whiteout::flakes::tools

// The implementation, and it must stay the last thing in this file: it leaves
// behind macros named L, C, R, CHECK, TRUE and FALSE, and global typedefs named
// uint8, int32 and the like, which nothing after it may see.
#undef STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"
