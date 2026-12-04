// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>

namespace VideoCore {
class TextureCache;
}

namespace Ps4RtButtonPrompts {

// Checks 512x1280 uploads in TextureCache::RefreshImage, snapshots the original PlayStation
// exFont0100 atlas once, and applies the active device prompt style before GPU upload.
void OnTextureRefresh(uint32_t width, uint32_t height, uint32_t pixel_format,
                      uint64_t guest_address, uint64_t guest_size,
                      VideoCore::TextureCache& tc);

// Called from TextureCache::ApplyBackingWrites() (with tc.mutex held); hot-swaps the
// tracked exFont0100 backing allocation when the active input device changes.
void ApplyIfNeeded(VideoCore::TextureCache& tc);

} // namespace Ps4RtButtonPrompts
