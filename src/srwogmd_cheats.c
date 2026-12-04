#define _GNU_SOURCE
#include "srwogmd_cheats.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

typedef struct {
    uint64_t cave_off;
    uint64_t cave_len;
    const uint8_t *cave_bytes;
} CaveDef;

typedef struct {
    uint64_t hook_off;
    uint64_t len;
    const uint8_t *off_bytes;
    const uint8_t *on_bytes;
} HookDef;

typedef struct {
    const CaveDef *caves;
    size_t cave_count;
    const HookDef *hooks;
    size_t hook_count;
} CheatDef;

/* Verified CUSA04712 v1.01 (HK/TW Traditional Chinese) code caves & hooks. Credits: allyzc. */
static const uint8_t c0_cave[] = {
    0x48,0x89,0xC1,0x0F,0xB7,0x40,0x0A,0x89,0x03,0x0F,0xB7,0x41,0x08,0x66,0x3D,0x50,
    0xC3,0x72,0x0C,0x48,0xC7,0xC1,0x02,0x00,0x00,0x00,0xE9,0xE1,0xAC,0x2D,0xFF,0x05,
    0xE8,0x03,0x00,0x00,0x66,0x89,0x41,0x08,0x48,0xC7,0xC1,0x02,0x00,0x00,0x00,0xE9,
    0xCC,0xAC,0x2D,0xFF
};
static const uint8_t h0_off[] = { 0x0F,0xB7,0x40,0x0A,0x89,0x03 };
static const uint8_t h0_on[]  = { 0xE9,0x01,0x53,0xD2,0x00,0x90 };
static const CaveDef caves0[] = { { 0xE53000, sizeof(c0_cave), c0_cave } };
static const HookDef hooks0[] = { { 0x12DCFA, sizeof(h0_off), h0_off, h0_on } };

static const uint8_t c1_cave[] = {
    0x41,0x80,0xBE,0xA2,0x07,0x00,0x00,0x01,0x0F,0x84,0x21,0xFE,0x62,0xFF,0xC4,0xC1,
    0x7A,0x11,0x86,0x78,0x07,0x00,0x00,0xE9,0x13,0xFE,0x62,0xFF
};
static const uint8_t h1_off[] = { 0xC4,0xC1,0x7A,0x11,0x86,0x78,0x07,0x00,0x00 };
static const uint8_t h1_on[]  = { 0xE9,0xD5,0x01,0x9D,0x00,0x90,0x90,0x90,0x90 };
static const CaveDef caves1[] = { { 0xE53040, sizeof(c1_cave), c1_cave } };
static const HookDef hooks1[] = { { 0x482E66, sizeof(h1_off), h1_off, h1_on } };

static const uint8_t c2a_cave[] = {
    0xB8,0xFF,0xE0,0xF5,0x05,0x89,0x87,0x40,0x0A,0x00,0x00,0xE9,0x92,0x11,0x2A,0xFF
};
static const uint8_t h2a_off[] = { 0x89,0x87,0x40,0x0A,0x00,0x00 };
static const uint8_t h2a_on[]  = { 0xE9,0x5F,0xEE,0xD5,0x00,0x90 };
static const uint8_t c2b_cave[] = {
    0xB8,0xFF,0xE0,0xF5,0x05,0x89,0x87,0x40,0x0A,0x00,0x00,0xE9,0x7C,0x89,0x29,0xFF
};
static const uint8_t h2b_off[] = { 0x89,0x87,0x40,0x0A,0x00,0x00 };
static const uint8_t h2b_on[]  = { 0xE9,0x75,0x76,0xD6,0x00,0x90 };
static const CaveDef caves2[] = {
    { 0xE53060, sizeof(c2a_cave), c2a_cave },
    { 0xE53080, sizeof(c2b_cave), c2b_cave }
};
static const HookDef hooks2[] = {
    { 0x0F41FC, sizeof(h2a_off), h2a_off, h2a_on },
    { 0x0EBA06, sizeof(h2b_off), h2b_off, h2b_on }
};

