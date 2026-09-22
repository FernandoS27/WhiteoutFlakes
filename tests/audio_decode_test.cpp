// ============================================================================
// tools/common/audio_decode: sound bytes in, PCM out.
//
// The synthetic half needs no install and no device: every stream is built
// here, byte by byte, so what it should decode to is known exactly. Native FLAC
// and Ogg FLAC carry the same frames, which is how the Ogg path is proven
// rather than assumed. Vorbis cannot be synthesised without an encoder, so its
// positive cases are the `[corpus]` ones against a Warcraft III install, which
// skip without one.
//
// See AUDIO_OGG_PLAN.md, gates G-A1, G-A2 and G-A4.
// ============================================================================

#include <catch2/catch_test_macros.hpp>

#include "audio_decode.h"

#include "io/file_content_provider.h"
#include "io/slk.h"
#include "io/storage/casc_registry.h"
#include "string_util.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <future>
#include <map>
#include <set>
#include <span>
#include <string>
#include <thread>
#include <vector>

using whiteout::flakes::f32;
using whiteout::flakes::i16;
using whiteout::flakes::ProductId;
using whiteout::flakes::u16;
using whiteout::flakes::u32;
using whiteout::flakes::u64;
using whiteout::flakes::u8;
using whiteout::flakes::usize;
using whiteout::flakes::Wc3ArtTier;
using whiteout::flakes::io::FileContentProvider;
namespace tools = whiteout::flakes::tools;

