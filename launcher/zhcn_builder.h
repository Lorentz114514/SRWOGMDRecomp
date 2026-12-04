// SPDX-License-Identifier: GPL-2.0-or-later
// Clean-room BYOG Simplified Chinese (zh-CN) PSARC builder & FTTF glyph extender.
#pragma once

#include <filesystem>

namespace srwogmd {

// Generates (or reuses cached) {data}/cache/zh_cn/lang_zhcn.psarc from the user's
// legally extracted {build}/archive/lang.psarc (and optional PATCH/Patch0101.psarc).
// Zero copyrighted assets are stored in the repository; all output lives strictly under {data}.
bool ensure_zhcn_psarc(const std::filesystem::path& install_dir,
                       const std::filesystem::path& data_dir,
                       const std::filesystem::path& build_dir,
                       std::filesystem::path& out_psarc_path,
                       bool force_rebuild = false);

} // namespace srwogmd
