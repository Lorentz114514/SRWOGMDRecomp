// SPDX-License-Identifier: GPL-2.0-or-later
// SRWOGMDRecomp front-door launcher & windowless --prepare pipeline
// Compliant with RecompLauncher Format 1 specification.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "native_preparer.h"
#include "pkg/archive.h"
#include "ps4rt_version.h"
#include "zhcn_builder.h"

namespace fs = std::filesystem;

namespace {

constexpr int EXIT_OK = 0;
constexpr int EXIT_INVALID_GAME = 10;
constexpr int EXIT_NOT_PREPARED = 11;
constexpr int EXIT_MISSING_RUNTIME = 12;

bool is_supported_title_id(const std::string& id) {
    return id == "CUSA04712" || id == "CUSA04590" || id == "CUSA04713" || id == "CUSA04711";
}

std::string wide_to_utf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), out.data(), n);
    return out;
}

fs::path executable_dir() {
    std::wstring buf(32768, L'\0');
    DWORD len = GetModuleFileNameW(nullptr, buf.data(), DWORD(buf.size()));
    buf.resize(len);
    return fs::path(buf).parent_path();
}

std::wstring get_env_w(const wchar_t* name) {
    DWORD needed = GetEnvironmentVariableW(name, nullptr, 0);
    if (!needed) return {};
    std::wstring val(needed, L'\0');
    DWORD got = GetEnvironmentVariableW(name, val.data(), needed);
    val.resize(got);
    return val;
}

void emit_progress(double ratio, const std::string& msg) {
    if (ratio < 0.0) ratio = 0.0;
    if (ratio > 1.0) ratio = 1.0;
    std::printf("progress %.2f %s\n", ratio, msg.c_str());
    std::fflush(stdout);
}

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(char(c));
                }
        }
    }
    return out;
}

std::string sha256_file(const fs::path& p) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) return {};
    if (BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) < 0) {
        BCryptCloseAlgorithmProvider(alg, 0);
        return {};
    }
    HANDLE fh = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                            FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (fh == INVALID_HANDLE_VALUE) {
        BCryptDestroyHash(hash);
        BCryptCloseAlgorithmProvider(alg, 0);
        return {};
    }
    std::vector<unsigned char> buf(1024 * 1024);
    DWORD rd = 0;
    while (ReadFile(fh, buf.data(), DWORD(buf.size()), &rd, nullptr) && rd > 0) {
        BCryptHashData(hash, buf.data(), rd, 0);
    }
    CloseHandle(fh);
    std::array<unsigned char, 32> digest{};
    BCryptFinishHash(hash, digest.data(), ULONG(digest.size()), 0);
    BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(alg, 0);
    std::ostringstream oss;
    oss << std::hex << std::setfill('0');
    for (unsigned char b : digest) oss << std::setw(2) << unsigned(b);
    return oss.str();
}

void write_file_atomic(const fs::path& target, const std::string& content) {
    fs::create_directories(target.parent_path());
    fs::path tmp = target;
    tmp += L".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) throw std::runtime_error("Cannot open temp file for writing");
        f.write(content.data(), std::streamsize(content.size()));
        f.flush();
        if (!f) throw std::runtime_error("Failed writing temp file");
    }
    if (!MoveFileExW(tmp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp.c_str());
        throw std::runtime_error("Atomic rename failed");
    }
}

std::string fingerprint_input(const fs::path& p) {
    if (p.empty()) return "none";
    std::error_code ec;
    auto canonical = fs::weakly_canonical(p, ec);
    std::string path_s = wide_to_utf8(ec ? p.wstring() : canonical.wstring());
    if (fs::is_regular_file(p, ec)) {
        auto sz = fs::file_size(p, ec);
        auto wt = static_cast<long long>(fs::last_write_time(p, ec).time_since_epoch().count());
        return "file|" + path_s + "|" + std::to_string(sz) + "|" + std::to_string(wt);
    }
    if (fs::is_directory(p, ec)) {
        fs::path eb = p / L"eboot.bin";
        auto sz = fs::exists(eb, ec) ? fs::file_size(eb, ec) : 0;
        auto wt = fs::exists(eb, ec) ? static_cast<long long>(fs::last_write_time(eb, ec).time_since_epoch().count()) : 0LL;
        return "dir|" + path_s + "|" + std::to_string(sz) + "|" + std::to_string(wt);
    }
    return "missing|" + path_s;
}

std::string read_text_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

void copy_directory_tree(const fs::path& src, const fs::path& dst, bool overwrite,
                         double p_start, double p_end, const std::string& label) {
    std::vector<fs::path> files;
    std::uint64_t total_bytes = 0;
    for (auto const& entry : fs::recursive_directory_iterator(src)) {
        if (entry.is_regular_file()) {
            files.push_back(entry.path());
            total_bytes += entry.file_size();
        }
    }
    std::uint64_t done = 0;
    double last_reported = -1.0;
    for (const auto& f : files) {
        auto rel = fs::relative(f, src);
        auto out = dst / rel;
        fs::create_directories(out.parent_path());
        if (overwrite && fs::exists(out)) {
            std::error_code ec;
            fs::remove(out, ec);
        }
        // Try fast hard-link on same NTFS volume, falling back to full copy
        std::error_code link_ec;
        if (!fs::exists(out)) {
            fs::create_hard_link(f, out, link_ec);
        } else {
            link_ec = std::make_error_code(std::errc::file_exists);
        }
        if (link_ec) {
            fs::copy_file(f, out, overwrite ? fs::copy_options::overwrite_existing : fs::copy_options::none);
        }
        done += fs::file_size(f);
        double frac = total_bytes ? double(done) / double(total_bytes) : 1.0;
        double cur = p_start + frac * (p_end - p_start);
        if (cur - last_reported >= 0.02 || done == total_bytes) {
            emit_progress(cur, label);
            last_reported = cur;
        }
    }
}