namespace {

using Bytes = std::vector<u8>;

void PutLe16(Bytes& b, u32 v) {
    b.push_back(static_cast<u8>(v));
    b.push_back(static_cast<u8>(v >> 8));
}
void PutLe32(Bytes& b, u32 v) {
    for (int i = 0; i < 4; ++i)
        b.push_back(static_cast<u8>(v >> (8 * i)));
}
void PutLe64(Bytes& b, u64 v) {
    for (int i = 0; i < 8; ++i)
        b.push_back(static_cast<u8>(v >> (8 * i)));
}
void PutBe(Bytes& b, u64 v, int bytes) {
    for (int i = bytes - 1; i >= 0; --i)
        b.push_back(static_cast<u8>(v >> (8 * i)));
}
void PutStr(Bytes& b, std::string_view s) {
    b.insert(b.end(), s.begin(), s.end());
}

// ---- WAV --------------------------------------------------------------------

Bytes Riff(const Bytes& fmt, const Bytes& data, const Bytes* fact = nullptr) {
    Bytes b;
    PutStr(b, "RIFF");
    PutLe32(b, 0); // patched below
    PutStr(b, "WAVE");
    PutStr(b, "fmt ");
    PutLe32(b, static_cast<u32>(fmt.size()));
    b.insert(b.end(), fmt.begin(), fmt.end());
    if (fact) {
        PutStr(b, "fact");
        PutLe32(b, static_cast<u32>(fact->size()));
        b.insert(b.end(), fact->begin(), fact->end());
    }
    PutStr(b, "data");
    PutLe32(b, static_cast<u32>(data.size()));
    b.insert(b.end(), data.begin(), data.end());
    if (data.size() & 1)
        b.push_back(0);
    const u32 riffSize = static_cast<u32>(b.size() - 8);
    std::memcpy(b.data() + 4, &riffSize, 4);
    return b;
}

// ---- FLAC -------------------------------------------------------------------
//
// Two frames of 256 stereo 16-bit samples, each channel a VERBATIM subframe, so
// the decoder's output has to equal the input sample for sample.

constexpr u32 kFlacBlock = 256;
constexpr u32 kFlacFrames = 2;
constexpr u32 kFlacRate = 44100;

i16 RampSample(u32 frame, u32 channel) {
    // A ramp over most of the range, the right channel mirrored so a swapped
    // or duplicated channel cannot pass.
    const int v = static_cast<int>(frame) * 97 - 24000;
    return static_cast<i16>(channel == 0 ? v : -v);
}

u8 Crc8(const u8* p, usize n) {
    u8 crc = 0; // x^8 + x^2 + x + 1
    for (usize i = 0; i < n; ++i) {
        crc ^= p[i];
        for (int k = 0; k < 8; ++k)
            crc = static_cast<u8>((crc & 0x80) ? (crc << 1) ^ 0x07 : crc << 1);
    }
    return crc;
}

u16 Crc16(const u8* p, usize n) {
    u16 crc = 0; // x^16 + x^15 + x^2 + 1
    for (usize i = 0; i < n; ++i) {
        crc ^= static_cast<u16>(p[i] << 8);
        for (int k = 0; k < 8; ++k)
            crc = static_cast<u16>((crc & 0x8000) ? (crc << 1) ^ 0x8005 : crc << 1);
    }
    return crc;
}

Bytes FlacStreamInfo(bool isLast) {
    Bytes b;
    b.push_back(static_cast<u8>((isLast ? 0x80 : 0x00) | 0)); // STREAMINFO
    PutBe(b, 34, 3);
    PutBe(b, kFlacBlock, 2); // min block
    PutBe(b, kFlacBlock, 2); // max block
    PutBe(b, 0, 3);          // min frame size: unknown
    PutBe(b, 0, 3);          // max frame size: unknown
    const u64 packed = (u64{kFlacRate} << 44) | (u64{2 - 1} << 41) | (u64{16 - 1} << 36) |
                       u64{kFlacBlock * kFlacFrames};
    PutBe(b, packed, 8);
    b.insert(b.end(), 16, 0); // MD5: unknown
    return b;
}

Bytes FlacFrame(u32 index) {
    Bytes f = {0xFF, 0xF8,  // sync, fixed block size
               0x89,        // 256 samples (0b1000), 44.1 kHz (0b1001)
               0x18,        // left/right independent, 16 bits
               static_cast<u8>(index)}; // frame number, one UTF-8 byte
    f.push_back(Crc8(f.data(), f.size()));
    for (u32 ch = 0; ch < 2; ++ch) {
        f.push_back(0x02); // VERBATIM, no wasted bits
        for (u32 i = 0; i < kFlacBlock; ++i)
            PutBe(f, static_cast<u16>(RampSample(index * kFlacBlock + i, ch)), 2);
    }
    PutBe(f, Crc16(f.data(), f.size()), 2);
    return f;
}

Bytes NativeFlac() {
    Bytes b;
    PutStr(b, "fLaC");
    const Bytes si = FlacStreamInfo(true);
    b.insert(b.end(), si.begin(), si.end());
    for (u32 i = 0; i < kFlacFrames; ++i) {
        const Bytes f = FlacFrame(i);
        b.insert(b.end(), f.begin(), f.end());
    }
    return b;
}

// ---- Ogg --------------------------------------------------------------------

u32 OggCrc(const u8* p, usize n) {
    u32 crc = 0; // 0x04C11DB7, MSB first, no reflection, no final xor
    for (usize i = 0; i < n; ++i) {
        crc ^= u32{p[i]} << 24;
        for (int k = 0; k < 8; ++k)
            crc = (crc & 0x80000000u) ? (crc << 1) ^ 0x04C11DB7u : crc << 1;
    }
    return crc;
}

// One page holding exactly one whole packet.
void AppendOggPage(Bytes& out, const Bytes& packet, u8 flags, u64 granule, u32 sequence) {
    Bytes lacing;
    usize left = packet.size();
    while (left >= 255) {
        lacing.push_back(255);
        left -= 255;
    }
    lacing.push_back(static_cast<u8>(left)); // a 0 here closes a multiple of 255
    REQUIRE(lacing.size() <= 255);

    Bytes page;
    PutStr(page, "OggS");
    page.push_back(0); // version
    page.push_back(flags);
    PutLe64(page, granule);
    PutLe32(page, 0x5741'4B45); // serial
    PutLe32(page, sequence);
    PutLe32(page, 0); // CRC, patched below
    page.push_back(static_cast<u8>(lacing.size()));
    page.insert(page.end(), lacing.begin(), lacing.end());
    page.insert(page.end(), packet.begin(), packet.end());
    const u32 crc = OggCrc(page.data(), page.size());
    std::memcpy(page.data() + 22, &crc, 4); // little-endian host
    out.insert(out.end(), page.begin(), page.end());
}

// The same frames as NativeFlac, under the Ogg FLAC mapping: a 51-byte first
// packet (0x7F "FLAC" 1.0, header-packet count, "fLaC", STREAMINFO) alone on the
// BOS page, then the VORBIS_COMMENT block the mapping requires, then one frame
// per packet.
Bytes OggFlac() {
    Bytes out;
    Bytes first = {0x7F};
    PutStr(first, "FLAC");
    first.push_back(1); // mapping 1.0
    first.push_back(0);
    PutBe(first, 1, 2); // one header packet follows
    PutStr(first, "fLaC");
    const Bytes si = FlacStreamInfo(false);
    first.insert(first.end(), si.begin(), si.end());
    REQUIRE(first.size() == 51);
    AppendOggPage(out, first, 0x02, 0, 0);

    Bytes comment = {0x80 | 4}; // last metadata block, VORBIS_COMMENT
    PutBe(comment, 8, 3);
    PutLe32(comment, 0); // vendor length
    PutLe32(comment, 0); // comment count
    AppendOggPage(out, comment, 0x00, 0, 1);

    for (u32 i = 0; i < kFlacFrames; ++i) {
        const bool last = i + 1 == kFlacFrames;
        AppendOggPage(out, FlacFrame(i), last ? 0x04 : 0x00, u64{(i + 1) * kFlacBlock}, 2 + i);
    }
    return out;
}

// A Vorbis identification header alone, on a page flagged both first and last:
// whole as an Ogg stream, so it reaches stb_vorbis, but missing the comment and
// setup headers any decoder needs before it can produce a sample.
Bytes VorbisIdentificationOnly() {
    Bytes id = {0x01};
    PutStr(id, "vorbis");
    PutLe32(id, 0);     // version
    id.push_back(2);    // channels
    PutLe32(id, 44100); // rate
    PutLe32(id, 0);     // bitrate max
    PutLe32(id, 128000);
    PutLe32(id, 0);  // bitrate min
    id.push_back(0xB8); // blocksizes 256 / 2048
    id.push_back(1);    // framing
    Bytes out;
    AppendOggPage(out, id, 0x02 | 0x04, 0, 0);
    return out;
}

void CheckRamp(const tools::DecodedPcm& pcm) {
    REQUIRE(pcm.channels == 2);
    CHECK(pcm.sampleRate == kFlacRate);
    REQUIRE(pcm.interleaved.size() == usize{kFlacBlock} * kFlacFrames * 2);
    usize wrong = 0;
    for (u32 frame = 0; frame < kFlacBlock * kFlacFrames; ++frame)
        for (u32 ch = 0; ch < 2; ++ch)
            if (pcm.interleaved[frame * 2 + ch] != RampSample(frame, ch) / 32768.0f)
                ++wrong;
    CHECK(wrong == 0);
}

} // namespace

TEST_CASE("A 16-bit PCM WAV decodes", "[audio]") {
    Bytes fmt;
    PutLe16(fmt, 1); // PCM
    PutLe16(fmt, 2);
    PutLe32(fmt, 22050);
    PutLe32(fmt, 22050 * 4);
    PutLe16(fmt, 4);
    PutLe16(fmt, 16);
    const i16 samples[] = {0, 0, 16384, -16384, -32768, 32767, 1, -1};
    Bytes data;
    for (i16 s : samples)
        PutLe16(data, static_cast<u16>(s));

    const Bytes wav = Riff(fmt, data);
    CHECK(std::string(tools::DescribeAudio(wav)) == "WAV");
    const auto pcm = tools::DecodeAudio(wav);
    REQUIRE(pcm);
    CHECK(pcm->channels == 2);
    CHECK(pcm->sampleRate == 22050);
    REQUIRE(pcm->interleaved.size() == std::size(samples));
    for (usize i = 0; i < std::size(samples); ++i)
        CHECK(pcm->interleaved[i] == samples[i] / 32768.0f);
}

TEST_CASE("An MS-ADPCM WAV decodes", "[audio]") {
    // The format of the thirteen Polish .wav files (V1). One mono block of
    // 7 header bytes and 4 data bytes: 2 + 8 samples. Predictor 0 and all-zero
    // nibbles predict the previous sample every time, so after the two header
    // samples (older first) the block holds sample1 flat.
    constexpr u32 kBlockAlign = 11;
    constexpr u32 kSamplesPerBlock = 10;
    Bytes fmt;
    PutLe16(fmt, 2); // WAVE_FORMAT_ADPCM
    PutLe16(fmt, 1);
    PutLe32(fmt, 22050);
    PutLe32(fmt, 22050 * kBlockAlign / kSamplesPerBlock);
    PutLe16(fmt, kBlockAlign);
    PutLe16(fmt, 4);
    PutLe16(fmt, 32); // cbSize
    PutLe16(fmt, kSamplesPerBlock);
    PutLe16(fmt, 7);
    const int coefs[7][2] = {{256, 0}, {512, -256}, {0, 0}, {192, 64},
                             {240, 0}, {460, -208}, {392, -232}};
    for (const auto& c : coefs) {
        PutLe16(fmt, static_cast<u16>(c[0]));
        PutLe16(fmt, static_cast<u16>(c[1]));
    }
    REQUIRE(fmt.size() == 50);

    Bytes block = {0}; // predictor
    PutLe16(block, 16);   // delta
    PutLe16(block, 2000); // sample1, the newer
    PutLe16(block, 1000); // sample2, the older
    block.insert(block.end(), 4, 0);
    REQUIRE(block.size() == kBlockAlign);
    Bytes fact;
    PutLe32(fact, kSamplesPerBlock);

    const auto pcm = tools::DecodeAudio(Riff(fmt, block, &fact));
    REQUIRE(pcm);
    CHECK(pcm->channels == 1);
    CHECK(pcm->sampleRate == 22050);
    REQUIRE(pcm->interleaved.size() == kSamplesPerBlock);
    CHECK(pcm->interleaved[0] == 1000 / 32768.0f);
    for (usize i = 1; i < kSamplesPerBlock; ++i)
        CHECK(pcm->interleaved[i] == 2000 / 32768.0f);
}

TEST_CASE("A native FLAC decodes to its samples exactly", "[audio]") {
    const Bytes flac = NativeFlac();
    CHECK(std::string(tools::DescribeAudio(flac)) == "FLAC");
    const auto pcm = tools::DecodeAudio(flac);
    REQUIRE(pcm);
    CheckRamp(*pcm);
}

TEST_CASE("The same FLAC frames in Ogg pages decode identically", "[audio]") {
    const Bytes ogg = OggFlac();
    CHECK(std::string(tools::DescribeAudio(ogg)) == "Ogg FLAC");
    const auto fromOgg = tools::DecodeAudio(ogg);
    REQUIRE(fromOgg);
    CheckRamp(*fromOgg);
    const auto native = tools::DecodeAudio(NativeFlac());
    REQUIRE(native);
    CHECK(fromOgg->interleaved == native->interleaved);

    // A page whose CRC no longer matches is dropped, not trusted: the proof that
    // the pages above were checked at all. The damage is to the last page's
    // granule position, which FLAC's own frame CRCs do not cover, so only the
    // Ogg CRC can catch it.
    Bytes damaged = ogg;
    usize lastPage = damaged.size() - 4;
    while (std::memcmp(damaged.data() + lastPage, "OggS", 4) != 0)
        --lastPage;
    damaged[lastPage + 6] ^= 0x55;
    const auto partial = tools::DecodeAudio(damaged);
    CHECK((!partial || partial->interleaved.size() < fromOgg->interleaved.size()));

    // Cut through a page, it is refused rather than played short: dr_flac
    // alone would return the frames before the cut.
    for (usize n : {ogg.size() - 1, ogg.size() - 300, ogg.size() / 2})
        CHECK_FALSE(tools::DecodeAudio(std::span<const u8>(ogg.data(), n)));
    // Cut exactly between pages, it cannot be told from a stream whose encoder
    // never flagged its last page, and Warcraft III ships one of those. So it
    // plays, one frame short. This pins the limit rather than hiding it.
    const auto betweenPages = tools::DecodeAudio(std::span<const u8>(ogg.data(), lastPage));
    REQUIRE(betweenPages);
    CHECK(betweenPages->interleaved.size() == usize{kFlacBlock} * 2);
}

TEST_CASE("Ogg Opus is named and refused", "[audio]") {
    Bytes head;
    PutStr(head, "OpusHead");
    head.push_back(1);    // version
    head.push_back(2);    // channels
    PutLe16(head, 312);   // pre-skip
    PutLe32(head, 48000); // input rate
    PutLe16(head, 0);     // gain
    head.push_back(0);    // mapping family
    Bytes opus;
    AppendOggPage(opus, head, 0x02, 0, 0);
    CHECK(std::string(tools::DescribeAudio(opus)) == "Ogg Opus");
    CHECK_FALSE(tools::DecodeAudio(opus));
}

TEST_CASE("A truncated Ogg Vorbis stream fails cleanly", "[audio]") {
    const Bytes cut = VorbisIdentificationOnly();
    CHECK(std::string(tools::DescribeAudio(cut)) == "Ogg Vorbis");
    CHECK_FALSE(tools::DecodeAudio(cut));
    // Every shorter prefix too: none of them may crash, and none may decode.
    for (usize n = 0; n < cut.size(); ++n)
        CHECK_FALSE(tools::DecodeAudio(std::span<const u8>(cut.data(), n)));
}

TEST_CASE("Unrecognised bytes are named as such", "[audio]") {
    const Bytes junk(64, 0x11);
    CHECK(std::string(tools::DescribeAudio(junk)) == "unknown");
    CHECK_FALSE(tools::DecodeAudio(junk));
    CHECK_FALSE(tools::DecodeAudio({}));
    Bytes id3;
    PutStr(id3, "ID3");
    CHECK(std::string(tools::DescribeAudio(id3)) == "MP3");
}

TEST_CASE("Vorbis channel order maps onto WAV order", "[audio]") {
    // Vorbis I §4.3.9 against WAVE_FORMAT_EXTENSIBLE's default masks.
    using V = std::vector<u8>;
    auto map = [](u32 n) {
        const auto s = tools::VorbisToWavOrder(n);
        return V(s.begin(), s.end());
    };
    CHECK(map(3) == V{0, 2, 1});             // L C R           → L R C
    CHECK(map(5) == V{0, 2, 1, 3, 4});       // FL C FR RL RR   → FL FR C BL BR
    CHECK(map(6) == V{0, 2, 1, 5, 3, 4});    // … LFE           → FL FR C LFE BL BR
    CHECK(map(7) == V{0, 2, 1, 6, 5, 3, 4}); // FL C FR SL SR RC LFE → FL FR C LFE BC SL SR
    CHECK(map(8) == V{0, 2, 1, 7, 5, 6, 3, 4});
    // The orders agree for these; the four-channel ambient loops are FL FR RL RR
    // in both.
    CHECK(map(1).empty());
    CHECK(map(2).empty());
    CHECK(map(4).empty());
    // Every map is a permutation.
    for (u32 n : {3u, 5u, 6u, 7u, 8u}) {
        V m = map(n);
        std::sort(m.begin(), m.end());
        for (u32 i = 0; i < n; ++i)
            CHECK(m[i] == i);
    }
}

TEST_CASE("A sound name expands to path shapes, not extensions", "[audio]") {
    using V = std::vector<std::string>;
    // Relative to Sound\, with a take number: as-is and under Sound/, then the
    // trimmed stem the same two ways. The extension is kept; swapping it is
    // the provider's job, inside each tier.
    CHECK(tools::SoundPathCandidates("Units\\Human\\Gyrocopter\\GyrocopterDeath1.flac") ==
          V{"Units\\Human\\Gyrocopter\\GyrocopterDeath1.flac",
            "Sound/Units\\Human\\Gyrocopter\\GyrocopterDeath1.flac",
            "Units\\Human\\Gyrocopter\\GyrocopterDeath.flac",
            "Sound/Units\\Human\\Gyrocopter\\GyrocopterDeath.flac"});
    // Already under Sound\: never doubled.
    CHECK(tools::SoundPathCandidates("Sound\\Interface\\LeftAndRightGlueScreenPopDown.flac") ==
          V{"Sound\\Interface\\LeftAndRightGlueScreenPopDown.flac"});
    // No extension: .flac, so the provider classifies it as a sound.
    CHECK(tools::SoundPathCandidates("Abilities\\Spells\\Other\\Tornado\\TornadoLoop") ==
          V{"Abilities\\Spells\\Other\\Tornado\\TornadoLoop.flac",
            "Sound/Abilities\\Spells\\Other\\Tornado\\TornadoLoop.flac"});
    // A dot in a folder name is not an extension.
    CHECK(tools::SoundPathCandidates("Sound\\A.B\\C") == V{"Sound\\A.B\\C.flac"});
    // Nor is anything but a sound extension. The game's own AnimSounds names a
    // model for its Warcry row; asked for as-is, the provider's model
    // alternatives would hand back the .mdx and the emitter would try to play it.
    CHECK(tools::SoundPathCandidates("Abilities/Spells/Human/WarCry/WarCryCaster.mdl") ==
          V{"Abilities/Spells/Human/WarCry/WarCryCaster.mdl.flac",
            "Sound/Abilities/Spells/Human/WarCry/WarCryCaster.mdl.flac"});
    // Any sound extension is kept, whatever its case.
    CHECK(tools::SoundPathCandidates("Sound\\X.OGG") == V{"Sound\\X.OGG"});
    CHECK(tools::SoundPathCandidates("").empty());
}

// ---- [corpus] ---------------------------------------------------------------

namespace {

struct HeaderFacts {
    u32 channels = 0;
    u32 rate = 0;
    u64 frames = 0; // 0 when the header does not say
};

// What the file's own header claims, read independently of the decoders.
HeaderFacts ReadHeader(std::span<const u8> b) {
    HeaderFacts h;
    auto le32 = [&](usize at) {
        return u32{b[at]} | u32{b[at + 1]} << 8 | u32{b[at + 2]} << 16 | u32{b[at + 3]} << 24;
    };
    if (b.size() > 64 && std::memcmp(b.data(), "OggS", 4) == 0) {
        const usize packet = 27 + usize{b[26]};
        h.channels = b[packet + 11];
        h.rate = le32(packet + 12);
        // The last page's granule position is the stream's length in samples.
        for (usize at = b.size() - 27; at > 0; --at) {
            if (std::memcmp(b.data() + at, "OggS", 4) == 0 && b[at + 4] == 0) {
                h.frames = u64{le32(at + 6)} | u64{le32(at + 10)} << 32;
                break;
            }
        }
    } else if (b.size() > 42 && std::memcmp(b.data(), "fLaC", 4) == 0) {
        const u8* si = b.data() + 8;
        h.rate = u32{si[10]} << 12 | u32{si[11]} << 4 | u32{si[12]} >> 4;
        h.channels = ((si[12] >> 1) & 7) + 1;
        h.frames = u64{si[13] & 0x0Fu} << 32 | u64{si[14]} << 24 | u64{si[15]} << 16 |
                   u64{si[16]} << 8 | si[17];
    } else {
        usize at = 0;
        if (b.size() > 10 && std::memcmp(b.data(), "ID3", 3) == 0)
            at = 10 + ((usize{b[6]} << 21) | (usize{b[7]} << 14) | (usize{b[8]} << 7) | b[9]) +
                 ((b[5] & 0x10) ? 10 : 0);
        for (; at + 4 <= b.size(); ++at) {
            if (b[at] != 0xFF || (b[at + 1] & 0xE0) != 0xE0)
                continue;
            static constexpr u32 kMpeg1[] = {44100, 48000, 32000, 0};
            const u32 version = (b[at + 1] >> 3) & 3; // 3 MPEG-1, 2 MPEG-2, 0 MPEG-2.5
            const u32 base = kMpeg1[(b[at + 2] >> 2) & 3];
            h.rate = version == 3 ? base : version == 2 ? base / 2 : base / 4;
            h.channels = (b[at + 3] >> 6) == 3 ? 1 : 2;
            break;
        }
    }
    return h;
}

bool SweepRequested() {
    const char* v = std::getenv("WDX_AUDIO_CORPUS_SWEEP");
    return v && *v && std::strcmp(v, "0") != 0;
}

bool IsAudioPath(std::string_view p) {
    const auto dot = p.rfind('.');
    if (dot == std::string_view::npos)
        return false;
    const std::string ext = tools::ToLowerAscii(p.substr(dot));
    return ext == ".ogg" || ext == ".flac" || ext == ".mp3" || ext == ".wav";
}

} // namespace

TEST_CASE("Warcraft III's own sounds decode", "[audio][corpus]") {
    FileContentProvider p;
    if (p.GamePath(ProductId::Wc3).empty())
        SKIP("no Warcraft III install found");
    p.SetGame(ProductId::Wc3);
    if (!p.HasCasc())
        SKIP("Warcraft III install has no CASC storage (pre-Reforged?)");

    // One of every shape the game ships, by chained spelling so the tier
    // setting cannot matter.
    struct Case {
        const char* path;
        const char* codec;
        u32 channels;
        u32 rate;
    };
    const Case kCases[] = {
        {"war3.w3mod:_locales\\enus.w3mod:units\\human\\footman\\footmanpissed1.ogg", "Ogg Vorbis",
         1, 22050},
        {"war3.w3mod:sound\\ambient\\ashenvale\\ashenvaleday.ogg", "Ogg Vorbis", 4, 44100},
        {"war3.w3mod:movies\\audio\\war3logo.ogg", "Ogg Vorbis", 6, 44100},
        {"war3.w3mod:sound\\cinematics\\bansheepreaggroa.ogg", "Ogg Vorbis", 1, 88050},
        // Whole, but its last page is never flagged end-of-stream.
        {"war3.w3mod:units\\undead\\cultassassin\\cultassassin_death1.ogg", "Ogg Vorbis", 1, 44100},
        {"war3.w3mod:_de.w3mod:sound\\ambient\\desertloop.flac", "FLAC", 2, 48000},
        {"war3.w3mod:_locales\\enus.w3mod:sound\\dialogue\\extra\\muradintaunt1.mp3", "MP3", 1,
         44100},
    };
    for (const Case& c : kCases) {
        INFO(c.path);
        const auto bytes = p.ReadFile(c.path);
        if (!bytes) {
            WARN(std::string("not in this install: ") + c.path);
            continue;
        }
        CHECK(std::string(tools::DescribeAudio(*bytes)) == c.codec);
        const HeaderFacts h = ReadHeader(*bytes);
        CHECK(h.channels == c.channels);
        CHECK(h.rate == c.rate);

        const auto pcm = tools::DecodeAudio(*bytes);
        REQUIRE(pcm);
        CHECK(pcm->channels == h.channels);
        CHECK(pcm->sampleRate == h.rate);
        const u64 frames = pcm->interleaved.size() / pcm->channels;
        std::printf("[audio] %-9s %u ch %6u Hz %8llu frames  %s\n", c.codec, pcm->channels,
                    pcm->sampleRate, static_cast<unsigned long long>(frames), c.path);
        if (h.frames != 0)
            CHECK(frames == h.frames);

        // Cut in half, a Vorbis stream is refused rather than half played.
        if (std::string(c.codec) == "Ogg Vorbis") {
            const std::span<const u8> half(bytes->data(), bytes->size() / 2);
            CHECK_FALSE(tools::DecodeAudio(half));
        }
    }
}

TEST_CASE("Every Warcraft III sound in the install decodes", "[audio][corpus][sweep]") {
    if (!SweepRequested())
        SKIP("set WDX_AUDIO_CORPUS_SWEEP=1 to decode every audio file in the install");
    FileContentProvider p;
    if (p.GamePath(ProductId::Wc3).empty())
        SKIP("no Warcraft III install found");
    p.SetGame(ProductId::Wc3);
    if (!p.HasCasc())
        SKIP("Warcraft III install has no CASC storage (pre-Reforged?)");

    whiteout::flakes::io::CascOpenKey key;
    key.root = p.InstallPath();
    std::string err;
    const auto casc = whiteout::flakes::io::AcquireSharedCasc(key, err);
    REQUIRE(casc);

    // Every stored spelling, chain and all, once per distinct content.
    std::vector<std::string> paths;
    std::set<std::array<u8, 16>> seen;
    casc->Storage().enumerate([&](const whiteout::storages::casc::EnumerateEntry& e) {
        if (IsAudioPath(e.path) && seen.insert(e.cKey).second)
            paths.emplace_back(e.path);
        return true;
    });
    REQUIRE_FALSE(paths.empty());

    // ReadFile belongs to this thread; the decodes do not.
    std::vector<std::future<std::pair<std::string, bool>>> inFlight;
    const usize lanes = std::max(2u, std::thread::hardware_concurrency());
    usize decoded = 0, notLocal = 0;
    std::vector<std::string> failures;
    std::map<std::string, usize> byCodec;
    auto collect = [&](std::future<std::pair<std::string, bool>>& f) {
        auto [path, ok] = f.get();
        if (ok)
            ++decoded;
        else
            failures.push_back(std::move(path));
    };
    for (const std::string& path : paths) {
        auto bytes = p.ReadFile(path);
        if (!bytes) {
            ++notLocal; // a locale or tier this install never downloaded
            continue;
        }
        ++byCodec[tools::DescribeAudio(*bytes)];
        if (inFlight.size() >= lanes) {
            collect(inFlight.front());
            inFlight.erase(inFlight.begin());
        }
        inFlight.push_back(std::async(std::launch::async, [path, b = std::move(*bytes)] {
            return std::pair{path, tools::DecodeAudio(b).has_value()};
        }));
    }
    for (auto& f : inFlight)
        collect(f);

    std::printf("[audio] sweep: %zu distinct audio files, %zu read, %zu decoded, %zu not local\n",
                paths.size(), paths.size() - notLocal, decoded, notLocal);
    for (const auto& [codec, n] : byCodec)
        std::printf("[audio]   %-10s %zu\n", codec.c_str(), n);
    for (usize i = 0; i < failures.size() && i < 25; ++i)
        std::printf("[audio]   FAILED %s\n", failures[i].c_str());
    CHECK(failures.empty());
}

TEST_CASE("Animation sound events resolve and decode in every tier", "[audio][corpus]") {
    FileContentProvider p;
    if (p.GamePath(ProductId::Wc3).empty())
        SKIP("no Warcraft III install found");
    p.SetGame(ProductId::Wc3);
    if (!p.HasCasc())
        SKIP("Warcraft III install has no CASC storage (pre-Reforged?)");

    const auto slk = p.ReadFile("UI\\SoundInfo\\AnimSounds.slk");
    REQUIRE(slk);
    const auto table = whiteout::flakes::io::ParseSlk(std::span<const u8>(*slk));
    const auto cCode = table.FindColumn("AnimationEventCode");
    const auto cFiles = table.FindColumn("FileNames");
    REQUIRE(cCode >= 0);
    REQUIRE(cFiles >= 0);

    // The only sound table with real event codes (V8); every file it names,
    // one reference per row it appears in.
    std::vector<std::string> refs;
    for (usize r = 1; r < table.RowCount(); ++r) {
        const std::string_view code = table.Cell(r, cCode);
        if (code.empty() || code == "_")
            continue;
        std::string_view files = table.Cell(r, cFiles);
        while (!files.empty()) {
            const auto comma = files.find(',');
            std::string_view tok = files.substr(0, comma);
            while (!tok.empty() && tok.front() == ' ')
                tok.remove_prefix(1);
            while (!tok.empty() && tok.back() == ' ')
                tok.remove_suffix(1);
            if (!tok.empty() && tok != "_")
                refs.emplace_back(tok);
            files = comma == std::string_view::npos ? std::string_view{} : files.substr(comma + 1);
        }
    }
    REQUIRE_FALSE(refs.empty());

    for (Wc3ArtTier tier : {Wc3ArtTier::Classic, Wc3ArtTier::Reforged, Wc3ArtTier::Definitive}) {
        p.SetArtTier(tier);
        usize resolved = 0, undecodable = 0;
        std::map<std::string, usize> byExt;
        std::vector<std::string> misses;
        for (const std::string& ref : refs) {
            std::optional<std::vector<u8>> bytes;
            std::string ext;
            for (const std::string& cand : tools::SoundPathCandidates(ref))
                if ((bytes = p.ReadFile(cand, &ext)))
                    break;
            if (!bytes) {
                misses.push_back(ref);
                continue;
            }
            ++resolved;
            ++byExt[ext];
            if (!tools::DecodeAudio(*bytes)) {
                ++undecodable;
                std::printf("[audio]   UNDECODABLE (%s) %s\n", tools::DescribeAudio(*bytes),
                            ref.c_str());
            }
        }
        std::printf("[audio] AnimSounds tier %d: %zu of %zu references resolve,", static_cast<int>(tier),
                    resolved, refs.size());
        for (const auto& [ext, n] : byExt)
            std::printf(" %s %zu", ext.c_str(), n);
        std::printf("; %zu missing\n", misses.size());
        for (const auto& m : misses)
            std::printf("[audio]   missing %s\n", m.c_str());
        // The misses are files this install does not have, so they are listed,
        // not failed. What must hold is that almost everything resolves, and
        // that everything that resolves plays.
        CHECK(resolved * 10 >= refs.size() * 9);
        CHECK(undecodable == 0);
    }
}
