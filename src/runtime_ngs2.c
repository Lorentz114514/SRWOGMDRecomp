/* Clean-room libSceNgs2 software audio mixer for SRWOGMDRecomp (Sony SCREAM 7.14.6 backend).
 * Decodes ATRAC9 (via LibAtrac9), PS-ADPCM (VAG), and PCM16LE waveform blocks lazily on
 * sceNgs2SystemRender, maintains accurate streaming ring-buffer cursors in sceNgs2VoiceGetState,
 * routes Sampler -> Submixer -> Mastering graphs, and mixes into float32 output buffers. */
#define _GNU_SOURCE
#include "runtime.h"
#include "runtime_ngs2.h"
#include "third_party/LibAtrac9/C/src/libatrac9.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NGS2_MAGIC_SYSTEM 0x4E475332u /* 'NGS2' */
#define NGS2_MAGIC_RACK   0x5241434Bu /* 'RACK' */
#define NGS2_MAGIC_VOICE  0x564F4943u /* 'VOIC' */

#define NGS2_MAX_RACK_VOICES 1024u
#define NGS2_MAX_PORTS       4u
#define NGS2_MAX_CHANNELS    8u
#define NGS2_MAX_RENDER_BUFS 14u
#define NGS2_MAX_FRAMES      4096u
#define NGS2_BLOCK_QUEUE_CAP 32u
#define NGS2_FIFO_FRAMES_CAP 8192u
#define NGS2_AT9_CARRY_CAP   16384u

typedef enum {
    VOICE_KIND_SAMPLER = 0,
    VOICE_KIND_SUBMIX  = 1,
    VOICE_KIND_MASTER  = 2
} Ngs2VoiceKind;

typedef struct {
    Ngs2WaveformBlock block;
    const uint8_t    *base;
} Ngs2QueuedBlock;

typedef struct Ngs2Voice Ngs2Voice;
typedef struct Ngs2Rack  Ngs2Rack;
typedef struct Ngs2System Ngs2System;

struct Ngs2Voice {
    uint32_t      magic;
    Ngs2VoiceKind kind;
    Ngs2Rack     *rack;
    uint32_t      flags;

    Ngs2Voice    *port_dest[NGS2_MAX_PORTS];
    float         port_vol[NGS2_MAX_PORTS];
    int32_t       output_id; /* MASTER: render buffer index (-1 = default first valid) */

    /* Mixing accumulation buffer (allocated on demand for SUBMIX / MASTER voices) */
    float        *acc; /* 8 * NGS2_MAX_FRAMES floats */

    /* SAMPLER fields */
    Ngs2WaveformFormat format;
    int                has_format;
    uint32_t           src_ch;
    uint32_t           sample_rate;
    float              pitch;

    float              matrix[64];
    uint32_t           matrix_len;
    int                have_matrix;
    int                matrix_nonzero;

    Ngs2QueuedBlock    queue[NGS2_BLOCK_QUEUE_CAP];
    uint32_t           q_head;
    uint32_t           q_count;
    uint32_t           blk_cursor;      /* byte offset inside queue[q_head].block */
    uint32_t           repeats_left;    /* remaining repeats (0xFFFFFFFF = infinite) */
    uint32_t           skip_left;       /* samples left to skip in current block pass */
    uint64_t           blk_out_count;   /* kept samples in current block pass */
    uint64_t           blk_out_limit;   /* 0 = decode until dataSize exhausted */
    int                ever_had_block;

    /* Decoder state */
    void              *at9_handle;
    Atrac9CodecInfo    at9_info;
    int                at9_ready;
    uint8_t            at9_carry[NGS2_AT9_CARRY_CAP];
    uint32_t           at9_carry_len;
    uint32_t           at9_wait_ticks;
    int32_t            vag_s1[NGS2_MAX_CHANNELS];
    int32_t            vag_s2[NGS2_MAX_CHANNELS];

    /* Decoded interleaved float PCM FIFO (allocated on demand for SAMPLER voices) */
    float             *pcm_fifo; /* NGS2_FIFO_FRAMES_CAP * NGS2_MAX_CHANNELS floats */
    uint32_t           fifo_head;
    uint32_t           fifo_count;
    double             resample_frac;

    uint64_t           num_decoded_samples;
    const void        *cur_addr;

    /* Micro fade-out tail (128 samples / ~2.7ms) to prevent clicks on abrupt STOP/KILL */
    float              last_out8[NGS2_MAX_CHANNELS];
    uint32_t           declick_rem;
};

struct Ngs2Rack {
    uint32_t    magic;
    Ngs2System *system;
    uint32_t    rack_id;
    Ngs2Voice  *voices[NGS2_MAX_RACK_VOICES];
    uint32_t    max_voice_idx;
};

struct Ngs2System {
    uint32_t   magic;
    uint32_t   sample_rate;
    uint32_t   grain_samples;
    Ngs2Rack **racks;
    uint32_t   num_racks;
    uint32_t   cap_racks;
    float     *render_scratch; /* NGS2_MAX_RENDER_BUFS * NGS2_MAX_FRAMES * NGS2_MAX_CHANNELS */
    float     *voice_tmp;      /* NGS2_MAX_FRAMES * NGS2_MAX_CHANNELS */
    float     *sampler_tmp;    /* NGS2_MAX_FRAMES * NGS2_MAX_CHANNELS */
    uint64_t   render_calls;
};

static pthread_mutex_t g_ngs2_lock = PTHREAD_MUTEX_INITIALIZER;

/* ---- Trace Diagnostics (enabled when PS4RT_AUDIO_TRACE is non-empty) ---- */
static int ngs2_trace_on(void) {
    static int init = 0;
    static int on = 0;
    if (!init) {
        const char *e = getenv("PS4RT_AUDIO_TRACE");
        on = (e && *e && strcmp(e, "0") != 0) ? 1 : 0;
        init = 1;
    }
    return on;
}

static uint32_t g_seen_param_ids[64];
static uint32_t g_seen_param_count = 0;
static uint32_t g_trace_matrix_count = 0;
static uint32_t g_trace_addblk_count = 0;
static uint32_t g_trace_bad_handle_count = 0;

static void trace_param_once(uint32_t id, uint16_t size) {
    if (!ngs2_trace_on()) return;
    for (uint32_t i = 0; i < g_seen_param_count; ++i) {
        if (g_seen_param_ids[i] == id) return;
    }
    if (g_seen_param_count < 64u) {
        g_seen_param_ids[g_seen_param_count++] = id;
        fprintf(stderr, "[ngs2] first param id=0x%08x size=0x%x\n", id, (unsigned)size);
        fflush(stderr);
    }
}

static void trace_bad_handle(const char *fn, uint64_t h) {
    if (!ngs2_trace_on()) return;
    if (g_trace_bad_handle_count < 32u) {
        ++g_trace_bad_handle_count;
        fprintf(stderr, "[ngs2] invalid handle in %s: 0x%llx\n", fn, (unsigned long long)h);
        fflush(stderr);
    }
}

/* ---- Handle Validation ---- */
static Ngs2System *as_system(uint64_t h) {
    if (h < 0x10000ULL) return NULL;
    Ngs2System *s = (Ngs2System *)(uintptr_t)h;
    return s->magic == NGS2_MAGIC_SYSTEM ? s : NULL;
}

static Ngs2Rack *as_rack(uint64_t h) {
    if (h < 0x10000ULL) return NULL;
    Ngs2Rack *r = (Ngs2Rack *)(uintptr_t)h;
    return r->magic == NGS2_MAGIC_RACK ? r : NULL;
}

static Ngs2Voice *as_voice(uint64_t h) {
    if (h < 0x10000ULL) return NULL;
    Ngs2Voice *v = (Ngs2Voice *)(uintptr_t)h;
    return v->magic == NGS2_MAGIC_VOICE ? v : NULL;
}

/* ---- ATRAC9 Helper ---- */
static int fix_at9_config(uint32_t raw_u32, uint8_t out[4]) {
    memcpy(out, &raw_u32, 4);
    if (out[0] == 0xFEu) return 1;
    if (out[3] == 0xFEu) {
        uint8_t b0 = out[0], b1 = out[1], b2 = out[2], b3 = out[3];
        out[0] = b3;
        out[1] = b2;
        out[2] = b1;
        out[3] = b0;
        return 1;
    }
    return 0;
}

