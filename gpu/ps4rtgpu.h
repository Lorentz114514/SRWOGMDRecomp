/* C interface of the GPU library (gpu/): shadPS4's Liverpool/Vulkan video core,
 * GnmDriver, VideoOut and kernel event queues, adapted to the native loader. */
#ifndef PS4RTGPU_H
#define PS4RTGPU_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    const char *title;          /* window title */
    const char *serial;         /* CUSA id, names the pipeline cache */
    const char *user_dir;       /* pipeline cache/logs directory */
    uint32_t sdk_version;       /* from the eboot's procparam */
    uint32_t psf_attributes;    /* param.sfo ATTRIBUTE */
    int32_t width, height;      /* initial window size */
    unsigned char *game_image;  /* writable loaded image, before guest initializers */
    uint64_t game_image_size;
    const char *app_version;
} Ps4RtGpuConfig;
/* Registers kernel event queues (needed with or without graphics). */
void ps4rtgpu_register_kernel(void);
/* Creates window, Vulkan device, presenter and GPU command processor. */
uint32_t ps4rtgpu_speed(void);
int ps4rtgpu_fast_forward_combo(void);
void ps4rtgpu_leader_input(uint32_t buttons, int captured);
int ps4rtgpu_init(const Ps4RtGpuConfig *config);
/* Function for an imported NID ("NID#lib#mod"), or 0 when the GPU library does not provide it. */
uintptr_t ps4rtgpu_resolve(const char *scoped_nid);
/* Called first by the loader's SIGSEGV handler: 1 when a GPU page-tracking fault was handled. */
int ps4rtgpu_handle_fault(void *ucontext, void *address);
/* PS4RT_WRITE_LOG=1: prints the logged GPU-side writes to guest memory near the fault. */
void ps4rtgpu_dump_guest_writes(void *ucontext);
/* Keyboard text entry through the game window (IME dialog). begin returns 0 when
 * no window exists; poll returns 0 typing, 1 confirmed, 2 cancelled (UTF-8 text). */
int ps4rtgpu_text_input_begin(const char *initial_utf8, const char *prompt_utf8);
int ps4rtgpu_text_input_poll(char *out_utf8, uint64_t size);
/* A list for the player to choose from, drawn over the game (save list). images: a PNG path per
 * item drawn beside it (NULL array or entry: none). begin: 0 when no window exists.
 * poll: -1 while open, -2 cancelled, else the chosen index. */
int ps4rtgpu_choice_begin(const char *title, const char *const *items, const char *const *images, int count, int focus);
int ps4rtgpu_choice_poll(void);
/* Structured PS4-style SaveDataDialog with optional in-dialog slot deletion.
 * disp_type: 1=Save, 2=Load, 3=Delete.
 * poll: -1 while open, -2 cancelled, 1 chosen (writes chosen dir_name or "" for new save into out_dir). */
typedef struct {
    const char *dir_name;
    const char *title;
    const char *subtitle;
    const char *detail;
    const char *timestamp;
    const char *icon_path;
    int is_new;
    int deletable;
} Ps4RtSaveDialogItem;
typedef int (*Ps4RtSaveDeleteCallback)(const char *dir_name, void *user_data);
int ps4rtgpu_save_dialog_begin(int disp_type, const char *game_title,
                               const Ps4RtSaveDialogItem *items, int count, int focus,
                               Ps4RtSaveDeleteCallback delete_cb, void *delete_user);
int ps4rtgpu_save_dialog_poll(char *out_dir, uint64_t out_size);
/* 1 while the in-game settings menu is open: the game's pad input is held neutral. */
int ps4rtgpu_overlay_captures_input(void);
/* Controller vibration strength set in the menu, 0 (off) to 100 (the game's own). */
int ps4rtgpu_vibration_percent(void);
/* Master audio volume multiplier set in the menu/launcher, 0 (mute) to 200 (2x boost). */
int ps4rtgpu_master_volume_percent(void);
/* 1 when gamepad Confirm/Cancel (Circle <-> Cross) should be swapped. */
int ps4rtgpu_swap_confirm(void);
/* 1 when the effective physical gamepad Confirm button is SOUTH (Cross/Xbox A/Switch B);
 * 0 when it is EAST (Circle/Xbox B/Switch A). Synchronized across game and all system dialogs. */
int ps4rtgpu_confirm_is_south(void);
/* Flushes an active gameplay performance capture to its CSV and JSON reports. Safe when idle. */
void ps4rtgpu_performance_finish(void);
/* Closes the game the way the menu's Exit to desktop does (settings saved, window-close path,
 * reports and caches flushed, exit code 0). 0 when queued. */
int ps4rtgpu_request_exit(void);
/* Number of symbols registered by the vendored libraries (diagnostics). */
unsigned ps4rtgpu_symbol_count(void);
#ifdef __cplusplus
}
#endif
#endif
