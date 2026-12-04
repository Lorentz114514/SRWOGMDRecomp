#ifndef SRWOGMD_CHEATS_H
#define SRWOGMD_CHEATS_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

void srwogmd_cheats_init(unsigned char *image, uint64_t image_size);
int srwogmd_cheat_available(void);
int srwogmd_cheat_master_enabled(void);
int srwogmd_cheat_count(void);
int srwogmd_cheat_get(int index);
int srwogmd_cheat_set(int index, int on);
int srwogmd_cheat_trap(uintptr_t rip);

#ifdef __cplusplus
}
#endif
#endif
