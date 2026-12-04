// Copyright (c) 2026 HoverMods Vault; SRWOGMDRecomp extensions
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace HmvPkg {
struct Summary {
    std::uint64_t files = 0, bytes = 0;
    std::string title_id, staging_name;
};
struct PkgMeta {
    std::string title_id;
    std::string app_ver;
    std::string category;
    std::string content_id;
    bool passcode_ok = false;
};
struct Options {
    std::string passcode = std::string(32, '0');
    bool list = false;
    bool verify = false;
    bool title_folder = false; // Publish a complete extraction as DIRECTORY/TITLE_ID.
    bool overwrite = false;    // Allow overlaying patch files onto an existing directory.
    std::vector<std::string> only; // Developer verification may restrict the files read.
    std::function<void(std::uint64_t, std::uint64_t)> progress;
    std::function<void(const Summary&)> planned;
};
// Fast inspection of PKG header + param.sfo without extracting any PFS payload.
PkgMeta Inspect(const std::filesystem::path& package, const std::string& passcode = std::string(32, '0'));
// Extract into a new/empty directory (or overlay when options.overwrite == true).
Summary Process(const std::filesystem::path& package, const std::filesystem::path& directory,
                const Options& options = {});
std::filesystem::path EntryPath(const std::string& name);
}