void ensure_default_settings(const fs::path& ini_path) {
    if (fs::exists(ini_path)) return;
    static const char* kDefaultIni =
        "[Display]\n"
        "Fullscreen=false\n"
        "Resolution=1920x1080\n"
        "TargetFPS=60\n"
        "VSync=true\n"
        "\n"
        "[System]\n"
        "Language=auto\n"
        "\n"
        "[Input]\n"
        "Prompts=auto\n"
        "ConfirmButton=circle\n"
        "\n"
        "[Cheats]\n"
        "Enabled=false\n"
        "\n"
        "[Key]\n"
        "Confirm=Space|J|Mouse0\n"
        "Cancel=Backspace|K|Mouse1\n"
        "Triangle=U|R\n"
        "Square=I|F\n"
        "L1=Q\n"
        "R1=E\n"
        "L2=1\n"
        "R2=3\n"
        "Options=Escape|Enter\n"
        "TouchPad=Tab\n";
    write_file_atomic(ini_path, kDefaultIni);
}

std::map<std::string, std::string> parse_ini(const fs::path& ini_path) {
    std::map<std::string, std::string> kv;
    std::ifstream f(ini_path);
    if (!f) return kv;
    std::string section, line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        auto first = line.find_first_not_of(" \t");
        if (first == std::string::npos) continue;
        line = line.substr(first);
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        if (line.front() == '[' && line.back() == ']') {
            section = line.substr(1, line.size() - 2);
            continue;
        }
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = line.substr(0, eq);
        std::string val = line.substr(eq + 1);
        while (!key.empty() && (key.back() == ' ' || key.back() == '\t')) key.pop_back();
        auto vf = val.find_first_not_of(" \t");
        val = (vf == std::string::npos) ? "" : val.substr(vf);
        std::string full_key = section.empty() ? key : (section + "/" + key);
        kv[full_key] = val;
    }
    return kv;
}

std::string quote_win_arg(const std::wstring& arg) {
    (void)arg;
    return {};
}

std::wstring quote_arg_w(const std::wstring& a) {
    if (!a.empty() && a.find_first_of(L" \t\n\v\"") == std::wstring::npos) return a;
    std::wstring out = L"\"";
    for (size_t i = 0; i < a.size(); ++i) {
        size_t bs = 0;
        while (i < a.size() && a[i] == L'\\') { ++bs; ++i; }
        if (i == a.size()) {
            out.append(bs * 2, L'\\');
            break;
        } else if (a[i] == L'"') {
            out.append(bs * 2 + 1, L'\\');
            out.push_back(L'"');
        } else {
            out.append(bs, L'\\');
            out.push_back(a[i]);
        }
    }
    out.push_back(L'"');
    return out;
}

struct PrepareArgs {
    fs::path game;
    fs::path update;
    fs::path data;
    std::string passcode = std::string(32, '0');
    bool force = false;
    bool check_imports = false;
};

void ensure_data_layout(const fs::path& data_dir) {
    fs::create_directories(data_dir / L"saves");
    fs::create_directories(data_dir / L"logs");
    fs::create_directories(data_dir / L"cache");
    ensure_default_settings(data_dir / L"settings.ini");
}

