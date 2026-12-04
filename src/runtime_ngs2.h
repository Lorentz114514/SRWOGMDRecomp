/* Clean-room libSceNgs2 HLE contract for SRWOGMDRecomp (Sony SCREAM 7.14.6 backend).
 * All NID mappings, struct layouts, command IDs, waveform types, kick events,
 * and state offsets are verified directly against CUSA04712 v1.01 (eboot_v101.elf). */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Rack IDs (sceNgs2RackCreateWithAllocator rackId) ---- */
#define NGS2_RACK_ID_SUBMIXER         0x2000u
#define NGS2_RACK_ID_MASTERING        0x3000u
#define NGS2_RACK_ID_CUSTOM_SAMPLER   0x4001u
#define NGS2_RACK_ID_CUSTOM_SUBMIXER  0x4002u

/* ---- Waveform Types (SceNgs2WaveformFormat.type & RenderBufferInfo.waveformType) ---- */
#define NGS2_WAVEFORM_PCM_I16L        0x12u  /* 16-bit signed little-endian PCM */
#define NGS2_WAVEFORM_PCM_F32L        0x18u  /* 32-bit float little-endian PCM (render output) */
#define NGS2_WAVEFORM_VAG             0x1cu  /* Sony PS-ADPCM (16 bytes -> 28 samples/ch) */
#define NGS2_WAVEFORM_ATRAC9          0x40u  /* Sony ATRAC9 (decoded via LibAtrac9) */

/* ---- Voice State Flags (sceNgs2VoiceGetStateFlags / VoiceState.stateFlags) ---- */
#define NGS2_VOICE_STATE_INUSE        0x00000001u  /* Voice in use (bit 0 = 0 -> SCREAM reclaims) */
#define NGS2_VOICE_STATE_PLAYING      0x00000002u  /* Key-on / playing */
#define NGS2_VOICE_STATE_PAUSED       0x00000004u  /* Paused (checked with mask 0x0c) */
#define NGS2_VOICE_STATE_STOPPED      0x00000008u  /* Stopped / stopping (checked with mask 0x0c) */
#define NGS2_VOICE_STATE_ERROR        0x00000010u  /* Error state */
#define NGS2_VOICE_STATE_EMPTY        0x00000020u  /* Ended / empty (bit 0x20 -> SCREAM reclaims) */

/* ---- Voice Kick Events (id = 0x00000006, u32 at +0x08) ---- */
#define NGS2_VOICE_EVENT_PLAY         0u  /* Key-on / start playback */
#define NGS2_VOICE_EVENT_STOP         1u  /* Graceful stop */
#define NGS2_VOICE_EVENT_STOP_IMM     2u  /* Immediate stop */
#define NGS2_VOICE_EVENT_KILL         3u  /* Hard kill */
#define NGS2_VOICE_EVENT_PAUSE        4u  /* Pause */
#define NGS2_VOICE_EVENT_RESUME       5u  /* Resume */

/* ---- Voice Control Param IDs (Ngs2VoiceParamHeader.id) ---- */
#define NGS2_PARAM_SET_MATRIX_LEVELS      0x00000001u  /* size 0x18 */
#define NGS2_PARAM_SET_PORT_VOLUME        0x00000002u  /* size 0x10 */
#define NGS2_PARAM_SET_PORT_DELAY         0x00000003u  /* size 0x10 */
#define NGS2_PARAM_PATCH                  0x00000005u  /* size 0x18 */
#define NGS2_PARAM_KICK_EVENT             0x00000006u  /* size 0x0c */
#define NGS2_PARAM_SET_FLAGS              0x00000008u  /* size 0x10 */

#define NGS2_PARAM_SUBMIXER_SETUP         0x20000000u  /* size 0x10 */
#define NGS2_PARAM_SUBMIXER_COMPRESSOR    0x20000002u  /* size 0x28 */

#define NGS2_PARAM_MASTERING_SETUP        0x30000000u  /* size 0x10 */
#define NGS2_PARAM_MASTERING_SET_OUTPUT   0x30000005u  /* size 0x10 (+0x08 int32 outputId) */

#define NGS2_PARAM_SAMPLER_SETUP          0x40010000u  /* size 0x28 */
#define NGS2_PARAM_SAMPLER_ADD_BLOCKS     0x40010001u  /* size 0x20 */
#define NGS2_PARAM_SAMPLER_SET_PITCH      0x40010005u  /* size 0x10 */