static const uint8_t c3_cave[] = {
    0xB8,0xFF,0xE0,0xF5,0x05,0x89,0x87,0x38,0x0A,0x00,0x00,0xE9,0x0D,0x89,0x29,0xFF
};
static const uint8_t h3_off[] = { 0x89,0x87,0x38,0x0A,0x00,0x00 };
static const uint8_t h3_on[]  = { 0xE9,0xE4,0x76,0xD6,0x00,0x90 };
static const CaveDef caves3[] = { { 0xE530A0, sizeof(c3_cave), c3_cave } };
static const HookDef hooks3[] = { { 0x0EB9B7, sizeof(h3_off), h3_off, h3_on } };

static const uint8_t c4_cave[] = {
    0x66,0x41,0xBD,0x0F,0x27,0x66,0x44,0x89,0x68,0x0A,0xE9,0xBA,0xAC,0x2D,0xFF
};
static const uint8_t h4_off[] = { 0x66,0x44,0x89,0x68,0x0A };
static const uint8_t h4_on[]  = { 0xE9,0x37,0x53,0xD2,0x00 };
static const CaveDef caves4[] = { { 0xE530C0, sizeof(c4_cave), c4_cave } };
static const HookDef hooks4[] = { { 0x12DD84, sizeof(h4_off), h4_off, h4_on } };

static const uint8_t c5_cave[] = {
    0x83,0xF8,0x64,0x7C,0x0D,0xC5,0xFA,0x2A,0xC0,0xC5,0xFA,0x2A,0xC9,0xE9,0x70,0xFD,
    0x62,0xFF,0xB8,0x64,0x00,0x00,0x00,0xC5,0xFA,0x2A,0xC0,0xC5,0xFA,0x2A,0xC9,0xE9,
    0x5E,0xFD,0x62,0xFF
};
static const uint8_t h5_off[] = { 0xC5,0xFA,0x2A,0xC0,0xC5,0xFA,0x2A,0xC9 };
static const uint8_t h5_on[]  = { 0xE9,0x81,0x02,0x9D,0x00,0x90,0x90,0x90 };
static const CaveDef caves5[] = { { 0xE530E0, sizeof(c5_cave), c5_cave } };
static const HookDef hooks5[] = { { 0x482E5A, sizeof(h5_off), h5_off, h5_on } };

#define CHEAT_COUNT 6
static const CheatDef cheat_defs[CHEAT_COUNT] = {
    { caves0, 1, hooks0, 1 },
    { caves1, 1, hooks1, 1 },
    { caves2, 2, hooks2, 2 },
    { caves3, 1, hooks3, 1 },
    { caves4, 1, hooks4, 1 },
    { caves5, 1, hooks5, 1 },
};

static pthread_mutex_t cheat_lock = PTHREAD_MUTEX_INITIALIZER;
static unsigned char *guest_image;
static uint64_t guest_size;
static int available;
static int states[CHEAT_COUNT];
static uintptr_t trapping_addr;

static void write_cave(const CaveDef *c) {
    unsigned char *dst = guest_image + c->cave_off;
    DWORD old_prot = 0, dummy = 0;
    VirtualProtect(dst, (SIZE_T)c->cave_len, PAGE_EXECUTE_READWRITE, &old_prot);
    memcpy(dst, c->cave_bytes, (size_t)c->cave_len);
    FlushInstructionCache(GetCurrentProcess(), dst, (SIZE_T)c->cave_len);
    VirtualProtect(dst, (SIZE_T)c->cave_len, PAGE_EXECUTE_READ, &dummy);
}

static void write_hook(const HookDef *h, const uint8_t *src) {
    unsigned char *dst = guest_image + h->hook_off;
    DWORD old_prot = 0, dummy = 0;
    VirtualProtect(dst, (SIZE_T)h->len, PAGE_EXECUTE_READWRITE, &old_prot);
    __atomic_store_n(&trapping_addr, (uintptr_t)dst, __ATOMIC_RELEASE);
    __atomic_store_n((volatile uint8_t *)dst, (uint8_t)0xCC, __ATOMIC_SEQ_CST);
    FlushInstructionCache(GetCurrentProcess(), dst, 1);
    for (size_t i = 1; i < (size_t)h->len; ++i) {
        dst[i] = src[i];
    }
    __atomic_store_n((volatile uint8_t *)dst, src[0], __ATOMIC_SEQ_CST);
    FlushInstructionCache(GetCurrentProcess(), dst, (SIZE_T)h->len);
    __atomic_store_n(&trapping_addr, (uintptr_t)0, __ATOMIC_RELEASE);
    VirtualProtect(dst, (SIZE_T)h->len, old_prot ? old_prot : PAGE_EXECUTE_READ, &dummy);
}

