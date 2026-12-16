#define _GNU_SOURCE
#include "srwogmd_cheats.h"
#include <limits.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

/* Universal AOB-scanned built-in cheat table for SRW OG: The Moon Dwellers
 * (supports CUSA04712, CUSA04713, CUSA04590, CUSA04711). Original patch logic credits: allyzc. */

#define CHEAT_COUNT 7
#define MAX_HOOKS_PER_CHEAT 2
#define MAX_CAVE_BYTES 64
#define MAX_HOOK_BYTES 16
#define MAX_PATCHES 2

typedef struct {
    size_t cave_rel_off; /* offset inside cave where 4-byte rel32 sits */
    size_t next_ip_off;  /* offset of instruction immediately following the jump */
} CaveReloc;

typedef struct {
    const int16_t *pattern; /* 0..255 = exact byte, -1 = wildcard */
    size_t pattern_len;
    size_t hook_in_pattern; /* byte offset of hook start inside pattern */
    size_t hook_len;
    const uint8_t *off_bytes;
    const uint8_t *cave_template;
    size_t cave_len;
    size_t cave_slot_off; /* fixed slot inside our allocated 4KB cave page */
    size_t reloc_count;
    CaveReloc relocs[MAX_PATCHES];
} HookSpec;

typedef struct {
    size_t hook_count;
    const HookSpec *hooks;
} CheatSpec;

typedef struct {
    uint8_t *hook_addr;
    size_t hook_len;
    uint8_t off_bytes[MAX_HOOK_BYTES];
    uint8_t on_bytes[MAX_HOOK_BYTES];
    uint8_t *cave_addr;
    size_t cave_len;
    uint8_t cave_bytes[MAX_CAVE_BYTES];
} ResolvedHook;

typedef struct {
    size_t hook_count;
    ResolvedHook hooks[MAX_HOOKS_PER_CHEAT];
} ResolvedCheat;

/* Cheat 0: Parts / Item quantity +1000 on read */
static const int16_t pat0[] = {
    0x8B,0x44,0x82,0x04,0x85,0xC0,0x78,0x17,0x48,0x89,0xF7,0x89,0xC6,
    0xE8,-1,-1,-1,-1,
    0x0F,0xB7,0x40,0x0A,0x89,0x03,
    0xC7,0x43,0x08,0x01,0x00,0x00,0x00
};
static const uint8_t h0_off[] = { 0x0F,0xB7,0x40,0x0A,0x89,0x03 };
static const uint8_t c0_tmpl[] = {
    0x48,0x89,0xC1,0x0F,0xB7,0x40,0x0A,0x89,0x03,0x0F,0xB7,0x41,0x08,0x66,0x3D,0x50,
    0xC3,0x72,0x0C,0x48,0xC7,0xC1,0x02,0x00,0x00,0x00,0xE9,0x00,0x00,0x00,0x00,0x05,
    0xE8,0x03,0x00,0x00,0x66,0x89,0x41,0x08,0x48,0xC7,0xC1,0x02,0x00,0x00,0x00,0xE9,
    0x00,0x00,0x00,0x00
};
static const HookSpec spec0[] = {
    { pat0, sizeof(pat0)/sizeof(pat0[0]), 18, sizeof(h0_off), h0_off,
      c0_tmpl, sizeof(c0_tmpl), 0x000, 2, { { 27, 31 }, { 48, 52 } } }
};

/* Cheat 1: Infinite HP / EN / Ally gauge lock */
static const int16_t pat1[] = {
    0x39,0xCB,0x0F,0x4F,0xD9,0x89,0xD8,0x85,0xC9,0x74,0x24,
    0xC5,0xFA,0x2A,0xC0,0xC5,0xFA,0x2A,0xC9,0xC5,0xFA,0x5E,0xC1,
    0xC4,0xC1,0x7A,0x11,0x86,0x78,0x07,0x00,0x00,0xEB,0x1A
};
static const uint8_t h1_off[] = { 0xC4,0xC1,0x7A,0x11,0x86,0x78,0x07,0x00,0x00 };
static const uint8_t c1_tmpl[] = {
    0x41,0x80,0xBE,0xA2,0x07,0x00,0x00,0x01,0x0F,0x84,0x00,0x00,0x00,0x00,0xC4,0xC1,
    0x7A,0x11,0x86,0x78,0x07,0x00,0x00,0xE9,0x00,0x00,0x00,0x00
};
static const HookSpec spec1[] = {
    { pat1, sizeof(pat1)/sizeof(pat1[0]), 23, sizeof(h1_off), h1_off,
      c1_tmpl, sizeof(c1_tmpl), 0x040, 2, { { 10, 14 }, { 24, 28 } } }
};

