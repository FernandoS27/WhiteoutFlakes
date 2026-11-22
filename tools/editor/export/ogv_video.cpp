#include "ogv_video.h"

#include "renderer/assets/video_decoder.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <map>

#if WDX_HAVE_THEORA
#include <theora/theoradec.h>
#include <theora/theoraenc.h>
#endif

namespace whiteout::flakes {

f32 OgvFrameRate(std::span<const u8> bytes) {
    // The identification header: 0x80 "theora", version, sizes, then the
    // rate's numerator and denominator, big-endian, 22 bytes in.
    constexpr u8 kMagic[] = {0x80, 't', 'h', 'e', 'o', 'r', 'a'};
    const auto at = std::search(bytes.begin(), bytes.end(), std::begin(kMagic), std::end(kMagic));
    if (bytes.end() - at < 30)
        return 0.0f;
    const auto be32 = [&](isize offset) {
        u32 v = 0;
        for (isize i = 0; i < 4; ++i)
            v = (v << 8) | at[offset + i];
        return v;
    };
    const u32 numerator = be32(22);
    const u32 denominator = be32(26);
    return denominator != 0 ? static_cast<f32>(static_cast<f64>(numerator) / denominator) : 0.0f;
}

#if WDX_HAVE_THEORA

namespace {

// What the viewer keeps of a video it plays: a story-mode screen runs for
// minutes, and every frame it keeps is a texture.
constexpr u32 kPreviewMaxSide = 512;
constexpr usize kPreviewByteBudget = usize{48} << 20;
// A key frame this often: where a loop restarts, and the granule's shift.
constexpr int kKeyframeShift = 6;

/// Each side halved (a 2x2 mean) until neither passes @p maxSide.
void Shrink(std::vector<u8>& rgba, u32& width, u32& height, u32 maxSide) {
    while ((width > maxSide || height > maxSide) && width > 1 && height > 1) {
        const u32 w = width / 2, h = height / 2;
        std::vector<u8> half(static_cast<usize>(w) * h * 4);
        for (u32 y = 0; y < h; ++y)
            for (u32 x = 0; x < w; ++x)
                for (u32 c = 0; c < 4; ++c) {
                    const auto at = [&](u32 sx, u32 sy) {
                        return static_cast<u32>(rgba[(static_cast<usize>(sy) * width + sx) * 4 + c]);
                    };
                    const u32 sum = at(2 * x, 2 * y) + at(2 * x + 1, 2 * y) + at(2 * x, 2 * y + 1) +
                                    at(2 * x + 1, 2 * y + 1);
                    half[(static_cast<usize>(y) * w + x) * 4 + c] = static_cast<u8>((sum + 2) / 4);
                }
        rgba = std::move(half);
        width = w;
        height = h;
    }
}

u8 Clamp8(f32 v) {
    return static_cast<u8>(std::clamp(std::lround(v), 0L, 255L));
}

} // namespace

bool HasVideoCodec() {
    return true;
}

std::vector<u8> EncodeOgv(const VideoFrames& video, int quality, std::string& problem) {
    std::vector<u8> out;
    if (video.width == 0 || video.height == 0 || video.rgba.empty() || !(video.fps > 0)) {
        problem = "a video needs a size, a rate and a frame";
        return out;
    }
    const usize frameBytes = static_cast<usize>(video.width) * video.height * 4;
    for (const std::vector<u8>& frame : video.rgba)
        if (frame.size() != frameBytes) {
            problem = "the frames are not all one size";
            return out;
        }
    // The coded frame is whole 16-pixel blocks; the picture is the image.
    const u32 frameW = (video.width + 15) & ~15u;
    const u32 frameH = (video.height + 15) & ~15u;

    th_info info;
    th_info_init(&info);
    info.frame_width = frameW;
    info.frame_height = frameH;
    info.pic_width = video.width;
    info.pic_height = video.height;
    info.pic_x = 0;
    info.pic_y = 0;
    const bool whole = std::fabs(video.fps - std::round(video.fps)) < 1e-4f;
    info.fps_numerator = whole ? static_cast<ogg_uint32_t>(std::lround(video.fps))
                               : static_cast<ogg_uint32_t>(std::lround(video.fps * 1000.0f));
    info.fps_denominator = whole ? 1 : 1000;
    info.aspect_numerator = 1;
    info.aspect_denominator = 1;
    info.colorspace = TH_CS_UNSPECIFIED;
    info.pixel_fmt = TH_PF_420;
    info.target_bitrate = 0;
    info.quality = std::clamp(quality, 0, 63);
    info.keyframe_granule_shift = kKeyframeShift;
    th_enc_ctx* encoder = th_encode_alloc(&info);
    th_info_clear(&info);
    if (encoder == nullptr) {
        problem = "the Theora encoder refused the video's format";
        return out;
    }

    ogg_stream_state stream;
    ogg_stream_init(&stream, static_cast<int>(0x57444656u)); // "WDFV"
    const auto writePage = [&out](const ogg_page& page) {
        out.insert(out.end(), page.header, page.header + page.header_len);
        out.insert(out.end(), page.body, page.body + page.body_len);
    };
    const auto fail = [&](const char* why) {
        problem = why;
        out.clear();
        ogg_stream_clear(&stream);
        th_encode_free(encoder);
        return std::vector<u8>{};
    };

    th_comment comment;
    th_comment_init(&comment);
    ogg_packet packet;
    ogg_page page;
    // The identification header is a page of its own; the other two follow,
    // flushed, so the first frame starts a page.
    if (th_encode_flushheader(encoder, &comment, &packet) <= 0) {
        th_comment_clear(&comment);
        return fail("the Theora encoder wrote no header");
    }
    ogg_stream_packetin(&stream, &packet);
    if (ogg_stream_pageout(&stream, &page) != 1) {
        th_comment_clear(&comment);
        return fail("the Ogg stream made no header page");
    }
    writePage(page);
    for (;;) {
        const int made = th_encode_flushheader(encoder, &comment, &packet);
        if (made < 0) {
            th_comment_clear(&comment);
            return fail("the Theora encoder failed a header");
        }
        if (made == 0)
            break;
        ogg_stream_packetin(&stream, &packet);
    }
    th_comment_clear(&comment);
    while (ogg_stream_flush(&stream, &page) != 0)
        writePage(page);

    // BT.601 studio range, which is what a Theora decoder assumes of an
    // unspecified colour space; the picture's edge repeats into the padding.
    std::vector<u8> luma(static_cast<usize>(frameW) * frameH);
    std::vector<u8> cb(static_cast<usize>(frameW / 2) * (frameH / 2));
    std::vector<u8> cr(cb.size());
    for (usize f = 0; f < video.rgba.size(); ++f) {
        const std::vector<u8>& rgba = video.rgba[f];
        const auto rgb = [&](u32 x, u32 y, u32 c) {
            x = std::min(x, video.width - 1);
            y = std::min(y, video.height - 1);
            return static_cast<f32>(rgba[(static_cast<usize>(y) * video.width + x) * 4 + c]);
        };
        for (u32 y = 0; y < frameH; ++y)
            for (u32 x = 0; x < frameW; ++x)
                luma[static_cast<usize>(y) * frameW + x] =
                    Clamp8(16.0f + 0.257f * rgb(x, y, 0) + 0.504f * rgb(x, y, 1) + 0.098f * rgb(x, y, 2));
        for (u32 y = 0; y < frameH / 2; ++y)
            for (u32 x = 0; x < frameW / 2; ++x) {
                f32 r = 0, g = 0, b = 0;
                for (u32 k = 0; k < 4; ++k) {
                    r += rgb(2 * x + (k & 1), 2 * y + (k >> 1), 0);
                    g += rgb(2 * x + (k & 1), 2 * y + (k >> 1), 1);
                    b += rgb(2 * x + (k & 1), 2 * y + (k >> 1), 2);
                }
                r *= 0.25f;
                g *= 0.25f;
                b *= 0.25f;
                const usize at = static_cast<usize>(y) * (frameW / 2) + x;
                cb[at] = Clamp8(128.0f - 0.148f * r - 0.291f * g + 0.439f * b);
                cr[at] = Clamp8(128.0f + 0.439f * r - 0.368f * g - 0.071f * b);
            }
        th_ycbcr_buffer planes;
        planes[0] = {static_cast<int>(frameW), static_cast<int>(frameH), static_cast<int>(frameW), luma.data()};
        planes[1] = {static_cast<int>(frameW / 2), static_cast<int>(frameH / 2), static_cast<int>(frameW / 2),
                     cb.data()};
        planes[2] = {static_cast<int>(frameW / 2), static_cast<int>(frameH / 2), static_cast<int>(frameW / 2),
                     cr.data()};
        if (th_encode_ycbcr_in(encoder, planes) < 0)
            return fail("the Theora encoder refused a frame");
        const int last = f + 1 == video.rgba.size() ? 1 : 0;
        for (;;) {
            const int made = th_encode_packetout(encoder, last, &packet);
            if (made < 0)
                return fail("the Theora encoder failed a frame");
            if (made == 0)
                break;
            ogg_stream_packetin(&stream, &packet);
            while (ogg_stream_pageout(&stream, &page) != 0)
                writePage(page);
        }
    }
    while (ogg_stream_flush(&stream, &page) != 0)
        writePage(page);
    ogg_stream_clear(&stream);
    th_encode_free(encoder);
    return out;
}

std::optional<VideoFrames> DecodeOgv(std::span<const u8> bytes, u32 maxSide, usize byteBudget,
                                     std::string& problem) {
    ogg_sync_state sync;
    ogg_sync_init(&sync);
    char* into = ogg_sync_buffer(&sync, static_cast<long>(bytes.size()));
    std::memcpy(into, bytes.data(), bytes.size());
    ogg_sync_wrote(&sync, static_cast<long>(bytes.size()));

    th_info info;
    th_comment comment;
    th_info_init(&info);
    th_comment_init(&comment);
    th_setup_info* setup = nullptr;
    th_dec_ctx* decoder = nullptr;
    // Every stream the file opens; the first whose opening packet is a Theora
    // header is the video, and the rest (a skeleton, sound) are passed over.
    std::map<int, ogg_stream_state> streams;
    int video = -1;
    std::vector<int> refused;

    VideoFrames out;
    u32 stride = 1;   // every stride-th frame kept
    usize decoded = 0; // frames decoded, kept or not
    usize keep = 0;    // how many fit the budget, once the size is known
    std::vector<u8> last;
    bool failed = false;
    const auto take = [&](const std::vector<u8>& frame) {
        if (decoded++ % stride != 0)
            return;
        out.rgba.push_back(frame);
        if (out.rgba.size() > keep) {
            // Over the budget: every other one kept goes, and the rest of the
            // video is read at the wider stride.
            std::vector<std::vector<u8>> thinned;
            for (usize i = 0; i < out.rgba.size(); i += 2)
                thinned.push_back(std::move(out.rgba[i]));
            out.rgba = std::move(thinned);
            stride *= 2;
        }
    };

    ogg_page page;
    while (!failed && ogg_sync_pageout(&sync, &page) == 1) {
        const int serial = ogg_page_serialno(&page);
        if (std::find(refused.begin(), refused.end(), serial) != refused.end())
            continue;
        if (video != -1 && serial != video)
            continue;
        auto [it, fresh] = streams.try_emplace(serial);
        if (fresh)
            ogg_stream_init(&it->second, serial);
        ogg_stream_pagein(&it->second, &page);
        ogg_packet packet;
        while (!failed && ogg_stream_packetout(&it->second, &packet) > 0) {
            if (decoder == nullptr) {
                const int header = th_decode_headerin(&info, &comment, &setup, &packet);
                if (header > 0) {
                    video = serial;
                    continue;
                }
                if (header < 0) {
                    if (video == -1) {
                        refused.push_back(serial);
                        th_info_clear(&info);
                        th_info_init(&info);
                        break;
                    }
                    problem = "a Theora header is damaged";
                    failed = true;
                    break;
                }
                decoder = th_decode_alloc(&info, setup);
                if (decoder == nullptr) {
                    problem = "the Theora decoder refused the stream";
                    failed = true;
                    break;
                }
                out.fps = info.fps_denominator != 0
                              ? static_cast<f32>(info.fps_numerator) / static_cast<f32>(info.fps_denominator)
                              : 0.0f;
                out.width = info.pic_width;
                out.height = info.pic_height;
                u32 w = out.width, h = out.height;
                while ((w > maxSide || h > maxSide) && w > 1 && h > 1) {
                    w /= 2;
                    h /= 2;
                }
                keep = std::max<usize>(1, byteBudget / (static_cast<usize>(std::max(w, 1u)) * std::max(h, 1u) * 4));
            }
            ogg_int64_t granule = 0;
            const int result = th_decode_packetin(decoder, &packet, &granule);
            if (result == TH_DUPFRAME) {
                if (!last.empty())
                    take(last);
                continue;
            }
            if (result != 0)
                continue; // a damaged packet: the next key frame mends it
            th_ycbcr_buffer planes;
            if (th_decode_ycbcr_out(decoder, planes) != 0)
                continue;
            u32 w = info.pic_width, h = info.pic_height;
            std::vector<u8> rgba(static_cast<usize>(w) * h * 4);
            for (u32 y = 0; y < h; ++y)
                for (u32 x = 0; x < w; ++x) {
                    const u32 fx = x + info.pic_x, fy = y + info.pic_y;
                    const auto sample = [&](int plane) {
                        const th_img_plane& p = planes[plane];
                        const u32 px = plane == 0 ? fx : fx * p.width / planes[0].width;
                        const u32 py = plane == 0 ? fy : fy * p.height / planes[0].height;
                        return static_cast<f32>(p.data[static_cast<std::ptrdiff_t>(py) * p.stride + px]);
                    };
                    const f32 yy = 1.164f * (sample(0) - 16.0f);
                    const f32 u = sample(1) - 128.0f, v = sample(2) - 128.0f;
                    u8* px = &rgba[(static_cast<usize>(y) * w + x) * 4];
                    px[0] = Clamp8(yy + 1.596f * v);
                    px[1] = Clamp8(yy - 0.392f * u - 0.813f * v);
                    px[2] = Clamp8(yy + 2.017f * u);
                    px[3] = 255;
                }
            Shrink(rgba, w, h, maxSide);
            out.width = w;
            out.height = h;
            last = rgba;
            take(rgba);
        }
    }
    for (auto& [serial, stream] : streams)
        ogg_stream_clear(&stream);
    if (decoder != nullptr)
        th_decode_free(decoder);
    th_setup_free(setup);
    th_comment_clear(&comment);
    th_info_clear(&info);
    ogg_sync_clear(&sync);
    if (failed)
        return std::nullopt;
    if (out.rgba.empty()) {
        problem = video == -1 ? "no Theora stream" : "the video holds no frame";
        return std::nullopt;
    }
    out.fps /= static_cast<f32>(stride);
    return out;
}

namespace {

bool DecodeForRenderer(std::span<const u8> bytes, renderer::assets::DecodedVideo& out) {
    std::string problem;
    std::optional<VideoFrames> video = DecodeOgv(bytes, kPreviewMaxSide, kPreviewByteBudget, problem);
    if (!video) {
        std::fprintf(stderr, "[video] not played: %s\n", problem.c_str());
        return false;
    }
    out.width = static_cast<i32>(video->width);
    out.height = static_cast<i32>(video->height);
    out.fps = video->fps;
    out.frames = std::move(video->rgba);
    return true;
}

} // namespace

void RegisterVideoDecoder() {
    renderer::assets::SetVideoDecoder(&DecodeForRenderer);
}

#else

bool HasVideoCodec() {
    return false;
}

std::vector<u8> EncodeOgv(const VideoFrames&, int, std::string& problem) {
    problem = "this build has no Theora codec";
    return {};
}

std::optional<VideoFrames> DecodeOgv(std::span<const u8>, u32, usize, std::string& problem) {
    problem = "this build has no Theora codec";
    return std::nullopt;
}

void RegisterVideoDecoder() {}

#endif

} // namespace whiteout::flakes