#define NGS2_PARAM_CUSTOM_SUBMIXER_SETUP  0x40020000u

/* ---- Error codes ---- */
#define NGS2_OK                       0
#define NGS2_ERR_INVALID_ARG          ((int32_t)0x80900002)
#define NGS2_ERR_INVALID_HANDLE       ((int32_t)0x80900003)

/* ---- Verified Binary Structures (x86-64 System V ABI) ---- */

typedef struct {
    uint32_t size;             /* +0x00: 64 */
    uint32_t reserved0[6];     /* +0x04..+0x1b */
    uint32_t maxGrainSamples;  /* +0x1c: 512 */
    uint32_t numGrainSamples;  /* +0x20: 256 or 512 */
    uint32_t sampleRate;       /* +0x24: 48000 */
    uint32_t reserved1[6];     /* +0x28..+0x3f */
} Ngs2SystemOption;
_Static_assert(sizeof(Ngs2SystemOption) == 0x40, "Ngs2SystemOption size");

typedef struct {
    void    *buffer;           /* +0x00: interleaved float32 output buffer */
    uint64_t bufferSize;       /* +0x08: byte length of buffer */
    uint32_t waveformType;     /* +0x10: 0x18 (NGS2_WAVEFORM_PCM_F32L) */
    uint32_t numChannels;      /* +0x14: 1..8 (main bus is <= 8ch 7.1) */
} Ngs2RenderBufferInfo;
_Static_assert(sizeof(Ngs2RenderBufferInfo) == 0x18, "Ngs2RenderBufferInfo size");

typedef struct {
    uint16_t size;             /* +0x00: byte size of this param struct */
    uint16_t next;             /* +0x02: byte offset to next chained param (0 = end) */
    uint32_t id;               /* +0x04: NGS2_PARAM_* */
} Ngs2VoiceParamHeader;
_Static_assert(sizeof(Ngs2VoiceParamHeader) == 0x08, "Ngs2VoiceParamHeader size");

typedef struct {
    uint32_t type;             /* +0x00: 0x12 (PCM16), 0x1c (VAG), 0x40 (ATRAC9) */
    uint32_t numChannels;      /* +0x04: 1..8 */
    uint32_t sampleRate;       /* +0x08: e.g. 48000 */
    uint32_t configData;       /* +0x0c: ATRAC9 4-byte config */
    uint32_t frameOffset;      /* +0x10 */
    uint32_t frameMargin;      /* +0x14 */
} Ngs2WaveformFormat;
_Static_assert(sizeof(Ngs2WaveformFormat) == 0x18, "Ngs2WaveformFormat size");

typedef struct {
    uint32_t dataOffset;       /* +0x00: byte offset from AddBlocks.data */
    uint32_t dataSize;         /* +0x04: byte length of encoded block */
    uint32_t numRepeats;       /* +0x08: 0 = play once, 0xFFFFFFFF = infinite loop */
    uint32_t numSkipSamples;   /* +0x0c: lead-in samples to discard at block start */
    uint32_t numSamples;       /* +0x10: playable samples in block (0 = decode until dataSize) */
    uint32_t reserved;         /* +0x14 */
    uint64_t userData;         /* +0x18 */
} Ngs2WaveformBlock;
_Static_assert(sizeof(Ngs2WaveformBlock) == 0x20, "Ngs2WaveformBlock size");

typedef struct {
    Ngs2VoiceParamHeader header; /* +0x00: size=0x28, id=0x40010000 */
    Ngs2WaveformFormat   format; /* +0x08..+0x1f */
    uint32_t             flags;  /* +0x20 */
    uint32_t             reserved; /* +0x24 */
} Ngs2SamplerSetupParam;
_Static_assert(sizeof(Ngs2SamplerSetupParam) == 0x28, "Ngs2SamplerSetupParam size");

typedef struct {
    Ngs2VoiceParamHeader     header;    /* +0x00: size=0x20, id=0x40010001 */
    const void              *data;      /* +0x08: base pointer to encoded audio bytes */
    uint32_t                 flags;     /* +0x10 */
    uint32_t                 numBlocks; /* +0x14: count of blocks in blocks[] */
    const Ngs2WaveformBlock *blocks;    /* +0x18: pointer to Ngs2WaveformBlock[numBlocks] */
} Ngs2SamplerAddBlocksParam;
_Static_assert(sizeof(Ngs2SamplerAddBlocksParam) == 0x20, "Ngs2SamplerAddBlocksParam size");