static int sampler_reset_decoder(Ngs2Voice *v) {
    memset(v->vag_s1, 0, sizeof(v->vag_s1));
    memset(v->vag_s2, 0, sizeof(v->vag_s2));
    v->at9_carry_len = 0;
    v->at9_wait_ticks = 0;

    if (v->format.type != NGS2_WAVEFORM_ATRAC9) {
        v->at9_ready = 0;
        return 1;
    }
    uint8_t cfg[4];
    if (!fix_at9_config(v->format.configData, cfg)) {
        v->at9_ready = 0;
        return 0;
    }
    if (!v->at9_handle) {
        v->at9_handle = Atrac9GetHandle();
        if (!v->at9_handle) {
            v->at9_ready = 0;
            return 0;
        }
    }
    int err = Atrac9InitDecoder(v->at9_handle, cfg);
    if (err != 0) {
        v->at9_ready = 0;
        return 0;
    }
    if (Atrac9GetCodecInfo(v->at9_handle, &v->at9_info) != 0 ||
        v->at9_info.superframeSize <= 0 || v->at9_info.framesInSuperframe <= 0 ||
        v->at9_info.frameSamples <= 0 || v->at9_info.channels <= 0) {
        v->at9_ready = 0;
        return 0;
    }
    v->at9_ready = 1;
    return 1;
}

static void sampler_clear_queue(Ngs2Voice *v) {
    v->q_head = 0;
    v->q_count = 0;
    v->blk_cursor = 0;
    v->repeats_left = 0;
    v->skip_left = 0;
    v->blk_out_count = 0;
    v->blk_out_limit = 0;
    v->fifo_head = 0;
    v->fifo_count = 0;
    v->resample_frac = 0.0;
    v->at9_carry_len = 0;
    v->at9_wait_ticks = 0;
    v->cur_addr = NULL;
}

static void voice_free(Ngs2Voice *v) {
    if (!v) return;
    if (v->at9_handle) {
        Atrac9ReleaseHandle(v->at9_handle);
        v->at9_handle = NULL;
    }
    free(v->acc);
    free(v->pcm_fifo);
    v->magic = 0;
    free(v);
}

static void rack_clear_refs_to(Ngs2System *sys, const Ngs2Rack *dead_rack) {
    if (!sys) return;
    for (uint32_t r = 0; r < sys->num_racks; ++r) {
        Ngs2Rack *rk = sys->racks[r];
        if (!rk || rk == dead_rack) continue;
        for (uint32_t vi = 0; vi <= rk->max_voice_idx && vi < NGS2_MAX_RACK_VOICES; ++vi) {
            Ngs2Voice *v = rk->voices[vi];
            if (!v) continue;
            for (uint32_t p = 0; p < NGS2_MAX_PORTS; ++p) {
                if (v->port_dest[p] && v->port_dest[p]->rack == dead_rack) {
                    v->port_dest[p] = NULL;
                }
            }
        }
    }
}

static void rack_free_internal(Ngs2Rack *rk) {
    if (!rk) return;
    for (uint32_t i = 0; i <= rk->max_voice_idx && i < NGS2_MAX_RACK_VOICES; ++i) {
        if (rk->voices[i]) {
            voice_free(rk->voices[i]);
            rk->voices[i] = NULL;
        }
    }
    rk->magic = 0;
    free(rk);
}

/* ---- FIFO & Block Queue Helpers ---- */
static void fifo_ensure_room(Ngs2Voice *v, uint32_t needed_frames) {
    uint32_t ch = v->src_ch ? v->src_ch : 1u;
    if (v->fifo_head + v->fifo_count + needed_frames > NGS2_FIFO_FRAMES_CAP) {
        if (v->fifo_count > 0 && v->fifo_head > 0) {
            memmove(v->pcm_fifo, v->pcm_fifo + (size_t)v->fifo_head * ch,
                    (size_t)v->fifo_count * ch * sizeof(float));
        }
        v->fifo_head = 0;
    }
}

static void fifo_push_frames(Ngs2Voice *v, const float *interleaved, uint32_t nframes) {
    uint32_t ch = v->src_ch ? v->src_ch : 1u;
    if (!nframes || !v->pcm_fifo) return;

    uint32_t offset = 0;
    if (v->skip_left > 0) {
        uint32_t sk = v->skip_left < nframes ? v->skip_left : nframes;
        v->skip_left -= sk;
        offset += sk;
        nframes -= sk;
    }
    if (!nframes) return;

    if (v->blk_out_limit > 0) {
        if (v->blk_out_count >= v->blk_out_limit) return;
        uint64_t avail = v->blk_out_limit - v->blk_out_count;
        if ((uint64_t)nframes > avail) nframes = (uint32_t)avail;
    }
    if (!nframes) return;

    fifo_ensure_room(v, nframes);
    uint32_t cap_left = NGS2_FIFO_FRAMES_CAP - (v->fifo_head + v->fifo_count);
    if (nframes > cap_left) nframes = cap_left;
    if (!nframes) return;

    memcpy(v->pcm_fifo + (size_t)(v->fifo_head + v->fifo_count) * ch,
           interleaved + (size_t)offset * ch,
           (size_t)nframes * ch * sizeof(float));
    v->fifo_count += nframes;
    v->blk_out_count += nframes;
    v->num_decoded_samples += nframes;
}

static void init_front_block_state(Ngs2Voice *v, int is_repeat) {
    const Ngs2QueuedBlock *qb = &v->queue[v->q_head];
    v->blk_cursor = 0;
    v->skip_left = qb->block.numSkipSamples;
    v->blk_out_count = 0;
    v->blk_out_limit = qb->block.numSamples;
    if (!is_repeat) {
        v->repeats_left = qb->block.numRepeats;
    } else if (v->format.type == NGS2_WAVEFORM_ATRAC9 || v->format.type == NGS2_WAVEFORM_VAG) {
        /* Restarting backward on a looped block requires resetting decoder overlap/history */
        if (v->format.type == NGS2_WAVEFORM_ATRAC9 && v->at9_ready && v->at9_handle) {
            uint8_t cfg[4];
            if (fix_at9_config(v->format.configData, cfg)) {
                Atrac9InitDecoder(v->at9_handle, cfg);
            }
        }
        memset(v->vag_s1, 0, sizeof(v->vag_s1));
        memset(v->vag_s2, 0, sizeof(v->vag_s2));
    }
    v->cur_addr = qb->base ? (qb->base + qb->block.dataOffset) : NULL;
}

/* Advance or repeat the front block once it finishes. Returns 1 if a block remains ready. */
static int advance_front_block(Ngs2Voice *v) {
    if (v->q_count == 0) return 0;
    const Ngs2QueuedBlock *qb = &v->queue[v->q_head];
    if (qb->block.numRepeats == 0xFFFFFFFFu) {
        init_front_block_state(v, 1);
        return 1;
    }
    if (v->repeats_left > 0) {
        --v->repeats_left;
        init_front_block_state(v, 1);
        return 1;
    }
    v->q_head = (v->q_head + 1u) % NGS2_BLOCK_QUEUE_CAP;
    --v->q_count;
    if (v->q_count > 0) {
        init_front_block_state(v, 0);
        return 1;
    }
    return 0;
}

static void update_cur_addr(Ngs2Voice *v) {
    if (v->q_count == 0) return;
    const Ngs2QueuedBlock *qb = &v->queue[v->q_head];
    if (qb->base) {
        v->cur_addr = qb->base + qb->block.dataOffset + v->blk_cursor;
    }
}