void srwogmd_cheats_init(unsigned char *image, uint64_t image_size) {
    pthread_mutex_lock(&cheat_lock);
    guest_image = image;
    guest_size = image_size;
    available = 0;
    memset(states, 0, sizeof(states));
    if (image && image_size >= 0xE54000) {
        int ok = 1;
        for (int i = 0; i < CHEAT_COUNT && ok; ++i) {
            for (size_t h = 0; h < cheat_defs[i].hook_count; ++h) {
                const HookDef *hk = &cheat_defs[i].hooks[h];
                if (hk->hook_off + hk->len > image_size ||
                    memcmp(image + hk->hook_off, hk->off_bytes, (size_t)hk->len) != 0) {
                    ok = 0;
                    break;
                }
            }
        }
        if (ok) {
            DWORD old_prot = 0;
            VirtualProtect(image + 0xE53000, 0x1000, PAGE_EXECUTE_READ, &old_prot);
            available = 1;
            puts("Cheats: CUSA04712 v1.01 built-in table ready (6 entries, all OFF by default)");
        } else {
            puts("Cheats: CUSA04712 v1.01 signature mismatch; built-in cheats disabled");
        }
    }
    pthread_mutex_unlock(&cheat_lock);
}

int srwogmd_cheat_available(void) {
    return __atomic_load_n(&available, __ATOMIC_ACQUIRE);
}

int srwogmd_cheat_master_enabled(void) {
    const char *v = getenv("SRWOGMD_CHEATS_ENABLED");
    return v && !strcmp(v, "1");
}

int srwogmd_cheat_count(void) {
    return CHEAT_COUNT;
}

int srwogmd_cheat_get(int index) {
    if (index < 0 || index >= CHEAT_COUNT) return -1;
    if (!srwogmd_cheat_available()) return -1;
    return __atomic_load_n(&states[index], __ATOMIC_ACQUIRE);
}

int srwogmd_cheat_set(int index, int on) {
    if (index < 0 || index >= CHEAT_COUNT) return -1;
    if (!srwogmd_cheat_available() || !srwogmd_cheat_master_enabled()) return -1;
    const int target = on ? 1 : 0;
    pthread_mutex_lock(&cheat_lock);
    if (!available || !guest_image || guest_size < 0xE54000) {
        pthread_mutex_unlock(&cheat_lock);
        return -1;
    }
    if (states[index] != target) {
        const CheatDef *cd = &cheat_defs[index];
        for (size_t h = 0; h < cd->hook_count; ++h) {
            const HookDef *hk = &cd->hooks[h];
            const uint8_t *expect = states[index] ? hk->on_bytes : hk->off_bytes;
            if (memcmp(guest_image + hk->hook_off, expect, (size_t)hk->len) != 0) {
                available = 0;
                pthread_mutex_unlock(&cheat_lock);
                return -1;
            }
        }
        if (target) {
            for (size_t c = 0; c < cd->cave_count; ++c) write_cave(&cd->caves[c]);
            for (size_t h = 0; h < cd->hook_count; ++h) write_hook(&cd->hooks[h], cd->hooks[h].on_bytes);
        } else {
            for (size_t h = 0; h < cd->hook_count; ++h) write_hook(&cd->hooks[h], cd->hooks[h].off_bytes);
        }
        __atomic_store_n(&states[index], target, __ATOMIC_RELEASE);
    }
    pthread_mutex_unlock(&cheat_lock);
    return 0;
}

int srwogmd_cheat_trap(uintptr_t rip) {
    if (!rip) return 0;
    if (__atomic_load_n(&trapping_addr, __ATOMIC_ACQUIRE) != rip) return 0;
    while (__atomic_load_n(&trapping_addr, __ATOMIC_ACQUIRE) == rip) {
        YieldProcessor();
    }
    return 1;
}