int run_prepare(const PrepareArgs& args) {
    const fs::path build_dir = args.data / L"build";
    const fs::path stamp_path = build_dir / L"build-stamp.json";
    const fs::path manifest_path = build_dir / L"source-inputs.json";
    const fs::path eboot_path = build_dir / L"eboot.bin";
    const fs::path sfo_path = build_dir / L"sce_sys" / L"param.sfo";

    emit_progress(0.02, "Validating game input (Title ID & package header)");

    auto wrong_input = [](const char* slot, const char* reason) {
        std::cout << "wrong-input " << slot << " " << reason << "\n" << std::flush;
    };

    // Fast keeps_copy=true incremental update path when --game is omitted!
    if (args.game.empty()) {
        if (!fs::exists(eboot_path) || !fs::exists(sfo_path)) {
            std::fprintf(stderr, "ERROR: --game was not provided and no existing prepared game exists in %s\n",
                         wide_to_utf8(build_dir.wstring()).c_str());
            wrong_input("game", "No game dump or prepared build found.");
            return EXIT_INVALID_GAME;
        }
        std::string title_id = ps4rt::title_id_from_sfo(sfo_path);
        if (!is_supported_title_id(title_id)) {
            std::fprintf(stderr, "ERROR: Unsupported Title ID '%s' (expected CUSA04712, CUSA04590, CUSA04713, or CUSA04711)\n",
                         title_id.c_str());
            wrong_input("game", "Unsupported Title ID.");
            return EXIT_INVALID_GAME;
        }
        std::error_code ec;
        fs::remove(stamp_path, ec);
        emit_progress(0.40, "Refreshing linked boot image from existing game copy");
        ps4rt::prepare_title(build_dir, build_dir, [](const std::wstring&) {});
        std::string app_ver = "01.00";
        try { app_ver = ps4rt::string_from_sfo(sfo_path, "APP_VER"); } catch (...) {}
        bool has_101 = fs::exists(build_dir / L"PATCH" / L"Patch0101.psarc") || app_ver == "01.01";
        std::string eb_sha = sha256_file(eboot_path);
        std::ostringstream stamp;
        stamp << "{\n"
              << "  \"format\": 1,\n"
              << "  \"runtime_version\": \"" << PS4RT_VERSION_STRING << "\",\n"
              << "  \"title_id\": \"" << json_escape(title_id) << "\",\n"
              << "  \"app_ver\": \"" << json_escape(app_ver) << "\",\n"
              << "  \"has_update_101\": " << (has_101 ? "true" : "false") << ",\n"
              << "  \"eboot_sha256\": \"" << eb_sha << "\"\n"
              << "}\n";
        ensure_data_layout(args.data);
        write_file_atomic(stamp_path, stamp.str());
        emit_progress(1.00, "Build complete");
        return EXIT_OK;
    }

    // Validate base game input
    if (!fs::exists(args.game)) {
        std::fprintf(stderr, "ERROR: Game input not found: %s\n", wide_to_utf8(args.game.wstring()).c_str());
        wrong_input("game", "Game file or folder not found.");
        return EXIT_INVALID_GAME;
    }

    const bool game_is_dir = fs::is_directory(args.game);
    std::string base_title_id;
    std::string base_app_ver = "01.00";
    if (game_is_dir) {
        if (!fs::exists(args.game / L"eboot.bin")) {
            std::fprintf(stderr, "ERROR: Selected folder does not contain eboot.bin (expected decrypted CUSA04712/CUSA04590/CUSA04713/CUSA04711 folder)\n");
            wrong_input("game", "Missing eboot.bin in selected folder.");
            return EXIT_INVALID_GAME;
        }
        fs::path in_sfo = args.game / L"sce_sys" / L"param.sfo";
        if (fs::exists(in_sfo)) {
            base_title_id = ps4rt::title_id_from_sfo(in_sfo);
            try { base_app_ver = ps4rt::string_from_sfo(in_sfo, "APP_VER"); } catch (...) {}
            std::string cat;
            try { cat = ps4rt::string_from_sfo(in_sfo, "CATEGORY"); } catch (...) {}
            if (cat == "gp") {
                std::fprintf(stderr, "ERROR: Selected --game folder is an update patch (CATEGORY=gp), not the base game. Select the base game folder for --game and the patch for --update.\n");
                wrong_input("game", "Selected folder is an update patch, not base game.");
                return EXIT_INVALID_GAME;
            }
        } else {
            base_title_id = "CUSA04712";
        }
        if (!fs::exists(args.game / L"archive" / L"common.psarc") && !fs::exists(args.game / L"Dat")) {
            std::fprintf(stderr, "ERROR: Selected --game folder is missing base game archives (archive/common.psarc). Please select a complete base game dump, not an update-only folder.\n");
            wrong_input("game", "Incomplete base game folder (missing archive/common.psarc).");
            return EXIT_INVALID_GAME;
        }
    } else {
        try {
            auto meta = HmvPkg::Inspect(args.game, args.passcode);
            base_title_id = meta.title_id;
            if (!meta.app_ver.empty()) base_app_ver = meta.app_ver;
            if (!is_supported_title_id(base_title_id)) {
                std::fprintf(stderr, "ERROR: Unsupported game PKG Title ID '%s'. Expected CUSA04712, CUSA04590, CUSA04713, or CUSA04711.\n",
                             base_title_id.c_str());
                wrong_input("game", "Unsupported game PKG Title ID.");
                return EXIT_INVALID_GAME;
            }
            if (!meta.passcode_ok) {
                std::fprintf(stderr, "ERROR: Retail-encrypted PKG cannot be unpacked directly without a passcode. Please dump a decrypted game folder from your PS4 or supply a valid FPKG.\n");
                wrong_input("game", "Retail-encrypted PKG cannot be unpacked without passcode.");
                return EXIT_INVALID_GAME;
            }
            if (meta.category == "gp") {
                std::fprintf(stderr, "ERROR: Selected --game file is an update patch PKG (CATEGORY=gp), not the base game (CATEGORY=gd). Select the base game PKG for --game and the patch for --update.\n");
                wrong_input("game", "Selected file is an update patch PKG, not base game.");
                return EXIT_INVALID_GAME;
            }
        } catch (const std::exception& e) {
            std::fprintf(stderr, "ERROR: Invalid game package (%s). Expected CUSA04712, CUSA04590, CUSA04713, or CUSA04711.\n", e.what());
            wrong_input("game", "Invalid PS4 PKG header or corrupted file.");
            return EXIT_INVALID_GAME;
        }
    }

    if (!is_supported_title_id(base_title_id)) {
        std::fprintf(stderr, "ERROR: Unsupported game Title ID '%s'. Expected CUSA04712, CUSA04590, CUSA04713, or CUSA04711.\n",
                     base_title_id.c_str());
        wrong_input("game", "Unsupported Title ID.");
        return EXIT_INVALID_GAME;
    }

    // Validate optional update input
    const bool has_update = !args.update.empty();
    bool update_is_dir = false;
    if (has_update) {
        if (!fs::exists(args.update)) {
            std::fprintf(stderr, "ERROR: Update input not found: %s\n", wide_to_utf8(args.update.wstring()).c_str());
            wrong_input("update", "Update file or folder not found.");
            return EXIT_INVALID_GAME;
        }
        update_is_dir = fs::is_directory(args.update);
        if (!update_is_dir) {
            try {
                auto umeta = HmvPkg::Inspect(args.update, args.passcode);
                if (!umeta.title_id.empty() && umeta.title_id != base_title_id) {
                    std::fprintf(stderr, "ERROR: Update PKG Title ID '%s' does not match base game '%s'.\n",
                                 umeta.title_id.c_str(), base_title_id.c_str());
                    wrong_input("update", "Update Title ID does not match base game.");
                    return EXIT_INVALID_GAME;
                }
                if (!umeta.passcode_ok) {
                    std::fprintf(stderr, "ERROR: Update PKG passcode invalid or retail-encrypted.\n");
                    wrong_input("update", "Update PKG passcode invalid or retail-encrypted.");
                    return EXIT_INVALID_GAME;
                }
            } catch (const std::exception& e) {
                std::fprintf(stderr, "ERROR: Invalid update package (%s).\n", e.what());
                wrong_input("update", "Invalid PS4 update PKG.");
                return EXIT_INVALID_GAME;
            }
        }
    }

    const std::string cur_fp = fingerprint_input(args.game) + "\n" + fingerprint_input(args.update) + "\n";

    // Incremental fast-update check when inputs match previously extracted build
    if (!args.force && fs::exists(manifest_path) && fs::exists(eboot_path) &&
        fs::exists(build_dir / L"archive" / L"battle.psarc") &&
        read_text_file(manifest_path) == cur_fp) {
        std::error_code ec;
        fs::remove(stamp_path, ec);
        emit_progress(0.50, "Existing game assets verified; refreshing linked boot image");
        ps4rt::prepare_title(build_dir, build_dir, [](const std::wstring&) {});
        std::string app_ver = base_app_ver;
        try { app_ver = ps4rt::string_from_sfo(sfo_path, "APP_VER"); } catch (...) {}
        bool has_101 = has_update || fs::exists(build_dir / L"PATCH" / L"Patch0101.psarc") || app_ver == "01.01";
        std::string eb_sha = sha256_file(eboot_path);
        std::ostringstream stamp;
        stamp << "{\n"
              << "  \"format\": 1,\n"
              << "  \"runtime_version\": \"" << PS4RT_VERSION_STRING << "\",\n"
              << "  \"title_id\": \"" << json_escape(base_title_id) << "\",\n"
              << "  \"app_ver\": \"" << json_escape(app_ver) << "\",\n"
              << "  \"has_update_101\": " << (has_101 ? "true" : "false") << ",\n"
              << "  \"eboot_sha256\": \"" << eb_sha << "\"\n"
              << "}\n";
        ensure_data_layout(args.data);
        write_file_atomic(stamp_path, stamp.str());
        emit_progress(1.00, "Build complete");
        return EXIT_OK;
    }

    // Full clean extraction: delete completion stamp FIRST for atomicity
    {
        std::error_code ec;
        fs::remove(stamp_path, ec);
        if (fs::exists(build_dir, ec)) {
            fs::remove_all(build_dir, ec);
        }
        fs::create_directories(build_dir);
    }

    const double base_end = has_update ? 0.55 : 0.88;
    emit_progress(0.05, "Extracting base game archives");
    if (game_is_dir) {
        copy_directory_tree(args.game, build_dir, true, 0.05, base_end, "Copying base game files");
    } else {
        HmvPkg::Options opt;
        opt.passcode = args.passcode;
        opt.overwrite = true;
        double last_p = 0.05;
        opt.progress = [&](std::uint64_t done, std::uint64_t total) {
            if (!total) return;
            double p = 0.05 + (double(done) / double(total)) * (base_end - 0.05);
            if (p - last_p >= 0.02 || done == total) {
                emit_progress(p, "Extracting base game archives");
                last_p = p;
            }
        };
        HmvPkg::Process(args.game, build_dir, opt);
    }

    if (has_update) {
        emit_progress(0.56, "Applying v1.01 update package");
        if (update_is_dir) {
            copy_directory_tree(args.update, build_dir, true, 0.56, 0.90, "Applying update files");
        } else {
            HmvPkg::Options opt;
            opt.passcode = args.passcode;
            opt.overwrite = true;
            double last_p = 0.56;
            opt.progress = [&](std::uint64_t done, std::uint64_t total) {
                if (!total) return;
                double p = 0.56 + (double(done) / double(total)) * (0.90 - 0.56);
                if (p - last_p >= 0.02 || done == total) {
                    emit_progress(p, "Applying v1.01 update package");
                    last_p = p;
                }
            };
            HmvPkg::Process(args.update, build_dir, opt);
        }
    }

    emit_progress(0.92, "Linking native x86-64 boot image (eboot.bin + libc + libSceFios2)");
    ps4rt::prepare_title(build_dir, build_dir, [](const std::wstring&) {});

    emit_progress(0.97, "Finalizing build metadata");
    std::string final_app_ver = base_app_ver;
    try { final_app_ver = ps4rt::string_from_sfo(sfo_path, "APP_VER"); } catch (...) {}
    bool has_101 = has_update || fs::exists(build_dir / L"PATCH" / L"Patch0101.psarc") || final_app_ver == "01.01";
    std::string eb_sha = sha256_file(eboot_path);

    write_file_atomic(manifest_path, cur_fp);

    std::ostringstream stamp;
    stamp << "{\n"
          << "  \"format\": 1,\n"
          << "  \"runtime_version\": \"" << PS4RT_VERSION_STRING << "\",\n"
          << "  \"title_id\": \"" << json_escape(base_title_id) << "\",\n"
          << "  \"app_ver\": \"" << json_escape(final_app_ver) << "\",\n"
          << "  \"has_update_101\": " << (has_101 ? "true" : "false") << ",\n"
          << "  \"eboot_sha256\": \"" << eb_sha << "\"\n"
          << "}\n";
    ensure_data_layout(args.data);

    // Write completion stamp as the VERY LAST atomic operation!
    write_file_atomic(stamp_path, stamp.str());

    emit_progress(1.00, "Build complete");
    return EXIT_OK;
}

