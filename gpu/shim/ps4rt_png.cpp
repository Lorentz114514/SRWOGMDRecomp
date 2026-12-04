// SPDX-License-Identifier: GPL-2.0-or-later
#include "ps4rt_png.h"

#include <cstdio>
#include <cstring>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
}

namespace Ps4RtPng {

namespace {
constexpr int kMaxSide = 4096; // save icons are 228x128; anything far larger is not one
}

bool DecodeRgba(const unsigned char* data, size_t size, Image& out) {
    out = {};
    if (!data || !size || size > 64u << 20) {
        return false;
    }
    const AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_PNG);
    AVCodecContext* context = codec ? avcodec_alloc_context3(codec) : nullptr;
    AVPacket* packet = av_packet_alloc();
    AVFrame* frame = av_frame_alloc();
    bool ok = context && packet && frame;
    if (ok) {
        const int opened = avcodec_open2(context, codec, nullptr);
        if (opened < 0) {
            std::fprintf(stderr, "PS4RT PNG: failed to open PNG decoder (FFmpeg error %d)\n", opened);
            ok = false;
        }
    }
    if (ok) {
        ok = av_new_packet(packet, int(size)) == 0;
    }
    if (ok) {
        std::memcpy(packet->data, data, size);
        // A PNG is one packet, one frame. Receive the frame before sending EOF:
        // the decoder may reject the premature second send with EAGAIN.
        const int sent = avcodec_send_packet(context, packet);
        int received = sent < 0 ? sent : avcodec_receive_frame(context, frame);
        if (received == AVERROR(EAGAIN)) {
            const int drain = avcodec_send_packet(context, nullptr);
            received = drain < 0 ? drain : avcodec_receive_frame(context, frame);
        }
        if (received < 0) {
            std::fprintf(stderr, "PS4RT PNG: decoding failed (FFmpeg error %d, %zu input bytes)\n",
                         received, size);
        }
        ok = received == 0 && frame->width > 0 && frame->height > 0 &&
             frame->width <= kMaxSide && frame->height <= kMaxSide;
        if (received == 0 && !ok) {
            std::fprintf(stderr, "PS4RT PNG: invalid decoded image dimensions %dx%d\n",
                         frame->width, frame->height);
        }
    }
    if (ok) {
        SwsContext* sws = sws_getContext(frame->width, frame->height, AVPixelFormat(frame->format),
                                         frame->width, frame->height, AV_PIX_FMT_RGBA, SWS_POINT,
                                         nullptr, nullptr, nullptr);
        ok = sws != nullptr;
        if (ok) {
            out.width = frame->width;
            out.height = frame->height;
            out.rgba.resize(size_t(out.width) * out.height * 4);
            uint8_t* planes[4] = {out.rgba.data(), nullptr, nullptr, nullptr};
            const int strides[4] = {out.width * 4, 0, 0, 0};
            ok = sws_scale(sws, frame->data, frame->linesize, 0, frame->height, planes, strides) ==
                 frame->height;
            sws_freeContext(sws);
        }
    }
    av_frame_free(&frame);
    av_packet_free(&packet);
    avcodec_free_context(&context);
    if (!ok) {
        out = {};
    }
    return ok;
}

bool LoadRgba(const char* path, Image& out) {
    out = {};
    FILE* file = path ? std::fopen(path, "rb") : nullptr;
    if (!file) {
        std::perror("PS4RT PNG: could not open image");
        return false;
    }
    std::vector<unsigned char> bytes;
    unsigned char chunk[65536];
    size_t n;
    while ((n = std::fread(chunk, 1, sizeof(chunk), file)) > 0 && bytes.size() <= (64u << 20)) {
        bytes.insert(bytes.end(), chunk, chunk + n);
    }
    std::fclose(file);
    return DecodeRgba(bytes.data(), bytes.size(), out);
}

bool SaveRgba(const char* path, int width, int height, const unsigned char* data, bool bgra) {
    if (!path || !*path || !data || width <= 0 || height <= 0 || width > 8192 || height > 8192) {
        return false;
    }
    const AVCodec* codec = avcodec_find_encoder(AV_CODEC_ID_PNG);
    AVCodecContext* ctx = codec ? avcodec_alloc_context3(codec) : nullptr;
    AVFrame* frame = av_frame_alloc();
    AVPacket* pkt = av_packet_alloc();
    bool ok = ctx && frame && pkt;
    if (ok) {
        ctx->width = width;
        ctx->height = height;
        ctx->pix_fmt = AV_PIX_FMT_RGB24;
        ctx->time_base = {1, 60};
        ok = avcodec_open2(ctx, codec, nullptr) == 0;
    }
    if (ok) {
        frame->format = AV_PIX_FMT_RGB24;
        frame->width = width;
        frame->height = height;
        ok = av_frame_get_buffer(frame, 32) == 0;
    }
    if (ok) {
        for (int y = 0; y < height; ++y) {
            const unsigned char* src = data + size_t(y) * size_t(width) * 4;
            unsigned char* dst = frame->data[0] + size_t(y) * size_t(frame->linesize[0]);
            if (bgra) {
                for (int x = 0; x < width; ++x) {
                    dst[x * 3 + 0] = src[x * 4 + 2];
                    dst[x * 3 + 1] = src[x * 4 + 1];
                    dst[x * 3 + 2] = src[x * 4 + 0];
                }
            } else {
                for (int x = 0; x < width; ++x) {
                    dst[x * 3 + 0] = src[x * 4 + 0];
                    dst[x * 3 + 1] = src[x * 4 + 1];
                    dst[x * 3 + 2] = src[x * 4 + 2];
                }
            }
        }
        frame->pts = 0;
        ok = avcodec_send_frame(ctx, frame) == 0 && avcodec_receive_packet(ctx, pkt) == 0;
    }
    if (ok) {
        FILE* f = std::fopen(path, "wb");
        if (f) {
            ok = std::fwrite(pkt->data, 1, size_t(pkt->size), f) == size_t(pkt->size);
            std::fclose(f);
        } else {
            ok = false;
        }
    }
    av_packet_free(&pkt);
    av_frame_free(&frame);
    avcodec_free_context(&ctx);
    return ok;
}

} // namespace Ps4RtPng