/* Decode one ATRAC9 superframe into pcm_fifo. Returns 1 if progress made, 0 if empty/waiting. */
static int decode_at9_unit(Ngs2Voice *v) {
    if (!v->at9_ready || !v->at9_handle) return 0;
    uint32_t sf_size = (uint32_t)v->at9_info.superframeSize;
    uint32_t nframes = (uint32_t)v->at9_info.framesInSuperframe;
    uint32_t fsamp = (uint32_t)v->at9_info.frameSamples;
    uint32_t ch = v->src_ch;
    if (!sf_size || sf_size > NGS2_AT9_CARRY_CAP || fsamp > 256u || ch == 0 || ch > NGS2_MAX_CHANNELS) {
        return 0;
    }

    const uint8_t *sf_ptr = NULL;
    uint8_t local_sf[NGS2_AT9_CARRY_CAP];

    while (v->q_count > 0) {
        const Ngs2QueuedBlock *qb = &v->queue[v->q_head];
        if (!qb->base || v->blk_cursor >= qb->block.dataSize ||
            (v->blk_out_limit > 0 && v->blk_out_count >= v->blk_out_limit)) {
            if (!advance_front_block(v)) break;
            continue;
        }
        uint32_t rem = qb->block.dataSize - v->blk_cursor;
        if (v->at9_carry_len == 0 && rem >= sf_size) {
            /* Fast path: full superframe sits directly inside the active block */
            sf_ptr = qb->base + qb->block.dataOffset + v->blk_cursor;
            v->blk_cursor += sf_size;
            update_cur_addr(v);
            break;
        }
        /* Slow/split path: assemble superframe across block boundary into carry buffer */
        uint32_t need = sf_size - v->at9_carry_len;
        uint32_t take = rem < need ? rem : need;
        memcpy(v->at9_carry + v->at9_carry_len, qb->base + qb->block.dataOffset + v->blk_cursor, take);
        v->at9_carry_len += take;
        v->blk_cursor += take;
        update_cur_addr(v);
        if (v->blk_cursor >= qb->block.dataSize) {
            advance_front_block(v);
        }
        if (v->at9_carry_len == sf_size) {
            memcpy(local_sf, v->at9_carry, sf_size);
            v->at9_carry_len = 0;
            v->at9_wait_ticks = 0;
            sf_ptr = local_sf;
            break;
        }
    }

    if (!sf_ptr) {
        return 0;
    }

    uint32_t sf_remain = sf_size;
    const uint8_t *fp = sf_ptr;
    for (uint32_t fi = 0; fi < nframes; ++fi) {
        int16_t raw_pcm[256 * NGS2_MAX_CHANNELS];
        float flt_pcm[256 * NGS2_MAX_CHANNELS];
        int used = 0;
        int e = Atrac9Decode(v->at9_handle, fp, raw_pcm, &used);
        if (e != 0 || used <= 0 || (uint32_t)used > sf_remain) {
            if (ngs2_trace_on()) {
                fprintf(stderr, "[ngs2] Atrac9Decode err=%d used=%d remain=%u\n", e, used, sf_remain);
                fflush(stderr);
            }
            break;
        }
        fp += used;
        sf_remain -= (uint32_t)used;

        uint32_t total_samp = fsamp * ch;
        for (uint32_t i = 0; i < total_samp; ++i) {
            flt_pcm[i] = (float)raw_pcm[i] * (1.0f / 32768.0f);
        }
        fifo_push_frames(v, flt_pcm, fsamp);
    }

    /* Advance if block finished right on superframe / numSamples boundary */
    if (v->q_count > 0) {
        const Ngs2QueuedBlock *qb = &v->queue[v->q_head];
        if (!qb->base || v->blk_cursor >= qb->block.dataSize ||
            (v->blk_out_limit > 0 && v->blk_out_count >= v->blk_out_limit)) {
            advance_front_block(v);
        }
    }
    return 1;
}

static int decode_pcm16_unit(Ngs2Voice *v) {
    uint32_t ch = v->src_ch;
    uint32_t stride = 2u * ch;
    while (v->q_count > 0) {
        const Ngs2QueuedBlock *qb = &v->queue[v->q_head];
        if (!qb->base || v->blk_cursor + stride > qb->block.dataSize ||
            (v->blk_out_limit > 0 && v->blk_out_count >= v->blk_out_limit)) {
            if (!advance_front_block(v)) return 0;
            continue;
        }
        uint32_t rem_frames = (qb->block.dataSize - v->blk_cursor) / stride;
        uint32_t want = rem_frames < 256u ? rem_frames : 256u;
        const uint8_t *src = qb->base + qb->block.dataOffset + v->blk_cursor;
        float flt_pcm[256 * NGS2_MAX_CHANNELS];
        for (uint32_t i = 0; i < want * ch; ++i) {
            int16_t s16;
            memcpy(&s16, src + i * 2u, 2u);
            flt_pcm[i] = (float)s16 * (1.0f / 32768.0f);
        }
        v->blk_cursor += want * stride;
        update_cur_addr(v);
        fifo_push_frames(v, flt_pcm, want);
        if (v->blk_cursor + stride > qb->block.dataSize ||
            (v->blk_out_limit > 0 && v->blk_out_count >= v->blk_out_limit)) {
            advance_front_block(v);
        }
        return 1;
    }
    return 0;
}

static int decode_vag_unit(Ngs2Voice *v) {
    static const int32_t kF0[5] = { 0, 60, 115, 98, 122 };
    static const int32_t kF1[5] = { 0, 0, -52, -55, -60 };
    uint32_t ch = v->src_ch;
    uint32_t stride = 16u * ch;

    while (v->q_count > 0) {
        const Ngs2QueuedBlock *qb = &v->queue[v->q_head];
        if (!qb->base || v->blk_cursor + stride > qb->block.dataSize ||
            (v->blk_out_limit > 0 && v->blk_out_count >= v->blk_out_limit)) {
            if (!advance_front_block(v)) return 0;
            continue;
        }
        const uint8_t *src = qb->base + qb->block.dataOffset + v->blk_cursor;
        float flt_pcm[28 * NGS2_MAX_CHANNELS];
        for (uint32_t c = 0; c < ch; ++c) {
            const uint8_t *f = src + (size_t)c * 16u;
            int shift = (int)(f[0] & 0x0Fu);
            if (shift > 12) shift = 9;
            int filter = (int)((f[0] >> 4) & 0x0Fu);
            if (filter > 4) filter = 0;
            int32_t f0 = kF0[filter], f1 = kF1[filter];
            int32_t s1 = v->vag_s1[c], s2 = v->vag_s2[c];

            for (uint32_t b = 0; b < 14u; ++b) {
                uint8_t byte_val = f[2u + b];
                uint8_t nibs[2] = { (uint8_t)(byte_val & 0x0Fu), (uint8_t)((byte_val >> 4) & 0x0Fu) };
                for (uint32_t n = 0; n < 2u; ++n) {
                    int16_t raw = (int16_t)((uint16_t)nibs[n] << 12);
                    int32_t sample = (raw >> shift) + ((s1 * f0 + s2 * f1 + 32) >> 6);
                    if (sample > 32767) sample = 32767;
                    if (sample < -32768) sample = -32768;
                    s2 = s1;
                    s1 = sample;
                    uint32_t out_f = b * 2u + n;
                    flt_pcm[out_f * ch + c] = (float)sample * (1.0f / 32768.0f);
                }
            }
            v->vag_s1[c] = s1;
            v->vag_s2[c] = s2;
        }
        v->blk_cursor += stride;
        update_cur_addr(v);
        fifo_push_frames(v, flt_pcm, 28u);
        if (v->blk_cursor + stride > qb->block.dataSize ||
            (v->blk_out_limit > 0 && v->blk_out_count >= v->blk_out_limit)) {
            advance_front_block(v);
        }
        return 1;
    }
    return 0;
}

static int decode_one_unit(Ngs2Voice *v) {
    if (v->q_count == 0) return 0;
    if (v->format.type == NGS2_WAVEFORM_ATRAC9) return decode_at9_unit(v);
    if (v->format.type == NGS2_WAVEFORM_PCM_I16L) return decode_pcm16_unit(v);
    if (v->format.type == NGS2_WAVEFORM_VAG) return decode_vag_unit(v);
    return 0;
}

/* Lazily pull N frames at 48000 Hz into interleaved float[N * v->src_ch]. */
static void sampler_pull(Ngs2Voice *v, uint32_t N, float *out) {
    uint32_t ch = v->src_ch ? v->src_ch : 1u;
    if (ch > NGS2_MAX_CHANNELS) ch = NGS2_MAX_CHANNELS;
    memset(out, 0, (size_t)N * ch * sizeof(float));

    if (!v->has_format || !v->pcm_fifo) return;
    uint32_t rate = v->sample_rate ? v->sample_rate : 48000u;
    double step = (double)v->pitch * (double)rate / 48000.0;
    if (step <= 0.0) step = 1.0;

    int decode_stalled = 0;
    for (uint32_t k = 0; k < N; ++k) {
        while (v->fifo_count < 2u && !decode_stalled && v->q_count > 0) {
            if (!decode_one_unit(v)) {
                decode_stalled = 1;
                break;
            }
        }
        if (v->fifo_count == 0) {
            /* Stream/FIFO truly empty */
            if (v->q_count == 0) {
                if (v->at9_carry_len > 0) {
                    /* Waiting briefly in case next block finishes a split superframe */
                    if (++v->at9_wait_ticks < 64u) {
                        break;
                    }
                    v->at9_carry_len = 0;
                }
                if (v->ever_had_block) {
                    v->flags = NGS2_VOICE_STATE_INUSE | NGS2_VOICE_STATE_EMPTY;
                }
            }
            break;
        }
        v->at9_wait_ticks = 0;

        float t = (float)v->resample_frac;
        const float *s0 = v->pcm_fifo + (size_t)v->fifo_head * ch;
        const float *s1 = (v->fifo_count >= 2u) ? (s0 + ch) : s0;
        float *dst = out + (size_t)k * ch;
        for (uint32_t c = 0; c < ch; ++c) {
            dst[c] = s0[c] + (s1[c] - s0[c]) * t;
        }

        v->resample_frac += step;
        uint32_t adv = (uint32_t)v->resample_frac;
        if (adv > 0) {
            v->resample_frac -= (double)adv;
            if (adv > v->fifo_count) adv = v->fifo_count;
            v->fifo_head += adv;
            v->fifo_count -= adv;
        }
    }
}