typedef struct {
    Ngs2VoiceParamHeader header;   /* +0x00: size=0x10, id=0x40010005 */
    float                pitch;    /* +0x08: playback speed/pitch ratio (1.0f = native) */
    uint32_t             reserved; /* +0x0c */
} Ngs2SamplerPitchParam;
_Static_assert(sizeof(Ngs2SamplerPitchParam) == 0x10, "Ngs2SamplerPitchParam size");

typedef struct {
    Ngs2VoiceParamHeader header;          /* +0x00: size=0x18, id=0x00000005 */
    uint32_t             outPort;         /* +0x08: 0..3 */
    uint32_t             destInputId;     /* +0x0c: destination voice input port */
    uint64_t             destVoiceHandle; /* +0x10: target voice (0 = unpatch) */
} Ngs2VoicePatchParam;
_Static_assert(sizeof(Ngs2VoicePatchParam) == 0x18, "Ngs2VoicePatchParam size");

typedef struct {
    Ngs2VoiceParamHeader header; /* +0x00: size=0x10, id=0x00000002 */
    uint32_t             port;   /* +0x08: output port index */
    float                volume; /* +0x0c: linear gain */
} Ngs2VoicePortVolumeParam;
_Static_assert(sizeof(Ngs2VoicePortVolumeParam) == 0x10, "Ngs2VoicePortVolumeParam size");

typedef struct {
    Ngs2VoiceParamHeader header;    /* +0x00: size=0x18, id=0x00000001 */
    uint32_t             matrixId;  /* +0x08 */
    uint32_t             numLevels; /* +0x0c: numSrcCh * numDstCh (dst-major) */
    const float         *levels;    /* +0x10: levels[dstCh * numSrcCh + srcCh] */
} Ngs2VoiceMatrixLevelsParam;
_Static_assert(sizeof(Ngs2VoiceMatrixLevelsParam) == 0x18, "Ngs2VoiceMatrixLevelsParam size");

typedef struct {
    Ngs2VoiceParamHeader header;  /* +0x00: size=0x0c, id=0x00000006 */
    uint32_t             event;   /* +0x08: NGS2_VOICE_EVENT_* (0..5) */
} Ngs2VoiceEventParam;
_Static_assert(sizeof(Ngs2VoiceEventParam) == 0x0c, "Ngs2VoiceEventParam size");

typedef struct {
    Ngs2VoiceParamHeader header;   /* +0x00: size=0x10, id=0x30000005 */
    int32_t              outputId; /* +0x08: render buffer index (-1 = none/default) */
    uint32_t             reserved; /* +0x0c */
} Ngs2MasteringOutputParam;
_Static_assert(sizeof(Ngs2MasteringOutputParam) == 0x10, "Ngs2MasteringOutputParam size");

/* Output of sceNgs2VoiceGetState for Sampler voices (size == 0x88) */
typedef struct {
    uint32_t    stateFlags;        /* +0x00: NGS2_VOICE_STATE_* */
    uint32_t    reserved0;         /* +0x04 */
    const void *currentAddress;    /* +0x08: current byte pointer in active block */
    uint64_t    numDecodedSamples; /* +0x10: total samples decoded/played */
    uint32_t    reserved1[18];     /* +0x18..+0x5f */
    float       peakHeight;        /* +0x60: current output amplitude level (0..1) */
    uint32_t    reserved2[9];      /* +0x64..+0x87 */
} Ngs2SamplerVoiceState;
_Static_assert(sizeof(Ngs2SamplerVoiceState) == 0x88, "Ngs2SamplerVoiceState size");
_Static_assert(offsetof(Ngs2SamplerVoiceState, currentAddress) == 0x08, "currentAddress offset");
_Static_assert(offsetof(Ngs2SamplerVoiceState, numDecodedSamples) == 0x10, "numDecodedSamples offset");
_Static_assert(offsetof(Ngs2SamplerVoiceState, peakHeight) == 0x60, "peakHeight offset");

/* Resolve any of the 10 libSceNgs2 NIDs imported by SRWOGMD (returns 0 if unknown). */
uintptr_t runtime_ngs2_resolve(const char *name);

#ifdef __cplusplus
}
#endif