/* Cheat 2: Max Funds / Money (add + update paths) */
static const int16_t pat2a[] = {
    0x8B,0x8F,0x40,0x0A,0x00,0x00,0x01,0xF1,0x85,0xF6,0x7E,0x09,0x85,0xC9,
    0xB8,0xFF,0xFF,0xFF,0x7F,0xEB,0x04,0x31,0xC0,0x85,0xC9,0x0F,0x49,0xC1,
    0x89,0x87,0x40,0x0A,0x00,0x00,0xC3
};
static const uint8_t h2a_off[] = { 0x89,0x87,0x40,0x0A,0x00,0x00 };
static const uint8_t c2a_tmpl[] = {
    0xB8,0xFF,0xE0,0xF5,0x05,0x89,0x87,0x40,0x0A,0x00,0x00,0xE9,0x00,0x00,0x00,0x00
};
static const int16_t pat2b[] = {
    0x8B,0x87,0x40,0x0A,0x00,0x00,0x01,0xF0,0x85,0xF6,0x7E,0x12,0x85,0xC0,
    0xB9,0xFF,0xFF,0xFF,0x7F,0x0F,0x48,0xC1,
    0x89,0x87,0x40,0x0A,0x00,0x00,0xEB,0x11
};
static const uint8_t h2b_off[] = { 0x89,0x87,0x40,0x0A,0x00,0x00 };
static const uint8_t c2b_tmpl[] = {
    0xB8,0xFF,0xE0,0xF5,0x05,0x89,0x87,0x40,0x0A,0x00,0x00,0xE9,0x00,0x00,0x00,0x00
};
static const HookSpec spec2[] = {
    { pat2a, sizeof(pat2a)/sizeof(pat2a[0]), 28, sizeof(h2a_off), h2a_off,
      c2a_tmpl, sizeof(c2a_tmpl), 0x060, 1, { { 12, 16 } } },
    { pat2b, sizeof(pat2b)/sizeof(pat2b[0]), 22, sizeof(h2b_off), h2b_off,
      c2b_tmpl, sizeof(c2b_tmpl), 0x080, 1, { { 12, 16 } } }
};

/* Cheat 3: Max PP / Pilot Points */
static const int16_t pat3[] = {
    0x85,0xF6,0x7E,0x12,0x85,0xC0,0xB9,0xFF,0xFF,0xFF,0x7F,0x0F,0x48,0xC1,
    0x89,0x87,0x38,0x0A,0x00,0x00,0xEB,0x11,0x31,0xC9,0x85,0xC0,0x0F,0x48,
    0xC1,0x84,0xD2,0x89,0x87,0x38,0x0A,0x00,0x00,0x74,0x0F
};
static const uint8_t h3_off[] = { 0x89,0x87,0x38,0x0A,0x00,0x00 };
static const uint8_t c3_tmpl[] = {
    0xB8,0xFF,0xE0,0xF5,0x05,0x89,0x87,0x38,0x0A,0x00,0x00,0xE9,0x00,0x00,0x00,0x00
};
static const HookSpec spec3[] = {
    { pat3, sizeof(pat3)/sizeof(pat3[0]), 31, sizeof(h3_off), h3_off,
      c3_tmpl, sizeof(c3_tmpl), 0x0A0, 1, { { 12, 16 } } }
};

/* Cheat 4: Parts / Item quantity 9999 */
static const int16_t pat4[] = {
    0x41,0xBD,0x0F,0x27,0x00,0x00,0x44,0x0F,0x4E,0xE8,0x4C,0x89,0xF7,0x44,0x89,0xFE,
    0xE8,-1,-1,-1,-1,
    0x0F,0xB7,0x48,0x0A,0x44,0x39,0xE9,0x74,0x30,
    0x66,0x44,0x89,0x68,0x0A
};
static const uint8_t h4_off[] = { 0x66,0x44,0x89,0x68,0x0A };
static const uint8_t c4_tmpl[] = {
    0x66,0x41,0xBD,0x0F,0x27,0x66,0x44,0x89,0x68,0x0A,0xE9,0x00,0x00,0x00,0x00
};
static const HookSpec spec4[] = {
    { pat4, sizeof(pat4)/sizeof(pat4[0]), 30, sizeof(h4_off), h4_off,
      c4_tmpl, sizeof(c4_tmpl), 0x0C0, 1, { { 11, 15 } } }
};