/* ---- Routing & Downmix Helpers ---- */
static void sampler_map_to_8ch(const Ngs2Voice *v, const float *in_buf, uint32_t N, float *out8) {
    uint32_t sc = v->src_ch ? v->src_ch : 1u;
    if (sc > NGS2_MAX_CHANNELS) sc = NGS2_MAX_CHANNELS;
    memset(out8, 0, (size_t)N * NGS2_MAX_CHANNELS * sizeof(float));

    if (v->have_matrix) {
        /* Explicit all-zero matrix = intentional silence/fade-out (e.g. Start+R1 skip).
         * Never fall through to default 100% panning when a matrix was explicitly set. */
        if (!v->matrix_nonzero) {
            return;
        }
        if (v->matrix_len > 0 && (v->matrix_len % sc) == 0) {
            uint32_t dst_ch = v->matrix_len / sc;
            if (dst_ch >= 1u && dst_ch <= NGS2_MAX_CHANNELS) {
                for (uint32_t f = 0; f < N; ++f) {
                    const float *in_f = in_buf + (size_t)f * sc;
                    float *out_f = out8 + (size_t)f * NGS2_MAX_CHANNELS;
                    for (uint32_t d = 0; d < dst_ch; ++d) {
                        float sum = 0.0f;
                        const float *row = v->matrix + (size_t)d * sc;
                        for (uint32_t s = 0; s < sc; ++s) {
                            sum += in_f[s] * row[s];
                        }
                        out_f[d] = sum;
                    }
                }
                return;
            }
        }
    }

    /* Default panning fallback when no non-zero matrix is set */
    for (uint32_t f = 0; f < N; ++f) {
        const float *in_f = in_buf + (size_t)f * sc;
        float *out_f = out8 + (size_t)f * NGS2_MAX_CHANNELS;
        if (sc == 1u) {
            float m = in_f[0] * 0.70710678f;
            out_f[0] = m;
            out_f[1] = m;
        } else if (sc == 2u) {
            out_f[0] = in_f[0];
            out_f[1] = in_f[1];
        } else if (sc == 6u || sc == 8u) {
            memcpy(out_f, in_f, (size_t)sc * sizeof(float));
        } else {
            out_f[0] = in_f[0];
            out_f[1] = in_f[1];
        }
    }
}

static void mix_add_8ch(float *dst8, const float *src8, uint32_t N, float gain) {
    uint32_t count = N * NGS2_MAX_CHANNELS;
    if (gain == 1.0f) {
        for (uint32_t i = 0; i < count; ++i) dst8[i] += src8[i];
    } else {
        for (uint32_t i = 0; i < count; ++i) dst8[i] += src8[i] * gain;
    }
}

static void downmix_add_to_out(float *dst, uint32_t dst_ch, const float *src8, uint32_t N) {
    const float k = 0.70710678f;
    for (uint32_t f = 0; f < N; ++f) {
        const float *s = src8 + (size_t)f * NGS2_MAX_CHANNELS;
        float *d = dst + (size_t)f * dst_ch;
        if (dst_ch == 8u) {
            for (uint32_t c = 0; c < 8u; ++c) d[c] += s[c];
        } else if (dst_ch == 2u) {
            d[0] += s[0] + k * (s[2] + s[4] + s[6]);
            d[1] += s[1] + k * (s[2] + s[5] + s[7]);
        } else if (dst_ch == 1u) {
            float l = s[0] + k * (s[2] + s[4] + s[6]);
            float r = s[1] + k * (s[2] + s[5] + s[7]);
            d[0] += 0.5f * (l + r);
        } else if (dst_ch == 6u) {
            for (uint32_t c = 0; c < 6u; ++c) d[c] += s[c];
        } else {
            uint32_t copy_ch = dst_ch < NGS2_MAX_CHANNELS ? dst_ch : NGS2_MAX_CHANNELS;
            for (uint32_t c = 0; c < copy_ch; ++c) d[c] += s[c];
        }
    }
}

static int compute_submix_depth(const Ngs2Voice *v, const Ngs2Voice **visited, int depth) {
    if (!v || v->magic != NGS2_MAGIC_VOICE || depth > 8) return -1;
    if (v->kind == VOICE_KIND_MASTER) return 0;
    for (int i = 0; i < depth; ++i) {
        if (visited[i] == v) return -1; /* Cycle */
    }
    visited[depth] = v;
    int best = -1;
    for (uint32_t p = 0; p < NGS2_MAX_PORTS; ++p) {
        const Ngs2Voice *dst = v->port_dest[p];
        if (!dst || dst->magic != NGS2_MAGIC_VOICE) continue;
        int d = compute_submix_depth(dst, visited, depth + 1);
        if (d >= 0 && (d + 1) > best) {
            best = d + 1;
        }
    }
    return best;
}

/* ---- Exported libSceNgs2 Guest Entry Points ---- */

static ABI int32_t ngs2_system_create_with_allocator(const Ngs2SystemOption *opt,
                                                     const void *alloc, uint64_t *out_handle) {
    (void)alloc;
    if (!out_handle) return NGS2_ERR_INVALID_ARG;
    *out_handle = 0;

    Ngs2System *sys = (Ngs2System *)calloc(1, sizeof(Ngs2System));
    if (!sys) return (int32_t)0x80900004;
    sys->magic = NGS2_MAGIC_SYSTEM;
    sys->sample_rate = (opt && opt->sampleRate) ? opt->sampleRate : 48000u;
    sys->grain_samples = (opt && opt->numGrainSamples) ? opt->numGrainSamples : 256u;
    sys->render_scratch = (float *)calloc((size_t)NGS2_MAX_RENDER_BUFS * NGS2_MAX_FRAMES * NGS2_MAX_CHANNELS, sizeof(float));
    sys->voice_tmp = (float *)calloc((size_t)NGS2_MAX_FRAMES * NGS2_MAX_CHANNELS, sizeof(float));
    sys->sampler_tmp = (float *)calloc((size_t)NGS2_MAX_FRAMES * NGS2_MAX_CHANNELS, sizeof(float));
    if (!sys->render_scratch || !sys->voice_tmp || !sys->sampler_tmp) {
        free(sys->render_scratch);
        free(sys->voice_tmp);
        free(sys->sampler_tmp);
        free(sys);
        return (int32_t)0x80900004;
    }

    if (ngs2_trace_on()) {
        fprintf(stderr, "[ngs2] SystemCreate rate=%u grain=%u maxGrain=%u -> %p\n",
                sys->sample_rate, sys->grain_samples, opt ? opt->maxGrainSamples : 0u, (void *)sys);
        fflush(stderr);
    }
    *out_handle = (uint64_t)(uintptr_t)sys;
    return NGS2_OK;
}

static ABI int32_t ngs2_system_destroy(uint64_t sys_handle, void *out_info) {
    (void)out_info;
    pthread_mutex_lock(&g_ngs2_lock);
    Ngs2System *sys = as_system(sys_handle);
    if (!sys) {
        trace_bad_handle("SystemDestroy", sys_handle);
        pthread_mutex_unlock(&g_ngs2_lock);
        return NGS2_ERR_INVALID_HANDLE;
    }
    for (uint32_t i = 0; i < sys->num_racks; ++i) {
        rack_free_internal(sys->racks[i]);
    }
    free(sys->racks);
    free(sys->render_scratch);
    free(sys->voice_tmp);
    free(sys->sampler_tmp);
    sys->magic = 0;
    free(sys);
    pthread_mutex_unlock(&g_ngs2_lock);
    return NGS2_OK;
}

