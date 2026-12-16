// SPDX-License-Identifier: GPL-2.0-or-later
// ps4rt: in-game settings menu (Dear ImGui), drawn by the presenter into the swapchain image
// after the game frame, at display resolution. Insert (keyboard) or R3+L2 (gamepad) opens it;
// while it is open the game gets no pad/keyboard input. Settings live in ps4rt_settings.h.

#pragma once

#include <string>
#include <vector>
#include "common/types.h"
#include "ps4rt_png.h"
#include "video_core/renderer_vulkan/vk_common.h"

union SDL_Event;
struct SDL_Window;

namespace Vulkan {
class Instance;
}

namespace Ps4RtOverlay {

/// Present thread, once: the ImGui context and its Vulkan backend.
void Init(const Vulkan::Instance& instance, vk::Format format, u32 image_count);

/// Window thread, for every SDL event: true when the menu consumed it.
bool HandleEvent(const SDL_Event& event);
/// Turns SDL text input on while the menu edits a value (window thread, once per poll).
void UpdateTextInput(SDL_Window* window);
/// Window-thread cursor visibility and position recovery after display changes.
void UpdateCursor(SDL_Window* window);

/// Start-up loading screen (pipeline cache warm-up): `total` 0 shows no count.
void SetLoading(bool active, u32 done, u32 total);
/// Background cache warm-up: a small corner note while the game runs; `total` 0 hides it.
void SetBackgroundLoading(u32 done, u32 total);

/// Whether anything is drawn this frame (menu open or FPS counter on).
bool Visible();

/// Any thread: a short message in the lower right corner (a saved screenshot).
void ShowNotice(const std::string& text, int milliseconds = 3000);
/// Any thread: queue a GPU screenshot to `{data}/logs/` (or explicit path when non-empty).
void RequestScreenshot(const std::string& custom_path = "");
/// Present thread: pops a queued screenshot destination path (or trigger file).
bool TakePendingScreenshotPath(std::string& out_path);

/// Present thread: draws into `view` (layout ColorAttachmentOptimal).
void Render(vk::CommandBuffer cmdbuf, vk::ImageView view, vk::Extent2D extent,
            bool title_screen = false, unsigned reconstruction_state = 0);

/// The menu is open or a text entry is shown: the game's input is held neutral.
bool CapturesInput();

/// Window thread: the game's text dialog (sceImeDialog). Shown as a box on screen until
/// `active` is false; typing goes to the window (sdl_window), the box only displays it.
void SetTextEntry(bool active, const std::string& prompt, const std::string& text);

/// The game's choice list (MsgDialog): shown until the player chooses or cancels.
/// PollChoice: -1 while open, -2 cancelled, else the chosen index.
void BeginChoice(const std::string& title, const std::vector<std::string>& items,
                 std::vector<Ps4RtPng::Image> pictures, int focus);
int PollChoice();

/// Structured PS4-style SaveDataDialog entry & API.
struct SaveDialogEntry {
    std::string dir_name;
    std::string title;
    std::string subtitle;
    std::string detail;
    std::string timestamp;
    Ps4RtPng::Image picture;
    bool is_new = false;
    bool deletable = false;
};
using SaveDeleteFn = int (*)(const char* dir_name, void* user_data);
void BeginSaveDialog(int disp_type, const std::string& game_title,
                     std::vector<SaveDialogEntry> entries, int focus,
                     SaveDeleteFn delete_cb, void* delete_user);
/// Returns -1 while open, -2 when cancelled, 1 when chosen (`out_dir` receives dir_name or "" for new).
int PollSaveDialog(std::string& out_dir);

/// Effective physical gamepad Confirm polarity: true = SOUTH (Cross/Xbox A/Switch B), false = EAST.
bool ConfirmIsSouth();

} // namespace Ps4RtOverlay