/* Cheat 5: Min 100% / Gauge floor */
static const uint8_t h5_off[] = { 0xC5,0xFA,0x2A,0xC0,0xC5,0xFA,0x2A,0xC9 };
static const uint8_t c5_tmpl[] = {
    0x83,0xF8,0x64,0x7C,0x0D,0xC5,0xFA,0x2A,0xC0,0xC5,0xFA,0x2A,0xC9,0xE9,0x00,0x00,
    0x00,0x00,0xB8,0x64,0x00,0x00,0x00,0xC5,0xFA,0x2A,0xC0,0xC5,0xFA,0x2A,0xC9,0xE9,
    0x00,0x00,0x00,0x00
};
static const HookSpec spec5[] = {
    { pat1, sizeof(pat1)/sizeof(pat1[0]), 11, sizeof(h5_off), h5_off,
      c5_tmpl, sizeof(c5_tmpl), 0x0E0, 2, { { 14, 18 }, { 32, 36 } } }
};

/* Cheat 6: Infinite Allied EN (Property 0x191, unit+0x77c float ratio, ally faction unit+0x7a2 == 1) */
static const int16_t pat6[] = {
    0x41,0x39,0xCF,0x44,0x0F,0x4F,0xF9,0x44,0x89,0xF8,0x85,0xC9,0x74,0x1F,
    0xC5,0xFA,0x2A,0xC0,0xC5,0xFA,0x2A,0xC9,0xC5,0xFA,0x5E,0xC1,
    0xC4,0xC1,0x7A,0x11,0x86,0x7C,0x07,0x00,0x00,0xEB,0x15
};
static const uint8_t h6_off[] = { 0xC4,0xC1,0x7A,0x11,0x86,0x7C,0x07,0x00,0x00 };
static const uint8_t c6_tmpl[] = {
    0x41,0x80,0xBE,0xA2,0x07,0x00,0x00,0x01,       /* cmpb $1, 0x7a2(%r14) */
    0x75,0x09,                                     /* jne +9 (skip vmaxss) */
    0xC4,0xC1,0x7A,0x5F,0x86,0x7C,0x07,0x00,0x00,  /* vmaxss 0x77c(%r14), %xmm0, %xmm0 */
    0xC4,0xC1,0x7A,0x11,0x86,0x7C,0x07,0x00,0x00,  /* vmovss %xmm0, 0x77c(%r14) */
    0xE9,0x00,0x00,0x00,0x00                       /* jmp ret_target */
};
static const HookSpec spec6[] = {
    { pat6, sizeof(pat6)/sizeof(pat6[0]), 26, sizeof(h6_off), h6_off,
      c6_tmpl, sizeof(c6_tmpl), 0x120, 1, { { 29, 33 } } }
};

static const CheatSpec cheat_specs[CHEAT_COUNT] = {
    { 1, spec0 },
    { 1, spec1 },
    { 2, spec2 },
    { 1, spec3 },
    { 1, spec4 },
    { 1, spec5 },
    { 1, spec6 },
};

static pthread_mutex_t cheat_lock = PTHREAD_MUTEX_INITIALIZER;
static unsigned char *guest_image;
static uint8_t *cave_page;
static int available;
static int states[CHEAT_COUNT];
static ResolvedCheat resolved[CHEAT_COUNT];
static uintptr_t trapping_addr;

static int scan_unique_pattern(const uint8_t *base, size_t size,
                               const int16_t *pat, size_t pat_len,
                               size_t *out_off) {
    if (!base || size < pat_len || pat_len == 0) return 0;
    const uint8_t first = (uint8_t)pat[0];
    int matches = 0;
    size_t found = 0;
    size_t cursor = 0;
    while (cursor < size) {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery(base + cursor, &mbi, sizeof(mbi))) break;
        size_t region_end = (size_t)((const uint8_t *)mbi.BaseAddress - base) + mbi.RegionSize;
        if (region_end > size) region_end = size;
        const DWORD p = mbi.Protect & 0xFFu;
        const int readable = (mbi.State == MEM_COMMIT) && !(mbi.Protect & PAGE_GUARD) &&
                             (p == PAGE_EXECUTE_READ || p == PAGE_EXECUTE_READWRITE ||
                              p == PAGE_READONLY || p == PAGE_READWRITE);
        if (readable && region_end >= cursor + pat_len) {
            const size_t limit = region_end - pat_len;
            for (size_t i = cursor; i <= limit; ++i) {
                if (pat[0] >= 0 && base[i] != first) continue;
                size_t j = 1;
                for (; j < pat_len; ++j) {
                    if (pat[j] >= 0 && base[i + j] != (uint8_t)pat[j]) break;
                }
                if (j == pat_len) {
                    found = i;
                    ++matches;
                    if (matches > 1) return matches;
                }
            }
        }
        if (region_end <= cursor) break;
        cursor = region_end;
    }
    if (matches == 1) *out_off = found;
    return matches;
}