static ABI int32_t ngs2_rack_create_with_allocator(uint64_t sys_handle, uint32_t rack_id,
                                                   const void *opt, const void *alloc, uint64_t *out_handle) {
    (void)opt;
    (void)alloc;
    if (!out_handle) return NGS2_ERR_INVALID_ARG;
    *out_handle = 0;

    pthread_mutex_lock(&g_ngs2_lock);
    Ngs2System *sys = as_system(sys_handle);
    if (!sys) {
        trace_bad_handle("RackCreate", sys_handle);
        pthread_mutex_unlock(&g_ngs2_lock);
        return NGS2_ERR_INVALID_HANDLE;
    }
    Ngs2Rack *rk = (Ngs2Rack *)calloc(1, sizeof(Ngs2Rack));
    if (!rk) {
        pthread_mutex_unlock(&g_ngs2_lock);
        return (int32_t)0x80900004;
    }
    rk->magic = NGS2_MAGIC_RACK;
    rk->system = sys;
    rk->rack_id = rack_id;

    if (sys->num_racks == sys->cap_racks) {
        uint32_t ncap = sys->cap_racks ? sys->cap_racks * 2u : 16u;
        Ngs2Rack **nr = (Ngs2Rack **)realloc(sys->racks, (size_t)ncap * sizeof(Ngs2Rack *));
        if (!nr) {
            free(rk);
            pthread_mutex_unlock(&g_ngs2_lock);
            return (int32_t)0x80900004;
        }
        sys->racks = nr;
        sys->cap_racks = ncap;
    }
    sys->racks[sys->num_racks++] = rk;

    if (ngs2_trace_on()) {
        fprintf(stderr, "[ngs2] RackCreate rackId=0x%x -> %p\n", rack_id, (void *)rk);
        fflush(stderr);
    }
    *out_handle = (uint64_t)(uintptr_t)rk;
    pthread_mutex_unlock(&g_ngs2_lock);
    return NGS2_OK;
}

static ABI int32_t ngs2_rack_destroy(uint64_t rack_handle, void *out_info) {
    (void)out_info;
    pthread_mutex_lock(&g_ngs2_lock);
    Ngs2Rack *rk = as_rack(rack_handle);
    if (!rk) {
        trace_bad_handle("RackDestroy", rack_handle);
        pthread_mutex_unlock(&g_ngs2_lock);
        return NGS2_ERR_INVALID_HANDLE;
    }
    Ngs2System *sys = rk->system;
    rack_clear_refs_to(sys, rk);
    if (sys) {
        for (uint32_t i = 0; i < sys->num_racks; ++i) {
            if (sys->racks[i] == rk) {
                sys->racks[i] = sys->racks[sys->num_racks - 1u];
                --sys->num_racks;
                break;
            }
        }
    }
    rack_free_internal(rk);
    pthread_mutex_unlock(&g_ngs2_lock);
    return NGS2_OK;
}

static ABI int32_t ngs2_rack_get_voice_handle(uint64_t rack_handle, uint32_t idx, uint64_t *out_handle) {
    if (!out_handle) return NGS2_ERR_INVALID_ARG;
    *out_handle = 0;

    pthread_mutex_lock(&g_ngs2_lock);
    Ngs2Rack *rk = as_rack(rack_handle);
    if (!rk) {
        trace_bad_handle("RackGetVoiceHandle", rack_handle);
        pthread_mutex_unlock(&g_ngs2_lock);
        return NGS2_ERR_INVALID_HANDLE;
    }
    if (idx >= NGS2_MAX_RACK_VOICES) {
        pthread_mutex_unlock(&g_ngs2_lock);
        return NGS2_ERR_INVALID_HANDLE;
    }
    if (!rk->voices[idx]) {
        Ngs2Voice *v = (Ngs2Voice *)calloc(1, sizeof(Ngs2Voice));
        if (!v) {
            pthread_mutex_unlock(&g_ngs2_lock);
            return (int32_t)0x80900004;
        }
        v->magic = NGS2_MAGIC_VOICE;
        v->rack = rk;
        v->output_id = -1;
        v->pitch = 1.0f;
        v->flags = NGS2_VOICE_STATE_INUSE;
        if (rk->rack_id == NGS2_RACK_ID_CUSTOM_SAMPLER) {
            v->kind = VOICE_KIND_SAMPLER;
            v->port_vol[0] = 1.0f;
            v->port_vol[1] = 0.0f;
            v->port_vol[2] = 0.0f;
            v->port_vol[3] = 0.0f;
            v->pcm_fifo = (float *)calloc((size_t)NGS2_FIFO_FRAMES_CAP * NGS2_MAX_CHANNELS, sizeof(float));
        } else if (rk->rack_id == NGS2_RACK_ID_MASTERING) {
            v->kind = VOICE_KIND_MASTER;
            for (uint32_t p = 0; p < NGS2_MAX_PORTS; ++p) v->port_vol[p] = 1.0f;
            v->acc = (float *)calloc((size_t)NGS2_MAX_FRAMES * NGS2_MAX_CHANNELS, sizeof(float));
        } else {
            v->kind = VOICE_KIND_SUBMIX;
            for (uint32_t p = 0; p < NGS2_MAX_PORTS; ++p) v->port_vol[p] = 1.0f;
            v->acc = (float *)calloc((size_t)NGS2_MAX_FRAMES * NGS2_MAX_CHANNELS, sizeof(float));
        }
        rk->voices[idx] = v;
        if (idx > rk->max_voice_idx) rk->max_voice_idx = idx;
    }
    *out_handle = (uint64_t)(uintptr_t)rk->voices[idx];
    pthread_mutex_unlock(&g_ngs2_lock);
    return NGS2_OK;
}

