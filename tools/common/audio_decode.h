#pragma once

// ============================================================================
// Sound bytes to PCM, and the path shapes a sound table's name can take.
//
// The pure half of CubebSoundEmitter: no cubeb, no content provider, no
// threads, so a test can drive it with bytes it built itself. Every format
// Warcraft III ships decodes here: native FLAC, WAV (PCM, float and the ADPCMs)
// and MP3 through dr_libs; Ogg Vorbis through stb_vorbis; Ogg FLAC through
// dr_flac. The format is picked from the file's first bytes, never from its
// name, the way the game's own FMOD does it.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::tools {

struct DecodedPcm {
    std::vector<f32> interleaved; // `channels` samples per frame
    u32 channels = 0;
    u32 sampleRate = 0;
};

// The whole file decoded. Channels come back in WAV/FLAC order whatever the
// source codec was. Nullopt on any failure, never a partial buffer.
std::optional<DecodedPcm> DecodeAudio(std::span<const u8> bytes);

// What the first bytes say the file is: "Ogg Vorbis", "Ogg FLAC", "Ogg Opus",
// "Ogg Speex", "Ogg", "FLAC", "WAV", "MP3" or "unknown". For log lines, so an
// unsupported codec reads differently from a corrupt file.
const char* DescribeAudio(std::span<const u8> bytes);

// For each WAV-order output channel, the Vorbis channel it comes from.
// Vorbis orders 5.1 as FL, C, FR, RL, RR, LFE; WAV and FLAC as FL, FR, C, LFE,
// BL, BR. An empty span means the two orders agree (1, 2 and 4 channels, and
// anything past 8, which Vorbis leaves to the application).
std::span<const u8> VorbisToWavOrder(u32 channels);

// The paths worth asking a content provider for, in order, for one name out
// of a sound table. The name itself, and its stem with trailing digits
// trimmed ("GyrocopterDeath1" → "GyrocopterDeath"), each as-is and under
// `Sound/`, because the unit tables name files relative to that folder.
//
// A sound extension is kept as the table spells it: the provider tries the
// other sound extensions itself, inside each art tier, which is what lets a
// Classic read find its own `.ogg` before the Definitive tier's `.flac`. A name
// with no sound extension gets `.flac` appended so the provider reads it as a
// sound.
std::vector<std::string> SoundPathCandidates(std::string_view name);

} // namespace whiteout::flakes::tools