static uint8_t *alloc_near_cave(const uint8_t *anchor, uint64_t anchor_size) {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const uintptr_t gran = si.dwAllocationGranularity ? (uintptr_t)si.dwAllocationGranularity : 0x10000u;
    const uintptr_t min_addr = (uintptr_t)si.lpMinimumApplicationAddress;
    const uintptr_t max_addr = (uintptr_t)si.lpMaximumApplicationAddress;
    const uintptr_t start = ((uintptr_t)anchor + (uintptr_t)anchor_size + gran - 1u) & ~(gran - 1u);
    const uintptr_t max_dist = 0x60000000u; /* +/- 1.5 GiB, well within rel32 range */

    /* Search upward from end of guest image first, then downward before image base */
    for (uintptr_t off = 0; off < max_dist; off += gran) {
        if (start + off > start && start + off + 0x1000u <= max_addr) {
            void *p = VirtualAlloc((void *)(start + off), 0x1000,
                                   MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
            if (p) return (uint8_t *)p;
        }
    }
    const uintptr_t base_aligned = (uintptr_t)anchor & ~(gran - 1u);
    for (uintptr_t off = gran; off < max_dist && off < base_aligned; off += gran) {
        uintptr_t cand = base_aligned - off;
        if (cand >= min_addr) {
            void *p = VirtualAlloc((void *)cand, 0x1000,
                                   MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
            if (p) return (uint8_t *)p;
        }
    }
    return NULL;
}

static int write_rel32(uint8_t *dst_rel32, const uint8_t *next_ip, const uint8_t *target) {
    intptr_t diff = (intptr_t)target - (intptr_t)next_ip;
    if (diff < (intptr_t)INT32_MIN || diff > (intptr_t)INT32_MAX) return 0;
    int32_t r = (int32_t)diff;
    memcpy(dst_rel32, &r, sizeof(r));
    return 1;
}

static void write_cave(const ResolvedHook *h) {
    DWORD old_prot = 0, dummy = 0;
    VirtualProtect(h->cave_addr, h->cave_len, PAGE_EXECUTE_READWRITE, &old_prot);
    memcpy(h->cave_addr, h->cave_bytes, h->cave_len);
    FlushInstructionCache(GetCurrentProcess(), h->cave_addr, h->cave_len);
    VirtualProtect(h->cave_addr, h->cave_len, PAGE_EXECUTE_READ, &dummy);
}

static void write_hook(const ResolvedHook *h, const uint8_t *src) {
    DWORD old_prot = 0, dummy = 0;
    VirtualProtect(h->hook_addr, h->hook_len, PAGE_EXECUTE_READWRITE, &old_prot);
    __atomic_store_n(&trapping_addr, (uintptr_t)h->hook_addr, __ATOMIC_RELEASE);
    __atomic_store_n((volatile uint8_t *)h->hook_addr, (uint8_t)0xCC, __ATOMIC_SEQ_CST);
    FlushInstructionCache(GetCurrentProcess(), h->hook_addr, 1);
    for (size_t i = 1; i < h->hook_len; ++i) {
        h->hook_addr[i] = src[i];
    }
    __atomic_store_n((volatile uint8_t *)h->hook_addr, src[0], __ATOMIC_SEQ_CST);
    FlushInstructionCache(GetCurrentProcess(), h->hook_addr, h->hook_len);
    __atomic_store_n(&trapping_addr, (uintptr_t)0, __ATOMIC_RELEASE);
    VirtualProtect(h->hook_addr, h->hook_len, old_prot ? old_prot : PAGE_EXECUTE_READ, &dummy);
}

void srwogmd_cheats_init(unsigned char *image, uint64_t image_size) {
    pthread_mutex_lock(&cheat_lock);
    guest_image = image;
    available = 0;
    memset(states, 0, sizeof(states));
    memset(resolved, 0, sizeof(resolved));

    if (image && image_size > 0x10000) {
        if (!cave_page) {
            cave_page = alloc_near_cave(image, image_size);
        }
        if (!cave_page) {
            puts("Cheats: failed to allocate near code cave; built-in cheats disabled");
            pthread_mutex_unlock(&cheat_lock);
            return;
        }
        int ok = 1;
        for (int i = 0; i < CHEAT_COUNT && ok; ++i) {
            const CheatSpec *cs = &cheat_specs[i];
            resolved[i].hook_count = cs->hook_count;
            for (size_t h = 0; h < cs->hook_count; ++h) {
                const HookSpec *hs = &cs->hooks[h];
                size_t match_off = 0;
                int hits = scan_unique_pattern(image, (size_t)image_size,
                                               hs->pattern, hs->pattern_len, &match_off);
                if (hits != 1) {
                    printf("Cheats: AOB scan failed for cheat #%d hook #%zu (hits=%d); built-in cheats disabled\n",
                           i, h, hits);
                    ok = 0;
                    break;
                }
                size_t hook_off = match_off + hs->hook_in_pattern;
                if (hook_off + hs->hook_len > image_size ||
                    memcmp(image + hook_off, hs->off_bytes, hs->hook_len) != 0) {
                    printf("Cheats: hook byte verify failed for cheat #%d hook #%zu\n", i, h);
                    ok = 0;
                    break;
                }
                ResolvedHook *rh = &resolved[i].hooks[h];
                rh->hook_addr = image + hook_off;
                rh->hook_len = hs->hook_len;
                memcpy(rh->off_bytes, hs->off_bytes, hs->hook_len);
                rh->cave_addr = cave_page + hs->cave_slot_off;
                rh->cave_len = hs->cave_len;
                memcpy(rh->cave_bytes, hs->cave_template, hs->cave_len);

                /* Build hook ON bytes: E9 <rel32 to cave> + NOP padding */
                rh->on_bytes[0] = 0xE9;
                if (!write_rel32(rh->on_bytes + 1, rh->hook_addr + 5, rh->cave_addr)) {
                    printf("Cheats: cave out of rel32 range for cheat #%d hook #%zu\n", i, h);
                    ok = 0;
                    break;
                }
                for (size_t p = 5; p < hs->hook_len; ++p) rh->on_bytes[p] = 0x90;

                /* Relocate all return jumps inside the cave back to hook_addr + hook_len */
                const uint8_t *ret_target = rh->hook_addr + rh->hook_len;
                for (size_t r = 0; r < hs->reloc_count; ++r) {
                    const CaveReloc *rel = &hs->relocs[r];
                    if (!write_rel32(rh->cave_bytes + rel->cave_rel_off,
                                     rh->cave_addr + rel->next_ip_off,
                                     ret_target)) {
                        printf("Cheats: return jump out of rel32 range for cheat #%d hook #%zu\n", i, h);
                        ok = 0;
                        break;
                    }
                }
                if (!ok) break;
            }
        }
        if (ok) {
            DWORD old_prot = 0;
            VirtualProtect(cave_page, 0x1000, PAGE_EXECUTE_READ, &old_prot);
            available = 1;
            printf("Cheats: universal AOB table ready (%d entries, cave=%p, all OFF by default)\n",
                   CHEAT_COUNT, (void *)cave_page);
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
    if (!available || !guest_image || !cave_page) {
        pthread_mutex_unlock(&cheat_lock);
        return -1;
    }
    if (states[index] != target) {
        const ResolvedCheat *rc = &resolved[index];
        for (size_t h = 0; h < rc->hook_count; ++h) {
            const ResolvedHook *hk = &rc->hooks[h];
            const uint8_t *expect = states[index] ? hk->on_bytes : hk->off_bytes;
            if (memcmp(hk->hook_addr, expect, hk->hook_len) != 0) {
                available = 0;
                pthread_mutex_unlock(&cheat_lock);
                return -1;
            }
        }
        if (target) {
            for (size_t h = 0; h < rc->hook_count; ++h) write_cave(&rc->hooks[h]);
            for (size_t h = 0; h < rc->hook_count; ++h) write_hook(&rc->hooks[h], rc->hooks[h].on_bytes);
        } else {
            for (size_t h = 0; h < rc->hook_count; ++h) write_hook(&rc->hooks[h], rc->hooks[h].off_bytes);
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