static ABI int32_t ngs2_voice_control(uint64_t voice_handle, const Ngs2VoiceParamHeader *param) {
    if (!param) return NGS2_ERR_INVALID_ARG;

    pthread_mutex_lock(&g_ngs2_lock);
    Ngs2Voice *v = as_voice(voice_handle);
    if (!v) {
        trace_bad_handle("VoiceControl", voice_handle);
        pthread_mutex_unlock(&g_ngs2_lock);
        return NGS2_ERR_INVALID_HANDLE;
    }

    const uint8_t *ptr = (const uint8_t *)param;
    for (int hop = 0; hop < 32 && ptr != NULL; ++hop) {
        const Ngs2VoiceParamHeader *hdr = (const Ngs2VoiceParamHeader *)ptr;
        trace_param_once(hdr->id, hdr->size);

        switch (hdr->id) {
        case NGS2_PARAM_SAMPLER_SETUP: {
            if (hdr->size >= sizeof(Ngs2SamplerSetupParam) && v->kind == VOICE_KIND_SAMPLER) {
                const Ngs2SamplerSetupParam *sp = (const Ngs2SamplerSetupParam *)ptr;
                v->format = sp->format;
                v->has_format = 1;
                v->src_ch = (sp->format.numChannels >= 1u && sp->format.numChannels <= NGS2_MAX_CHANNELS)
                                ? sp->format.numChannels
                                : 1u;
                v->sample_rate = sp->format.sampleRate ? sp->format.sampleRate : 48000u;
                v->pitch = 1.0f;
                v->have_matrix = 0;
                v->matrix_nonzero = 0;
                v->matrix_len = 0;
                v->ever_had_block = 0;
                v->num_decoded_samples = 0;
                sampler_clear_queue(v);
                int dec_ok = sampler_reset_decoder(v);
                v->flags = dec_ok ? NGS2_VOICE_STATE_INUSE : (NGS2_VOICE_STATE_INUSE | NGS2_VOICE_STATE_ERROR);
                if (ngs2_trace_on()) {
                    uint8_t raw[4];
                    memcpy(raw, &sp->format.configData, 4);
                    fprintf(stderr,
                            "[ngs2] SamplerSetup voice=%p type=0x%x ch=%u rate=%u cfg=[%02x %02x %02x %02x] dec=%d sf=%d nfr=%d fs=%d\n",
                            (void *)v, sp->format.type, sp->format.numChannels, sp->format.sampleRate,
                            raw[0], raw[1], raw[2], raw[3], dec_ok,
                            v->at9_ready ? v->at9_info.superframeSize : 0,
                            v->at9_ready ? v->at9_info.framesInSuperframe : 0,
                            v->at9_ready ? v->at9_info.frameSamples : 0);
                    fflush(stderr);
                }
            }
            break;
        }
        case NGS2_PARAM_SAMPLER_ADD_BLOCKS: {
            if (hdr->size >= sizeof(Ngs2SamplerAddBlocksParam) && v->kind == VOICE_KIND_SAMPLER) {
                const Ngs2SamplerAddBlocksParam *ap = (const Ngs2SamplerAddBlocksParam *)ptr;
                if (ngs2_trace_on() && g_trace_addblk_count < 16u) {
                    ++g_trace_addblk_count;
                    fprintf(stderr, "[ngs2] AddBlocks#%u voice=%p flags=0x%x numBlocks=%u q_before=%u\n",
                            g_trace_addblk_count, (void *)v, ap->flags, ap->numBlocks, v->q_count);
                    fflush(stderr);
                }
                if (ap->numBlocks > 0 && ap->blocks) {
                    uint32_t was_empty = (v->q_count == 0);
                    for (uint32_t b = 0; b < ap->numBlocks; ++b) {
                        if (v->q_count >= NGS2_BLOCK_QUEUE_CAP) {
                            if (ngs2_trace_on()) {
                                fprintf(stderr, "[ngs2] block queue full on voice=%p, dropping block\n", (void *)v);
                                fflush(stderr);
                            }
                            break;
                        }
                        uint32_t slot = (v->q_head + v->q_count) % NGS2_BLOCK_QUEUE_CAP;
                        v->queue[slot].block = ap->blocks[b];
                        v->queue[slot].base = (const uint8_t *)ap->data;
                        ++v->q_count;
                        v->ever_had_block = 1;
                    }
                    if (was_empty && v->q_count > 0) {
                        init_front_block_state(v, 0);
                    }
                }
            }
            break;
        }
        case NGS2_PARAM_SAMPLER_SET_PITCH: {
            if (hdr->size >= sizeof(Ngs2SamplerPitchParam)) {
                const Ngs2SamplerPitchParam *pp = (const Ngs2SamplerPitchParam *)ptr;
                float r = pp->pitch;
                if (!isfinite(r) || r < 0.01f) r = 0.01f;
                if (r > 8.0f) r = 8.0f;
                v->pitch = r;
            }
            break;
        }
        case NGS2_PARAM_SET_MATRIX_LEVELS: {
            if (hdr->size >= sizeof(Ngs2VoiceMatrixLevelsParam)) {
                const Ngs2VoiceMatrixLevelsParam *mp = (const Ngs2VoiceMatrixLevelsParam *)ptr;
                if (mp->numLevels > 0 && mp->levels) {
                    uint32_t n = mp->numLevels < 64u ? mp->numLevels : 64u;
                    int nz = 0;
                    for (uint32_t i = 0; i < n; ++i) {
                        float val = mp->levels[i];
                        if (!isfinite(val)) val = 0.0f;
                        else if (val > 8.0f) val = 8.0f;
                        else if (val < -8.0f) val = -8.0f;
                        v->matrix[i] = val;
                        if (val != 0.0f) nz = 1;
                    }
                    v->matrix_len = n;
                    v->have_matrix = 1;
                    v->matrix_nonzero = nz;
                    if (ngs2_trace_on() && g_trace_matrix_count < 8u) {
                        ++g_trace_matrix_count;
                        fprintf(stderr, "[ngs2] Matrix#%u voice=%p id=%u num=%u:",
                                g_trace_matrix_count, (void *)v, mp->matrixId, mp->numLevels);
                        uint32_t lim = n < 16u ? n : 16u;
                        for (uint32_t i = 0; i < lim; ++i) {
                            fprintf(stderr, " %.3f", v->matrix[i]);
                        }
                        fprintf(stderr, "\n");
                        fflush(stderr);
                    }
                }
            }
            break;
        }
        case NGS2_PARAM_SET_PORT_VOLUME: {
            if (hdr->size >= sizeof(Ngs2VoicePortVolumeParam)) {
                const Ngs2VoicePortVolumeParam *vp = (const Ngs2VoicePortVolumeParam *)ptr;
                if (vp->port < NGS2_MAX_PORTS) {
                    float vol = isfinite(vp->volume) ? vp->volume : 0.0f;
                    if (vol > 8.0f) vol = 8.0f;
                    else if (vol < -8.0f) vol = -8.0f;
                    v->port_vol[vp->port] = vol;
                }
            }
            break;
        }
        case NGS2_PARAM_PATCH: {
            if (hdr->size >= sizeof(Ngs2VoicePatchParam)) {
                const Ngs2VoicePatchParam *pp = (const Ngs2VoicePatchParam *)ptr;
                if (pp->outPort < NGS2_MAX_PORTS) {
                    Ngs2Voice *dst = pp->destVoiceHandle ? as_voice(pp->destVoiceHandle) : NULL;
                    v->port_dest[pp->outPort] = dst;
                }
            }
            break;
        }
        case NGS2_PARAM_KICK_EVENT: {
            if (hdr->size >= sizeof(Ngs2VoiceEventParam)) {
                const Ngs2VoiceEventParam *ep = (const Ngs2VoiceEventParam *)ptr;
                switch (ep->event) {
                case NGS2_VOICE_EVENT_PLAY:
                    v->declick_rem = 0;
                    memset(v->last_out8, 0, sizeof(v->last_out8));
                    if (v->kind == VOICE_KIND_SAMPLER) {
                        if (v->has_format) {
                            v->flags = NGS2_VOICE_STATE_INUSE | NGS2_VOICE_STATE_PLAYING;
                        }
                    } else {
                        v->flags = NGS2_VOICE_STATE_INUSE | NGS2_VOICE_STATE_PLAYING;
                    }
                    break;
                case NGS2_VOICE_EVENT_STOP:
                case NGS2_VOICE_EVENT_STOP_IMM:
                    if (v->kind == VOICE_KIND_SAMPLER) {
                        if (v->flags & NGS2_VOICE_STATE_PLAYING) {
                            for (uint32_t c = 0; c < NGS2_MAX_CHANNELS; ++c) {
                                if (fabsf(v->last_out8[c]) > 1e-4f) { v->declick_rem = 128u; break; }
                            }
                        }
                        sampler_clear_queue(v);
                        sampler_reset_decoder(v);
                        v->flags = NGS2_VOICE_STATE_INUSE | NGS2_VOICE_STATE_EMPTY;
                    }
                    break;
                case NGS2_VOICE_EVENT_KILL:
                    if (v->kind == VOICE_KIND_SAMPLER) {
                        if (v->flags & NGS2_VOICE_STATE_PLAYING) {
                            for (uint32_t c = 0; c < NGS2_MAX_CHANNELS; ++c) {
                                if (fabsf(v->last_out8[c]) > 1e-4f) { v->declick_rem = 128u; break; }
                            }
                        }
                        sampler_clear_queue(v);
                        sampler_reset_decoder(v);
                    }
                    v->flags = 0;
                    break;
                case NGS2_VOICE_EVENT_PAUSE:
                    v->flags |= NGS2_VOICE_STATE_PAUSED;
                    break;
                case NGS2_VOICE_EVENT_RESUME:
                    v->flags &= ~NGS2_VOICE_STATE_PAUSED;
                    break;
                default:
                    break;
                }
            }
            break;
        }
        case NGS2_PARAM_MASTERING_SET_OUTPUT: {
            if (hdr->size >= sizeof(Ngs2MasteringOutputParam)) {
                const Ngs2MasteringOutputParam *op = (const Ngs2MasteringOutputParam *)ptr;
                v->output_id = op->outputId;
                if (ngs2_trace_on()) {
                    fprintf(stderr, "[ngs2] MasteringOutput voice=%p outputId=%d\n", (void *)v, v->output_id);
                    fflush(stderr);
                }
            }
            break;
        }
        default:
            /* Accept and ignore DSP / filter / compressor / setup metadata params */
            break;
        }

        if (hdr->next == 0) break;
        ptr += hdr->next;
    }

    pthread_mutex_unlock(&g_ngs2_lock);
    return NGS2_OK;
}

static ABI int32_t ngs2_voice_get_state_flags(uint64_t voice_handle, uint32_t *out_flags) {
    if (!out_flags) return NGS2_ERR_INVALID_ARG;
    pthread_mutex_lock(&g_ngs2_lock);
    Ngs2Voice *v = as_voice(voice_handle);
    if (!v) {
        *out_flags = 0;
        trace_bad_handle("VoiceGetStateFlags", voice_handle);
        pthread_mutex_unlock(&g_ngs2_lock);
        return NGS2_ERR_INVALID_HANDLE;
    }
    *out_flags = v->flags;
    pthread_mutex_unlock(&g_ngs2_lock);
    return NGS2_OK;
}