int run_game(const fs::path& data_dir, bool check_imports, bool cpu_only) {
    const fs::path build_dir = data_dir / L"build";
    const fs::path stamp_path = build_dir / L"build-stamp.json";
    const fs::path boot_path = build_dir / L"boot-linked.bin";
    const fs::path content_path = build_dir / L"content.bin";

    if (!fs::exists(stamp_path) || !fs::exists(boot_path)) {
        std::fprintf(stderr, "ERROR: Game files not prepared yet in %s. Run Set Up (--prepare) first.\n",
                     wide_to_utf8(build_dir.wstring()).c_str());
        return EXIT_NOT_PREPARED;
    }

    if (!cpu_only) {
        HMODULE vk = LoadLibraryW(L"vulkan-1.dll");
        if (!vk) {
            std::fprintf(stderr, "ERROR: Missing required Vulkan 1.3 runtime (vulkan-1.dll). Update your GPU driver.\n");
            return EXIT_MISSING_RUNTIME;
        }
        FreeLibrary(vk);
    }

    // Ensure persistent writable directories live strictly inside {data}
    ensure_data_layout(data_dir);
    const fs::path ini_path = data_dir / L"settings.ini";

    auto cfg = parse_ini(ini_path);
    const std::wstring exe_dir = executable_dir().wstring();

    // Locate runtime worker in <ExeDir>\bin\srwogmd_runtime.exe or <ExeDir>\srwogmd_runtime.exe
    fs::path runtime_exe = fs::path(exe_dir) / L"bin" / L"srwogmd_runtime.exe";
    if (!fs::exists(runtime_exe)) {
        runtime_exe = fs::path(exe_dir) / L"srwogmd_runtime.exe";
    }
    if (!fs::exists(runtime_exe)) {
        std::fprintf(stderr, "ERROR: Missing runtime binary srwogmd_runtime.exe.\n");
        return EXIT_MISSING_RUNTIME;
    }

    // Propagate settings and RecompLauncher hints via environment variables
    const std::wstring rl_mode = get_env_w(L"RECOMPLAUNCHER_MODE");
    const std::wstring rl_pad = get_env_w(L"RECOMPLAUNCHER_PAD");

    bool fullscreen = (cfg["Display/Fullscreen"] == "true" || cfg["Display/Fullscreen"] == "1");
    if (rl_mode == L"bigpicture" && cfg.find("Display/Fullscreen") == cfg.end()) {
        fullscreen = true;
    }
    if (rl_mode == L"bigpicture" && cfg["Display/Fullscreen"] == "false") {
        // Honour bigpicture fullscreen default when RecompLauncher starts in Big Picture mode
        fullscreen = true;
    }

    auto set_env_utf8 = [](const wchar_t* k, const std::string& v) {
        SetEnvironmentVariableW(k, utf8_to_wide(v).c_str());
    };

    // Determine Title ID for automatic language selection (CUSA04712 -> Traditional Chinese = 10)
    std::string title_id = "CUSA04712";
    try {
        fs::path sfo = build_dir / L"sce_sys" / L"param.sfo";
        if (fs::exists(sfo)) title_id = ps4rt::title_id_from_sfo(sfo);
    } catch (...) {}

    const std::string lang_cfg = cfg["System/Language"].empty() ? "auto" : cfg["System/Language"];
    int orbis_lang = 10; // SCE_SYSTEM_PARAM_LANG_CHINESE_T
    if (lang_cfg == "zh-TW" || lang_cfg == "zh-HK") orbis_lang = 10;
    else if (lang_cfg == "zh-CN") orbis_lang = 11;
    else if (lang_cfg == "ja") orbis_lang = 0;
    else if (lang_cfg == "ko") orbis_lang = 9;
    else if (lang_cfg == "en") orbis_lang = 1;
    else {
        if (title_id == "CUSA04590") orbis_lang = 0;
        else if (title_id == "CUSA04713") orbis_lang = 1;
        else if (title_id == "CUSA04711") orbis_lang = 9;
        else orbis_lang = 10;
    }

    const bool native_cross_confirm = (title_id == "CUSA04711");
    const std::string confirm_btn = cfg["Input/ConfirmButton"].empty() ? "circle" : cfg["Input/ConfirmButton"];
    const int enter_assign = (confirm_btn == "cross") ? 1 : 0; // 0 = Circle (Asia), 1 = Cross (West)
    const bool want_swap_confirm = ((enter_assign == 1) != native_cross_confirm);

    // Non-destructively merge RecompLauncher settings into {data}/cache/ps4rt_gpu.ini so in-game
    // Insert/F1 overlay settings (anisotropy, FXAA, sharpening, resolution, etc.) are NEVER wiped.
    const fs::path gpu_ini = data_dir / L"cache" / L"ps4rt_gpu.ini";
    const std::string res_str = cfg["Display/Resolution"].empty() ? "1920x1080" : cfg["Display/Resolution"];
    const std::string fps_str = cfg["Display/TargetFPS"].empty() ? "60" : cfg["Display/TargetFPS"];
    const int fps_num = (fps_str == "Unlimited" || fps_str == "0") ? 0 : std::atoi(fps_str.c_str());
    const bool vsync_on = (cfg["Display/VSync"] != "false" && cfg["Display/VSync"] != "0");
    const bool async_shaders = (cfg["Display/AsyncShaders"] == "true" || cfg["Display/AsyncShaders"] == "1");
    int master_vol = cfg["Audio/MasterVolume"].empty() ? 100 : std::atoi(cfg["Audio/MasterVolume"].c_str());
    if (master_vol < 0) master_vol = 0;
    if (master_vol > 200) master_vol = 200;
    {
        std::error_code ec;
        const bool has_settings_ini = fs::exists(ini_path, ec);
        const bool has_gpu_ini = fs::exists(gpu_ini, ec);
        bool launcher_newer = !has_gpu_ini;
        if (has_settings_ini && has_gpu_ini) {
            auto t_ini = fs::last_write_time(ini_path, ec);
            auto t_gpu = fs::last_write_time(gpu_ini, ec);
            if (!ec && t_ini > t_gpu) launcher_newer = true;
        }

        // Preserve all existing key=value lines from ps4rt_gpu.ini
        std::vector<std::pair<std::string, std::string>> gpu_entries;
        std::unordered_map<std::string, size_t> gpu_index;
        auto set_gpu_key = [&](const std::string& k, const std::string& v) {
            auto it = gpu_index.find(k);
            if (it != gpu_index.end()) {
                gpu_entries[it->second].second = v;
            } else {
                gpu_index[k] = gpu_entries.size();
                gpu_entries.emplace_back(k, v);
            }
        };
        if (has_gpu_ini) {
            std::ifstream gf(gpu_ini, std::ios::binary);
            std::string line;
            while (std::getline(gf, line)) {
                while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
                if (line.empty() || line[0] == '#') continue;
                auto eq = line.find('=');
                if (eq == std::string::npos) continue;
                set_gpu_key(line.substr(0, eq), line.substr(eq + 1));
            }
        }

        bool modified = !has_gpu_ini;
        if (!has_gpu_ini || (has_settings_ini && launcher_newer)) {
            if (!has_gpu_ini || cfg.find("Display/Fullscreen") != cfg.end() || rl_mode == L"bigpicture") {
                set_gpu_key("display_mode", fullscreen ? "borderless" : "windowed");
            }
            if (!has_gpu_ini || cfg.find("Display/Resolution") != cfg.end()) {
                set_gpu_key("output_res", res_str);
                set_gpu_key("render_resolution", res_str);
            }
            if (!has_gpu_ini || cfg.find("Display/VSync") != cfg.end()) {
                set_gpu_key("vsync", vsync_on ? "1" : "0");
            }
            if (!has_gpu_ini || cfg.find("Display/TargetFPS") != cfg.end()) {
                set_gpu_key("fps_limit", std::to_string(fps_num));
            }
            if (!has_gpu_ini || cfg.find("Display/AsyncShaders") != cfg.end()) {
                set_gpu_key("async_shaders", async_shaders ? "1" : "0");
            }
            if (!has_gpu_ini || cfg.find("Audio/MasterVolume") != cfg.end()) {
                set_gpu_key("master_volume", std::to_string(master_vol));
            }
            if (!has_gpu_ini || cfg.find("Input/ConfirmButton") != cfg.end()) {
                set_gpu_key("swap_confirm", want_swap_confirm ? "1" : "0");
            }
            modified = true;
        } else {
            // Seed newly added v1.2.3 keys into older ps4rt_gpu.ini files without overwriting user tweaks
            if (gpu_index.find("master_volume") == gpu_index.end()) {
                set_gpu_key("master_volume", std::to_string(master_vol));
                modified = true;
            }
            if (gpu_index.find("swap_confirm") == gpu_index.end()) {
                set_gpu_key("swap_confirm", want_swap_confirm ? "1" : "0");
                modified = true;
            }
        }

        if (modified) {
            std::ostringstream gini;
            for (const auto& [k, v] : gpu_entries) {
                gini << k << "=" << v << "\n";
            }
            write_file_atomic(gpu_ini, gini.str());
        }
    }

    // Strict {data} isolation for ps4rtgpu, saves, cache, logs
    set_env_utf8(L"PS4RT_CONFIG", wide_to_utf8(gpu_ini.wstring()));
    set_env_utf8(L"PS4RT_SAVEDATA_ROOT", wide_to_utf8((data_dir / L"saves").wstring()));
    set_env_utf8(L"PS4RT_GPU_USER_DIR", wide_to_utf8((data_dir / L"cache").wstring()));
    set_env_utf8(L"PS4RT_LANGUAGE", std::to_string(orbis_lang));
    set_env_utf8(L"SRWOGMD_ENTER_BUTTON", std::to_string(enter_assign));
    set_env_utf8(L"SRWOGMD_NATIVE_CROSS", native_cross_confirm ? "1" : "0");
    set_env_utf8(L"SRWOGMD_DATA_DIR", wide_to_utf8(data_dir.wstring()));
    set_env_utf8(L"SRWOGMD_GUIDE_TSV", wide_to_utf8((fs::path(exe_dir) / L"srwogmd_guide.tsv").wstring()));
    set_env_utf8(L"SRWOGMD_SETTINGS_INI", wide_to_utf8(ini_path.wstring()));
    set_env_utf8(L"SRWOGMD_FULLSCREEN", fullscreen ? "1" : "0");
    set_env_utf8(L"SRWOGMD_RESOLUTION", res_str);
    set_env_utf8(L"SRWOGMD_TARGET_FPS", fps_str);
    set_env_utf8(L"SRWOGMD_VSYNC", vsync_on ? "1" : "0");
    set_env_utf8(L"SRWOGMD_LANGUAGE", lang_cfg);
    set_env_utf8(L"SRWOGMD_PROMPTS", cfg["Input/Prompts"].empty() ? "auto" : cfg["Input/Prompts"]);
    set_env_utf8(L"SRWOGMD_CONFIRM_BTN", confirm_btn);
    set_env_utf8(L"SRWOGMD_CHEATS_ENABLED", (cfg["Cheats/Enabled"] == "true" || cfg["Cheats/Enabled"] == "1") ? "1" : "0");

    if (lang_cfg == "zh-CN") {
        fs::path zhcn_psarc;
        if (srwogmd::ensure_zhcn_psarc(fs::path(exe_dir), data_dir, build_dir, zhcn_psarc) &&
            fs::exists(zhcn_psarc)) {
            set_env_utf8(L"SRWOGMD_ZHCN_PSARC", wide_to_utf8(zhcn_psarc.wstring()));
        } else {
            std::fprintf(stderr, "WARNING: Failed to build Simplified Chinese cache; falling back to Traditional Chinese.\n");
            SetEnvironmentVariableW(L"SRWOGMD_ZHCN_PSARC", nullptr);
        }
    } else {
        SetEnvironmentVariableW(L"SRWOGMD_ZHCN_PSARC", nullptr);
    }

    // Auto-migrate legacy v1.2.0/v1.2.1 0-based Mouse0..Mouse4 bindings to RecompLauncher 1-based mouse1..mouse5
    bool legacy_zero_based_mouse = false;
    for (const auto& [k, v] : cfg) {
        if (k.rfind("Key/", 0) == 0 && (v.find("Mouse0") != std::string::npos || v.find("mouse0") != std::string::npos)) {
            legacy_zero_based_mouse = true;
            break;
        }
    }
    auto migrate_mouse_tokens = [&](const std::string& val) -> std::string {
        if (!legacy_zero_based_mouse || val.empty()) return val;
        std::string out;
        size_t pos = 0;
        while (pos <= val.size()) {
            size_t sep = val.find('|', pos);
            std::string tok = (sep == std::string::npos) ? val.substr(pos) : val.substr(pos, sep - pos);
            std::string lo = tok;
            for (char& ch : lo) ch = char(std::tolower(static_cast<unsigned char>(ch)));
            if (lo == "mouse0") tok = "mouse1";
            else if (lo == "mouse1") tok = "mouse2";
            else if (lo == "mouse2") tok = "mouse3";
            else if (lo == "mouse3") tok = "mouse4";
            else if (lo == "mouse4") tok = "mouse5";
            if (!out.empty()) out.push_back('|');
            out += tok;
            if (sep == std::string::npos) break;
            pos = sep + 1;
        }
        return out;
    };

    // Pass custom keyboard/mouse bindings from settings.ini to runtime_pad
    for (const auto& [k, envk] : std::vector<std::pair<std::string, const wchar_t*>>{
             {"Key/Confirm", L"SRWOGMD_KEY_CONFIRM"},
             {"Key/Cancel", L"SRWOGMD_KEY_CANCEL"},
             {"Key/Triangle", L"SRWOGMD_KEY_TRIANGLE"},
             {"Key/Square", L"SRWOGMD_KEY_SQUARE"},
             {"Key/L1", L"SRWOGMD_KEY_L1"},
             {"Key/R1", L"SRWOGMD_KEY_R1"},
             {"Key/L2", L"SRWOGMD_KEY_L2"},
             {"Key/R2", L"SRWOGMD_KEY_R2"},
             {"Key/L3", L"SRWOGMD_KEY_L3"},
             {"Key/R3", L"SRWOGMD_KEY_R3"},
             {"Key/Options", L"SRWOGMD_KEY_OPTIONS"},
             {"Key/TouchPad", L"SRWOGMD_KEY_TOUCHPAD"},
             {"Key/QuickSkip", L"SRWOGMD_KEY_QUICKSKIP"},
             {"Key/DpadUp", L"SRWOGMD_KEY_UP"},
             {"Key/DpadDown", L"SRWOGMD_KEY_DOWN"},
             {"Key/DpadLeft", L"SRWOGMD_KEY_LEFT"},
             {"Key/DpadRight", L"SRWOGMD_KEY_RIGHT"},
             {"Key/LStickUp", L"SRWOGMD_KEY_LS_UP"},
             {"Key/LStickDown", L"SRWOGMD_KEY_LS_DOWN"},
             {"Key/LStickLeft", L"SRWOGMD_KEY_LS_LEFT"},
             {"Key/LStickRight", L"SRWOGMD_KEY_LS_RIGHT"},
             {"Key/RStickUp", L"SRWOGMD_KEY_RS_UP"},
             {"Key/RStickDown", L"SRWOGMD_KEY_RS_DOWN"},
             {"Key/RStickLeft", L"SRWOGMD_KEY_RS_LEFT"},
             {"Key/RStickRight", L"SRWOGMD_KEY_RS_RIGHT"}}) {
        auto it = cfg.find(k);
        if (it != cfg.end()) set_env_utf8(envk, it->second.empty() ? "none" : migrate_mouse_tokens(it->second));
    }
    if (get_env_w(L"PS4RT_PREP_WORKERS").empty()) {
        set_env_utf8(L"PS4RT_PREP_WORKERS", "0");
    }
    if (!rl_pad.empty()) SetEnvironmentVariableW(L"RECOMPLAUNCHER_PAD", rl_pad.c_str());

    // Map Input/Prompts (or RECOMPLAUNCHER_PAD when auto) -> PS4RT_GLYPHS
    std::string prompts = cfg["Input/Prompts"].empty() ? "auto" : cfg["Input/Prompts"];
    if (prompts == "auto" && !rl_pad.empty()) {
        std::string rp = wide_to_utf8(rl_pad);
        std::transform(rp.begin(), rp.end(), rp.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        if (rp.find("xbox") != std::string::npos) prompts = "xbox";
        else if (rp.find("switch") != std::string::npos || rp.find("nintendo") != std::string::npos) prompts = "nintendo";
        else if (rp.find("playstation") != std::string::npos || rp.find("ps") != std::string::npos || rp.find("dual") != std::string::npos) prompts = "playstation";
    }
    if (prompts == "switch") prompts = "nintendo";
    if (prompts == "xbox" || prompts == "nintendo" || prompts == "playstation" || prompts == "keyboard") {
        set_env_utf8(L"PS4RT_GLYPHS", prompts);
    }

    // Prepend <ExeDir>\bin to PATH so packaged builds work even with empty system PATH
    std::wstring cur_path = get_env_w(L"PATH");
    std::wstring bin_dir = (fs::path(exe_dir) / L"bin").wstring();
    std::wstring new_path = bin_dir + L";" + exe_dir + (cur_path.empty() ? L"" : (L";" + cur_path));
    SetEnvironmentVariableW(L"PATH", new_path.c_str());

    // Build command line for srwogmd_runtime.exe
    std::wstring cmd = quote_arg_w(runtime_exe.wstring())
        + L" " + quote_arg_w(boot_path.wstring())
        + L" --app0 " + quote_arg_w(build_dir.wstring())
        + L" --user " + quote_arg_w(data_dir.wstring());
    if (fs::exists(content_path)) {
        cmd += L" --content-profile " + quote_arg_w(content_path.wstring());
    }
    if (check_imports) cmd += L" --check-imports";
    if (cpu_only) cmd += L" --cpu-only";

    // Bind child runtime to Win32 Job Object so closing/killing launcher never leaves zombies
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli{};
        jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli));
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    HANDLE log_file = INVALID_HANDLE_VALUE;
    const bool console_log = check_imports || !get_env_w(L"SRWOGMD_CONSOLE_LOG").empty();
    if (!console_log) {
        SECURITY_ATTRIBUTES sa{};
        sa.nLength = sizeof(sa);
        sa.bInheritHandle = TRUE;
        const fs::path log_path = data_dir / L"logs" / L"srwogmd.log";
        const fs::path prev_log_path = data_dir / L"logs" / L"srwogmd.prev.log";
        // Preserve the previous session's log so a crash report captured after restarting still has it.
        std::error_code log_ec;
        if (fs::is_regular_file(log_path, log_ec) && fs::file_size(log_path, log_ec) > 0) {
            MoveFileExW(log_path.c_str(), prev_log_path.c_str(), MOVEFILE_REPLACE_EXISTING);
        }
        log_file = CreateFileW(log_path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (log_file != INVALID_HANDLE_VALUE) {
            SYSTEMTIME st{};
            GetSystemTime(&st);
            char header[160]{};
            int hlen = std::snprintf(
                header, sizeof(header),
                "SRWOGMDRecomp v%s launch (UTC %04u-%02u-%02u %02u:%02u:%02u)\r\n",
                PS4RT_VERSION_STRING, st.wYear, st.wMonth, st.wDay,
                st.wHour, st.wMinute, st.wSecond);
            if (hlen > 0) {
                DWORD written = 0;
                WriteFile(log_file, header, DWORD(hlen), &written, nullptr);
            }
            si.dwFlags = STARTF_USESTDHANDLES;
            si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
            si.hStdOutput = log_file;
            si.hStdError = log_file;
        }
    }

    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> cmd_buf(cmd.begin(), cmd.end());
    cmd_buf.push_back(L'\0');

    if (!CreateProcessW(runtime_exe.c_str(), cmd_buf.data(), nullptr, nullptr, TRUE,
                        CREATE_SUSPENDED, nullptr, data_dir.c_str(), &si, &pi)) {
        DWORD err = GetLastError();
        std::fprintf(stderr, "ERROR: Failed to start srwogmd_runtime.exe (Win32 error %lu).\n", err);
        if (log_file != INVALID_HANDLE_VALUE) CloseHandle(log_file);
        if (job) CloseHandle(job);
        return EXIT_MISSING_RUNTIME;
    }

    if (job) AssignProcessToJobObject(job, pi.hProcess);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    if (log_file != INVALID_HANDLE_VALUE) CloseHandle(log_file);

    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exit_code = 0;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hProcess);
    if (job) CloseHandle(job);

    return int(exit_code);
}