static ABI int32_t ngs2_voice_get_state(uint64_t voice_handle, void *state, uint64_t size) {
    if (!state || size == 0) return NGS2_ERR_INVALID_ARG;
    pthread_mutex_lock(&g_ngs2_lock);
    Ngs2Voice *v = as_voice(voice_handle);
    if (!v) {
        trace_bad_handle("VoiceGetState", voice_handle);
        pthread_mutex_unlock(&g_ngs2_lock);
        return NGS2_ERR_INVALID_HANDLE;
    }

    size_t zero_len = size < 0x400u ? (size_t)size : 0x400u;
    memset(state, 0, zero_len);

    uint8_t *p = (uint8_t *)state;
    if (size >= 4u) {
        memcpy(p + 0x00, &v->flags, sizeof(uint32_t));
    }
    if (size >= 0x18u) {
        const void *addr = v->cur_addr;
        uint64_t decoded = v->num_decoded_samples;
        memcpy(p + 0x08, &addr, sizeof(const void *));
        memcpy(p + 0x10, &decoded, sizeof(uint64_t));
    }
    if (size >= 0x64u) {
        float lvl = (v->kind == VOICE_KIND_SAMPLER &&
                     (v->flags & NGS2_VOICE_STATE_PLAYING) &&
                     !(v->flags & NGS2_VOICE_STATE_PAUSED)) ? 1.0f : 0.0f;
        memcpy(p + 0x60, &lvl, sizeof(float));
    }

    pthread_mutex_unlock(&g_ngs2_lock);
    return NGS2_OK;
}

static ABI int32_t ngs2_get_waveform_frame_info(const Ngs2WaveformFormat *fmt,
                                                uint32_t *out_frame_size,
                                                uint32_t *out_num_frame_samples,
                                                uint32_t *out_units_per_frame,
                                                uint32_t *out_num_delay_samples) {
    uint32_t frame_sz = 1u;
    uint32_t frame_samp = 1u;
    uint32_t units = 1u;
    uint32_t delay = 0u;

    if (fmt) {
        uint32_t ch = (fmt->numChannels >= 1u && fmt->numChannels <= NGS2_MAX_CHANNELS) ? fmt->numChannels : 1u;
        if (fmt->type == NGS2_WAVEFORM_ATRAC9) {
            uint8_t cfg[4];
            if (fix_at9_config(fmt->configData, cfg)) {
                void *h = Atrac9GetHandle();
                if (h) {
                    Atrac9CodecInfo info;
                    if (Atrac9InitDecoder(h, cfg) == 0 && Atrac9GetCodecInfo(h, &info) == 0 &&
                        info.superframeSize > 0 && info.frameSamples > 0 && info.framesInSuperframe > 0) {
                        frame_sz = (uint32_t)info.superframeSize;
                        frame_samp = (uint32_t)info.frameSamples * (uint32_t)info.framesInSuperframe;
                        units = (uint32_t)info.framesInSuperframe;
                    }
                    Atrac9ReleaseHandle(h);
                }
            }
        } else if (fmt->type == NGS2_WAVEFORM_PCM_I16L) {
            frame_sz = 2u * ch;
            frame_samp = 1u;
            units = 1u;
        } else if (fmt->type == NGS2_WAVEFORM_VAG) {
            frame_sz = 16u * ch;
            frame_samp = 28u;
            units = 1u;
        } else if (fmt->type == NGS2_WAVEFORM_PCM_F32L) {
            frame_sz = 4u * ch;
            frame_samp = 1u;
            units = 1u;
        }
    }

    if (frame_sz == 0u) frame_sz = 1u;
    if (frame_samp == 0u) frame_samp = 1u;
    if (units == 0u) units = 1u;

    if (out_frame_size) *out_frame_size = frame_sz;
    if (out_num_frame_samples) *out_num_frame_samples = frame_samp;
    if (out_units_per_frame) *out_units_per_frame = units;
    if (out_num_delay_samples) *out_num_delay_samples = delay;
    return NGS2_OK;
}