void print_help() {
    std::printf(
        "SRWOGMDRecomp v%s — Super Robot Wars OG: The Moon Dwellers Native PC Runtime\n"
        "Usage:\n"
        "  SRWOGMDRecomp.exe --prepare --game=<pkg|folder> [--update=<pkg|folder>] [--data=<dir>] [--force]\n"
        "  SRWOGMDRecomp.exe [--data=<dir>] [--check-imports] [--cpu-only]\n"
        "\n"
        "Data directory resolution priority:\n"
        "  1. --data=<path> (or --data <path>)\n"
        "  2. RECOMPLAUNCHER_DATA environment variable\n"
        "  3. <ExecutableDir>/recompdata (standalone fallback)\n",
        PS4RT_VERSION_STRING);
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    setvbuf(stdout, nullptr, _IONBF, 0);

    bool prepare_mode = false;
    bool build_zhcn_mode = false;
    bool check_imports = false;
    bool cpu_only = false;
    PrepareArgs pargs;

    auto extract_val = [&](int& i, const std::wstring& arg, const std::wstring& prefix) -> std::wstring {
        if (arg.size() >= prefix.size() && arg.compare(0, prefix.size(), prefix) == 0) {
            return arg.substr(prefix.size());
        }
        if (i + 1 < argc) return argv[++i];
        return {};
    };

    for (int i = 1; i < argc; ++i) {
        std::wstring a = argv[i];
        if (a == L"--help" || a == L"-h") {
            print_help();
            return EXIT_OK;
        } else if (a == L"--version") {
            std::printf("SRWOGMDRecomp %s\n", PS4RT_VERSION_STRING);
            return EXIT_OK;
        } else if (a == L"--prepare") {
            prepare_mode = true;
        } else if (a == L"--build-zhcn") {
            build_zhcn_mode = true;
        } else if (a == L"--force") {
            pargs.force = true;
        } else if (a == L"--check-imports") {
            check_imports = true;
        } else if (a == L"--cpu-only") {
            cpu_only = true;
        } else if (a == L"--game" || a.rfind(L"--game=", 0) == 0) {
            pargs.game = fs::path(extract_val(i, a, L"--game="));
        } else if (a == L"--update" || a.rfind(L"--update=", 0) == 0) {
            pargs.update = fs::path(extract_val(i, a, L"--update="));
        } else if (a == L"--data" || a.rfind(L"--data=", 0) == 0) {
            pargs.data = fs::path(extract_val(i, a, L"--data="));
        } else if (a == L"--passcode" || a.rfind(L"--passcode=", 0) == 0) {
            pargs.passcode = wide_to_utf8(extract_val(i, a, L"--passcode="));
        } else {
            std::fprintf(stderr, "Unknown option: %s\n", wide_to_utf8(a).c_str());
            return 1;
        }
    }

    // Resolve {data} priority: --data > RECOMPLAUNCHER_DATA > <ExeDir>/recompdata
    if (pargs.data.empty()) {
        std::wstring env_data = get_env_w(L"RECOMPLAUNCHER_DATA");
        if (!env_data.empty()) {
            pargs.data = fs::path(env_data);
        } else {
            pargs.data = executable_dir() / L"recompdata";
        }
    }

    try {
        if (prepare_mode) {
            return run_prepare(pargs);
        }
        if (build_zhcn_mode) {
            fs::path zhcn_psarc;
            if (!srwogmd::ensure_zhcn_psarc(executable_dir(), pargs.data, pargs.data / L"build",
                                            zhcn_psarc, pargs.force)) {
                return 1;
            }
            return EXIT_OK;
        }
        return run_game(pargs.data, check_imports, cpu_only);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "ERROR: %s\n", e.what());
        return prepare_mode ? EXIT_INVALID_GAME : 1;
    }
}