static ABI int32_t ngs2_system_render(uint64_t sys_handle, Ngs2RenderBufferInfo *bufs, uint32_t count) {
    if (!bufs) return NGS2_ERR_INVALID_ARG;

    pthread_mutex_lock(&g_ngs2_lock);
    Ngs2System *sys = as_system(sys_handle);
    if (!sys) {
        trace_bad_handle("SystemRender", sys_handle);
        pthread_mutex_unlock(&g_ngs2_lock);
        return NGS2_ERR_INVALID_HANDLE;
    }

    int      valid[NGS2_MAX_RENDER_BUFS];
    uint32_t buf_frames[NGS2_MAX_RENDER_BUFS];
    uint32_t buf_ch[NGS2_MAX_RENDER_BUFS];
    int      first_valid = -1;
    uint32_t valid_seen = 0;
    uint32_t max_frames = 0;

    for (uint32_t i = 0; i < NGS2_MAX_RENDER_BUFS; ++i) {
        valid[i] = 0;
        buf_frames[i] = 0;
        buf_ch[i] = 0;
        if (valid_seen >= count) continue;
        if (!bufs[i].buffer || bufs[i].bufferSize < 4u || bufs[i].numChannels == 0u) continue;
        uint32_t ch = bufs[i].numChannels <= NGS2_MAX_CHANNELS ? bufs[i].numChannels : NGS2_MAX_CHANNELS;
        uint32_t nf = (uint32_t)(bufs[i].bufferSize / (uint64_t)(4u * ch));
        if (nf == 0u) continue;
        valid[i] = 1;
        buf_frames[i] = nf;
        buf_ch[i] = ch;
        if (first_valid < 0) first_valid = (int)i;
        uint32_t capped = nf <= NGS2_MAX_FRAMES ? nf : NGS2_MAX_FRAMES;
        if (capped > max_frames) max_frames = capped;
        ++valid_seen;
    }

    uint32_t N = max_frames;
    if (N == 0u) {
        pthread_mutex_unlock(&g_ngs2_lock);
        return NGS2_OK;
    }

    /* Zero render scratches for valid buffers & accumulation buffers of SUBMIX/MASTER */
    for (uint32_t i = 0; i < NGS2_MAX_RENDER_BUFS; ++i) {
        if (valid[i]) {
            memset(sys->render_scratch + (size_t)i * NGS2_MAX_FRAMES * NGS2_MAX_CHANNELS,
                   0, (size_t)N * buf_ch[i] * sizeof(float));
        }
    }
    for (uint32_t r = 0; r < sys->num_racks; ++r) {
        Ngs2Rack *rk = sys->racks[r];
        if (!rk) continue;
        for (uint32_t vi = 0; vi <= rk->max_voice_idx && vi < NGS2_MAX_RACK_VOICES; ++vi) {
            Ngs2Voice *v = rk->voices[vi];
            if (v && (v->kind == VOICE_KIND_SUBMIX || v->kind == VOICE_KIND_MASTER) && v->acc) {
                memset(v->acc, 0, (size_t)N * NGS2_MAX_CHANNELS * sizeof(float));
            }
        }
    }

    uint32_t playing_at9 = 0, playing_pcm = 0, playing_vag = 0, master_cnt = 0;
    float *sampler_src = sys->sampler_tmp;

    /* 1. Pull & route all playing SAMPLER voices into their target SUBMIX/MASTER acc */
    for (uint32_t r = 0; r < sys->num_racks; ++r) {
        Ngs2Rack *rk = sys->racks[r];
        if (!rk || rk->rack_id != NGS2_RACK_ID_CUSTOM_SAMPLER) continue;
        for (uint32_t vi = 0; vi <= rk->max_voice_idx && vi < NGS2_MAX_RACK_VOICES; ++vi) {
            Ngs2Voice *v = rk->voices[vi];
            if (!v || v->kind != VOICE_KIND_SAMPLER) continue;
            const int active = (v->flags & NGS2_VOICE_STATE_PLAYING) && !(v->flags & NGS2_VOICE_STATE_PAUSED);
            if (!active) {
                if (v->declick_rem == 0u) continue;
                memset(sys->voice_tmp, 0, (size_t)N * NGS2_MAX_CHANNELS * sizeof(float));
                uint32_t steps = v->declick_rem < N ? v->declick_rem : N;
                float inv = 1.0f / (float)v->declick_rem;
                for (uint32_t f = 0; f < steps; ++f) {
                    float g = (float)(v->declick_rem - 1u - f) * inv;
                    float *out_f = sys->voice_tmp + (size_t)f * NGS2_MAX_CHANNELS;
                    for (uint32_t c = 0; c < NGS2_MAX_CHANNELS; ++c) out_f[c] = v->last_out8[c] * g;
                }
                v->declick_rem -= steps;
                if (v->declick_rem == 0u) {
                    memset(v->last_out8, 0, sizeof(v->last_out8));
                } else {
                    float rem_scale = (float)v->declick_rem * inv;
                    for (uint32_t c = 0; c < NGS2_MAX_CHANNELS; ++c) v->last_out8[c] *= rem_scale;
                }
                for (uint32_t p = 0; p < NGS2_MAX_PORTS; ++p) {
                    Ngs2Voice *dst = v->port_dest[p];
                    float pv = v->port_vol[p];
                    if (dst && dst->magic == NGS2_MAGIC_VOICE && dst->acc && pv != 0.0f) {
                        mix_add_8ch(dst->acc, sys->voice_tmp, N, pv);
                    }
                }
                continue;
            }

            if (v->format.type == NGS2_WAVEFORM_ATRAC9) ++playing_at9;
            else if (v->format.type == NGS2_WAVEFORM_PCM_I16L) ++playing_pcm;
            else if (v->format.type == NGS2_WAVEFORM_VAG) ++playing_vag;

            sampler_pull(v, N, sampler_src);
            sampler_map_to_8ch(v, sampler_src, N, sys->voice_tmp);
            v->declick_rem = 0u;
            if (N > 0u) {
                const float *last_f = sys->voice_tmp + (size_t)(N - 1u) * NGS2_MAX_CHANNELS;
                for (uint32_t c = 0; c < NGS2_MAX_CHANNELS; ++c) {
                    float s = last_f[c];
                    v->last_out8[c] = isfinite(s) ? (s > 1.0f ? 1.0f : s < -1.0f ? -1.0f : s) : 0.0f;
                }
            }

            for (uint32_t p = 0; p < NGS2_MAX_PORTS; ++p) {
                Ngs2Voice *dst = v->port_dest[p];
                float pv = v->port_vol[p];
                if (dst && dst->magic == NGS2_MAGIC_VOICE && dst->acc && pv != 0.0f) {
                    mix_add_8ch(dst->acc, sys->voice_tmp, N, pv);
                }
            }
        }
    }

    /* 2. Propagate SUBMIX -> SUBMIX / MASTER in decreasing depth order */
    for (int target_depth = 8; target_depth >= 1; --target_depth) {
        for (uint32_t r = 0; r < sys->num_racks; ++r) {
            Ngs2Rack *rk = sys->racks[r];
            if (!rk) continue;
            for (uint32_t vi = 0; vi <= rk->max_voice_idx && vi < NGS2_MAX_RACK_VOICES; ++vi) {
                Ngs2Voice *v = rk->voices[vi];
                if (!v || v->kind != VOICE_KIND_SUBMIX || !v->acc) continue;
                if (!(v->flags & NGS2_VOICE_STATE_PLAYING) || (v->flags & NGS2_VOICE_STATE_PAUSED)) continue;
                const Ngs2Voice *visited[9];
                if (compute_submix_depth(v, visited, 0) != target_depth) continue;
                for (uint32_t p = 0; p < NGS2_MAX_PORTS; ++p) {
                    Ngs2Voice *dst = v->port_dest[p];
                    float pv = v->port_vol[p];
                    if (dst && dst->magic == NGS2_MAGIC_VOICE && dst->acc && pv != 0.0f) {
                        mix_add_8ch(dst->acc, v->acc, N, pv);
                    }
                }
            }
        }
    }

    /* 3. Route MASTER voices into target render scratches */
    for (uint32_t r = 0; r < sys->num_racks; ++r) {
        Ngs2Rack *rk = sys->racks[r];
        if (!rk || rk->rack_id != NGS2_RACK_ID_MASTERING) continue;
        for (uint32_t vi = 0; vi <= rk->max_voice_idx && vi < NGS2_MAX_RACK_VOICES; ++vi) {
            Ngs2Voice *m = rk->voices[vi];
            if (!m || m->kind != VOICE_KIND_MASTER || !m->acc) continue;
            if (!(m->flags & NGS2_VOICE_STATE_PLAYING) || (m->flags & NGS2_VOICE_STATE_PAUSED)) continue;
            ++master_cnt;

            int tgt = -1;
            if (m->output_id >= 0 && m->output_id < (int32_t)NGS2_MAX_RENDER_BUFS && valid[m->output_id]) {
                tgt = m->output_id;
            } else if (m->output_id < 0 && first_valid >= 0) {
                tgt = first_valid;
            }
            if (tgt >= 0) {
                float *dst = sys->render_scratch + (size_t)tgt * NGS2_MAX_FRAMES * NGS2_MAX_CHANNELS;
                downmix_add_to_out(dst, buf_ch[tgt], m->acc, N);
            }
        }
    }

    /* 4. Clamp and write each valid output buffer (and clear beyond N if buf_frames > N) */
    for (uint32_t i = 0; i < NGS2_MAX_RENDER_BUFS; ++i) {
        if (!valid[i]) continue;
        float *out = (float *)bufs[i].buffer;
        const float *src = sys->render_scratch + (size_t)i * NGS2_MAX_FRAMES * NGS2_MAX_CHANNELS;
        uint32_t write_frames = buf_frames[i] < N ? buf_frames[i] : N;
        uint32_t total_floats = write_frames * buf_ch[i];
        for (uint32_t s = 0; s < total_floats; ++s) {
            float x = src[s];
            if (!isfinite(x)) x = 0.0f;
            else if (x > 1.0f) x = 1.0f;
            else if (x < -1.0f) x = -1.0f;
            out[s] = x;
        }
        if (buf_frames[i] > write_frames) {
            memset(out + total_floats, 0,
                   (size_t)(buf_frames[i] - write_frames) * buf_ch[i] * sizeof(float));
        }
    }

    ++sys->render_calls;
    if (ngs2_trace_on() && (sys->render_calls == 1u || (sys->render_calls % 200u) == 0u)) {
        fprintf(stderr, "[ngs2] Render#%llu count=%u valid=%u play(at9=%u,pcm=%u,vag=%u) masters=%u",
                (unsigned long long)sys->render_calls, count, valid_seen,
                playing_at9, playing_pcm, playing_vag, master_cnt);
        for (uint32_t i = 0; i < NGS2_MAX_RENDER_BUFS; ++i) {
            if (!valid[i]) continue;
            const float *out = (const float *)bufs[i].buffer;
            uint32_t nf = buf_frames[i] < N ? buf_frames[i] : N;
            uint32_t tot = nf * buf_ch[i];
            double sum2 = 0.0;
            for (uint32_t s = 0; s < tot; ++s) sum2 += (double)out[s] * (double)out[s];
            double rms = tot ? sqrt(sum2 / (double)tot) : 0.0;
            fprintf(stderr, " buf[%u](ch=%u,f=%u,rms=%.5f)", i, buf_ch[i], buf_frames[i], rms);
        }
        fprintf(stderr, "\n");
        fflush(stderr);
    }

    pthread_mutex_unlock(&g_ngs2_lock);
    return NGS2_OK;
}

uintptr_t runtime_ngs2_resolve(const char *name) {
    if (!name) return 0;
    if (!strcmp(name, "mPYgU4oYpuY#libSceNgs2")) return (uintptr_t)ngs2_system_create_with_allocator;
    if (!strcmp(name, "u-WrYDaJA3k#libSceNgs2")) return (uintptr_t)ngs2_system_destroy;
    if (!strcmp(name, "i0VnXM-C9fc#libSceNgs2")) return (uintptr_t)ngs2_system_render;
    if (!strcmp(name, "U546k6orxQo#libSceNgs2")) return (uintptr_t)ngs2_rack_create_with_allocator;
    if (!strcmp(name, "lCqD7oycmIM#libSceNgs2")) return (uintptr_t)ngs2_rack_destroy;
    if (!strcmp(name, "MwmHz8pAdAo#libSceNgs2")) return (uintptr_t)ngs2_rack_get_voice_handle;
    if (!strcmp(name, "uu94irFOGpA#libSceNgs2")) return (uintptr_t)ngs2_voice_control;
    if (!strcmp(name, "-TOuuAQ-buE#libSceNgs2")) return (uintptr_t)ngs2_voice_get_state;
    if (!strcmp(name, "rEh728kXk3w#libSceNgs2")) return (uintptr_t)ngs2_voice_get_state_flags;
    if (!strcmp(name, "ekGJmmoc8j4#libSceNgs2")) return (uintptr_t)ngs2_get_waveform_frame_info;
    return 0;
}
