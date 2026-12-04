// SPDX-License-Identifier: GPL-2.0-or-later
// Clean-room BYOG Simplified Chinese (zh-CN) PSARC builder & FTTF font atlas extender
// for SRWOGMDRecomp (PS4 CUSA04712 v1.00 / v1.01).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include "zhcn_builder.h"

#include <windows.h>
#include <bcrypt.h>
#include <miniz.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace srwogmd {
namespace {

constexpr uint32_t kBuilderVersion = 2;
constexpr size_t   kPsarcHeaderSize = 32;
constexpr size_t   kPsarcEntrySize  = 30;
constexpr uint32_t kPsarcBlockSize  = 65536;
constexpr size_t   kPhyreHeaderSize = 0xE91;      // 3729 bytes
constexpr size_t   kTexWidth        = 2048;
constexpr size_t   kTexHeight       = 4096;
constexpr size_t   kTexPayloadSize  = kTexWidth * kTexHeight; // 8,388,608 bytes (BC3)
constexpr uint32_t kGlyphCellW      = 32;
constexpr uint32_t kGlyphCellH      = 32;
constexpr uint32_t kGridCols        = kTexWidth / kGlyphCellW;  // 64
constexpr uint32_t kGridRows        = kTexHeight / kGlyphCellH; // 128

// ---- Big/Little Endian Helpers ----
uint16_t read_be16(const uint8_t* p) {
    return uint16_t(uint16_t(p[0]) << 8 | uint16_t(p[1]));
}
uint32_t read_be32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}
uint64_t read_be40(const uint8_t* p) {
    return (uint64_t(p[0]) << 32) | (uint64_t(p[1]) << 24) | (uint64_t(p[2]) << 16) |
           (uint64_t(p[3]) << 8) | uint64_t(p[4]);
}
uint16_t read_le16(const uint8_t* p) {
    return uint16_t(uint16_t(p[0]) | (uint16_t(p[1]) << 8));
}
uint32_t read_le32(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
void write_be16(uint8_t* p, uint16_t v) {
    p[0] = uint8_t(v >> 8);
    p[1] = uint8_t(v & 0xFF);
}
void write_be32(uint8_t* p, uint32_t v) {
    p[0] = uint8_t((v >> 24) & 0xFF);
    p[1] = uint8_t((v >> 16) & 0xFF);
    p[2] = uint8_t((v >> 8) & 0xFF);
    p[3] = uint8_t(v & 0xFF);
}
void write_be40(uint8_t* p, uint64_t v) {
    p[0] = uint8_t((v >> 32) & 0xFF);
    p[1] = uint8_t((v >> 24) & 0xFF);
    p[2] = uint8_t((v >> 16) & 0xFF);
    p[3] = uint8_t((v >> 8) & 0xFF);
    p[4] = uint8_t(v & 0xFF);
}
void write_le32(uint8_t* p, uint32_t v) {
    p[0] = uint8_t(v & 0xFF);
    p[1] = uint8_t((v >> 8) & 0xFF);
    p[2] = uint8_t((v >> 16) & 0xFF);
    p[3] = uint8_t((v >> 24) & 0xFF);
}

// ---- UTF-8 / UTF-16 & Hashing ----
std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}

std::string wide_to_utf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string s(size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::array<uint8_t, 16> md5_bytes(const void* data, size_t len) {
    std::array<uint8_t, 16> digest{};
    BCRYPT_ALG_HANDLE alg = nullptr;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_MD5_ALGORITHM, nullptr, 0) < 0) return digest;
    BCRYPT_HASH_HANDLE h = nullptr;
    if (BCryptCreateHash(alg, &h, nullptr, 0, nullptr, 0, 0) >= 0) {
        if (len > 0) BCryptHashData(h, PUCHAR(const_cast<void*>(data)), ULONG(len), 0);
        BCryptFinishHash(h, digest.data(), ULONG(digest.size()), 0);
        BCryptDestroyHash(h);
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    return digest;
}

std::string hex_digest(const std::array<uint8_t, 16>& d) {
    static const char kHex[] = "0123456789abcdef";
    std::string out(32, '0');
    for (size_t i = 0; i < 16; ++i) {
        out[i * 2]     = kHex[(d[i] >> 4) & 0xF];
        out[i * 2 + 1] = kHex[d[i] & 0xF];
    }
    return out;
}

std::string read_text_file(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return {};
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

bool write_file_atomic(const fs::path& p, const void* data, size_t len) {
    fs::create_directories(p.parent_path());
    fs::path tmp = p;
    tmp += L".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(static_cast<const char*>(data), std::streamsize(len));
        if (!out.good()) return false;
    }
    std::error_code ec;
    fs::rename(tmp, p, ec);
    if (ec) {
        fs::remove(p, ec);
        ec.clear();
        fs::rename(tmp, p, ec);
        if (ec) return false;
    }
    return true;
}

// ---- Mainland Chinese Terminology & TW->CN Converter ----
struct GlossaryRule {
    std::string src;
    std::string dst;
};

struct ZhCnConverter {
    std::vector<GlossaryRule> rules;
    std::unordered_map<uint8_t, std::vector<size_t>> by_first_byte;
    std::string fingerprint;

    void add_rule(std::string src, std::string dst) {
        if (src.empty()) return;
        for (auto& r : rules) {
            if (r.src == src) {
                r.dst = std::move(dst);
                return;
            }
        }
        rules.push_back({std::move(src), std::move(dst)});
    }

    void load_tsv_file(const fs::path& path) {
        std::ifstream in(path, std::ios::binary);
        if (!in) return;
        std::string line;
        bool first_line = true;
        while (std::getline(in, line)) {
            if (first_line && line.size() >= 3 &&
                uint8_t(line[0]) == 0xEF && uint8_t(line[1]) == 0xBB && uint8_t(line[2]) == 0xBF) {
                line.erase(0, 3);
            }
            first_line = false;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty() || line[0] == '#') continue;
            size_t tab = line.find('\t');
            if (tab == std::string::npos || tab == 0) continue;
            add_rule(line.substr(0, tab), line.substr(tab + 1));
        }
    }

    void init(const fs::path& install_dir, const fs::path& data_dir) {
        rules.clear();
        // Clean-room seed glossary: Mainland Chinese UI idioms & standard SRW OG terminology
        static const std::pair<const char*, const char*> kSeedGlossary[] = {
            // High-frequency HK/TW UI & grammar fixes (context-sensitive TW->CN mappings)
            {"裡面的", "里面的"}, {"裡面", "里面"}, {"這裡", "这里"}, {"那裡", "那里"}, {"哪裡", "哪里"},
            {"之後", "之后"}, {"以後", "以后"}, {"然後", "然后"}, {"前後", "前后"}, {"背後", "背后"},
            {"發現", "发现"}, {"發動", "发动"}, {"發生", "发生"}, {"發射", "发射"}, {"出發", "出发"},
            {"頭髮", "头发"}, {"瞬間", "瞬间"},
            {"無法", "无法"}, {"已經", "已经"}, {"什麼", "什么"}, {"這麼", "这么"}, {"那麼", "那么"},
            {"怎麼", "怎么"}, {"為何", "为何"}, {"確認", "确认"}, {"預設", "默认"}, {"設定", "设置"},
            {"儲存資料", "存档数据"}, {"儲存", "保存"}, {"載入", "读取"}, {"結束", "结束"},
            {"離開", "离开"}, {"開啟", "开启"}, {"關閉", "关闭"}, {"資訊", "信息"}, {"透過", "通过"},
            {"支援", "支持"}, {"解析度", "分辨率"}, {"搖桿", "手柄"}, {"按鈕", "按键"},
            {"畫面", "画面"}, {"動畫", "动画"}, {"視窗", "窗口"}, {"連線", "联机"},
            {"當機", "死机"}, {"當作", "当作"}, {"相當", "相当"}, {"並未", "并未"},
            {"台詞", "台词"}, {"舞台", "舞台"}, {"機台", "机台"}, {"砲台", "炮台"},
            {"著裝", "着装"}, {"看著", "看着"}, {"朝著", "朝着"}, {"帶著", "带着"},
            {"乾坤", "乾坤"}, {"干涉", "干涉"}, {"干擾", "干扰"}, {"若干", "若干"},

            // SRW OG series Mainland standard terminology (mechs, pilots, ships, groups)
            {"超級機器人大戰", "超级机器人大战"}, {"月球居民", "月之民"}, {"月之住民", "月之民"},
            {"風之魔裝機神", "风之魔装机神"}, {"賽巴斯塔", "赛巴斯塔"}, {"安藤正樹", "安藤正树"},
            {"古鐵巨人", "古铁巨人"}, {"古鐵", "古铁"}, {"南部響介", "南部响介"}, {"響介", "响介"},
            {"純白騎士", "纯白骑士"}, {"白騎士", "白骑士"}, {"艾克塞琳", "艾克塞琳"},
            {"格蘭森", "格兰森"}, {"新格蘭森", "新格兰森"}, {"白河愁", "白河愁"},
            {"龍虎王", "龙虎王"}, {"虎龍王", "虎龙王"}, {"楠葉", "楠叶"}, {"布利德", "布利德"},
            {"SRX小隊", "SRX小队"}, {"隆盛", "隆盛"}, {"萊迪斯", "莱迪斯"}, {"彩", "彩"},
            {"拉托妮", "拉托妮"}, {"阿拉德", "阿拉德"}, {"潔歐拉", "洁欧拉"}, {"拉米亞", "拉米亚"},
            {"曾伽", "曾伽"}, {"雷傑爾", "雷杰尔"}, {"奧賽格斯", "奥赛格斯"}, {"穴馬", "穴马"},
            {"大前卡", "大前卡"}, {"刃馬一體", "刃马一体"}, {"斬艦刀", "斩舰刀"},
            {"鋼鐵號", "钢铁号"}, {"飛龍改", "飞龙改"}, {"黑金號", "黑金号"},
            {"黑天使", "黑天使"}, {"亡靈", "亡灵"}, {"凶鳥", "凶鸟"}, {"野伯勞", "野伯劳"},
            {"野隼", "野隼"}, {"奪魂者", "夺魂者"}, {"奪靈者", "夺灵者"}, {"魂之座", "魂之座"},
            {"格蘭帝特", "格兰帝特"}, {"格蘭帝特龍", "格兰帝特龙"}, {"統夜", "统夜"},
            {"卡薇娜", "卡薇娜"}, {"梅露亞", "梅露亚"}, {"提妮亞", "提妮亚"}, {"菲斯提尼亞", "菲斯提尼亚"},
            {"雙界皇帝", "双界皇帝"}, {"阿克塞爾", "阿克塞尔"}, {"阿露菲米", "阿露菲米"},
            {"英格拉姆", "英格拉姆"}, {"維蕾塔", "维蕾塔"}, {"艾比斯", "艾比斯"},
            {"雀武王", "雀武王"}, {"武雀王", "武雀王"}, {"轟級修羅神", "轰级修罗神"},
            {"精神指令", "精神指令"}, {"精神點數", "精神点数"}, {"氣力", "气力"}, {"底力", "底力"},
            {"援護攻擊", "援护攻击"}, {"援護防禦", "援护防御"}, {"極限爆發", "极限爆发"},
            {"強化零件", "强化零件"}, {"機體改造", "机体改造"}, {"武器改造", "武器改造"},
            {"養成", "养成"}, {"小隊系統", "小队系统"}, {"合體攻擊", "合体攻击"}
        };
        for (const auto& kv : kSeedGlossary) {
            add_rule(kv.first, kv.second);
        }

        // Allow optional user/M3-C glossary files cleanly overriding or extending the seed table
        load_tsv_file(install_dir / L"zhcn_glossary.tsv");
        load_tsv_file(data_dir / L"zhcn_glossary.tsv");

        std::sort(rules.begin(), rules.end(), [](const GlossaryRule& a, const GlossaryRule& b) {
            if (a.src.size() != b.src.size()) return a.src.size() > b.src.size();
            return a.src < b.src;
        });

        by_first_byte.clear();
        std::string concat;
        for (size_t i = 0; i < rules.size(); ++i) {
            by_first_byte[uint8_t(rules[i].src[0])].push_back(i);
            concat += rules[i].src;
            concat.push_back('\t');
            concat += rules[i].dst;
            concat.push_back('\n');
        }
        fingerprint = hex_digest(md5_bytes(concat.data(), concat.size()));
    }

    static std::string lcmap_utf8(const std::string& s) {
        if (s.empty()) return {};
        std::wstring w = utf8_to_wide(s);
        if (w.empty()) return s;
        int n = LCMapStringEx(L"zh-CN", LCMAP_SIMPLIFIED_CHINESE, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr, 0);
        if (n <= 0) return s;
        std::wstring out(size_t(n), L'\0');
        LCMapStringEx(L"zh-CN", LCMAP_SIMPLIFIED_CHINESE, w.data(), int(w.size()), out.data(), n, nullptr, nullptr, 0);
        return wide_to_utf8(out);
    }

    std::string convert(const std::string& utf8, std::set<uint16_t>& out_codepoints) const {
        if (utf8.empty()) return {};
        std::string result;
        result.reserve(utf8.size());
        std::string plain_chunk;

        auto flush_plain = [&]() {
            if (plain_chunk.empty()) return;
            result += lcmap_utf8(plain_chunk);
            plain_chunk.clear();
        };

        size_t i = 0;
        const size_t n = utf8.size();
        while (i < n) {
            uint8_t c = uint8_t(utf8[i]);
            // Preserve control chars (\r, \n) and game's special U+FFE2 / U+FFE4 icon prefixes
            if (c == '\r' || c == '\n') {
                flush_plain();
                result.push_back(char(c));
                ++i;
                continue;
            }
            if (c == 0xEF && i + 2 < n && uint8_t(utf8[i + 1]) == 0xBF &&
                (uint8_t(utf8[i + 2]) == 0xA2 || uint8_t(utf8[i + 2]) == 0xA4)) {
                flush_plain();
                result.append(utf8, i, 3);
                i += 3;
                continue;
            }

            // Try longest-match glossary hit at position i
            auto it = by_first_byte.find(c);
            const GlossaryRule* matched = nullptr;
            if (it != by_first_byte.end()) {
                for (size_t ri : it->second) {
                    const GlossaryRule& r = rules[ri];
                    if (i + r.src.size() <= n && std::memcmp(utf8.data() + i, r.src.data(), r.src.size()) == 0) {
                        matched = &r;
                        break;
                    }
                }
            }
            if (matched) {
                flush_plain();
                result += matched->dst;
                i += matched->src.size();
                continue;
            }

            // Advance one UTF-8 codepoint into plain_chunk
            size_t clen = 1;
            if ((c & 0xE0) == 0xC0) clen = 2;
            else if ((c & 0xF0) == 0xE0) clen = 3;
            else if ((c & 0xF8) == 0xF0) clen = 4;
            if (i + clen > n) clen = n - i;
            plain_chunk.append(utf8, i, clen);
            i += clen;
        }
        flush_plain();

        // Collect all BMP codepoints from converted UTF-8 string for missing-glyph tracking
        std::wstring wres = utf8_to_wide(result);
        for (wchar_t wc : wres) {
            uint16_t cp = uint16_t(wc);
            if (cp >= 0x20 && cp != 0xFFE2 && cp != 0xFFE4) {
                out_codepoints.insert(cp);
            }
        }
        return result;
    }
};

// ---- MLTD & BMD Rebuilders ----
bool transform_mltd(const std::vector<uint8_t>& src, const ZhCnConverter& conv,
                    std::set<uint16_t>& out_cps, std::vector<uint8_t>& out) {
    if (src.size() < 40) return false;
    if (std::memcmp(src.data(), "MLTD", 4) != 0) return false;
    uint16_t bom = read_le16(src.data() + 4);
    if (bom != 0xFEFF) return false;

    uint32_t count       = read_le32(src.data() + 8);
    uint32_t old_hash    = read_le32(src.data() + 0x1C);
    uint32_t pool_off    = read_le32(src.data() + 0x20);
    uint32_t old_stroffs = read_le32(src.data() + 0x24);
    if (pool_off < 40 || old_stroffs < pool_off || old_hash < old_stroffs || src.size() < old_hash) return false;
    if ((old_hash - old_stroffs) % 4 != 0 || (src.size() - old_hash) % 12 != 0) return false;

    uint32_t n_stroffs = (old_hash - old_stroffs) / 4;
    uint32_t n_hashes  = uint32_t((src.size() - old_hash) / 12);
    if (n_hashes != count) return false;

    std::vector<uint32_t> new_stroffs(n_stroffs, 0);
    std::vector<uint8_t> new_pool;
    new_pool.reserve((old_stroffs - pool_off) + 1024);

    for (uint32_t i = 0; i < n_stroffs; ++i) {
        uint32_t off = read_le32(src.data() + old_stroffs + size_t(i) * 4);
        if (off < pool_off || off >= old_stroffs) return false;
        const uint8_t* p = src.data() + off;
        const uint8_t* end = static_cast<const uint8_t*>(std::memchr(p, 0, old_stroffs - off));
        if (!end) return false;
        std::string orig(reinterpret_cast<const char*>(p), size_t(end - p));
        std::string simp = conv.convert(orig, out_cps);

        new_stroffs[i] = pool_off + uint32_t(new_pool.size());
        new_pool.insert(new_pool.end(), simp.begin(), simp.end());
        new_pool.push_back(0);
    }

    uint32_t new_stroffs_off = pool_off + uint32_t(new_pool.size());
    uint32_t new_hash_off    = new_stroffs_off + n_stroffs * 4;
    int32_t  delta           = int32_t(new_stroffs_off) - int32_t(old_stroffs);

    out.clear();
    out.reserve(new_hash_off + size_t(n_hashes) * 12);
    out.insert(out.end(), src.begin(), src.begin() + pool_off);
    out.insert(out.end(), new_pool.begin(), new_pool.end());

    size_t st_base = out.size();
    out.resize(st_base + size_t(n_stroffs) * 4);
    for (uint32_t i = 0; i < n_stroffs; ++i) {
        write_le32(out.data() + st_base + size_t(i) * 4, new_stroffs[i]);
    }

    size_t h_base = out.size();
    out.resize(h_base + size_t(n_hashes) * 12);
    for (uint32_t i = 0; i < n_hashes; ++i) {
        const uint8_t* sp = src.data() + old_hash + size_t(i) * 12;
        uint8_t* dp       = out.data() + h_base + size_t(i) * 12;
        uint32_t key_hash = read_le32(sp + 0);
        uint32_t str_ptr  = read_le32(sp + 4);
        uint32_t str_cnt  = read_le32(sp + 8);
        write_le32(dp + 0, key_hash);
        write_le32(dp + 4, uint32_t(int32_t(str_ptr) + delta));
        write_le32(dp + 8, str_cnt);
    }

    write_le32(out.data() + 0x1C, new_hash_off);
    write_le32(out.data() + 0x24, new_stroffs_off);
    return true;
}

bool transform_bmd(const std::vector<uint8_t>& src, const ZhCnConverter& conv,
                   std::set<uint16_t>& out_cps, std::vector<uint8_t>& out) {
    if (src.size() < 8) return false;
    uint16_t n_grp = read_be16(src.data() + 2);
    uint16_t n_ent = read_be16(src.data() + 4);
    uint16_t n_lin = read_be16(src.data() + 6);
    size_t lin_base = 8 + size_t(n_grp) * 12 + size_t(n_ent) * 20;
    size_t pool_off = lin_base + size_t(n_lin) * 20;
    if (pool_off > src.size()) return false;

    out.assign(src.begin(), src.begin() + pool_off);
    std::vector<uint8_t> new_pool;
    new_pool.reserve(src.size() - pool_off + 512);
    std::unordered_map<std::string, uint32_t> dedup;

    for (uint16_t li = 0; li < n_lin; ++li) {
        size_t rec_off = lin_base + size_t(li) * 20;
        uint32_t rel = read_be32(src.data() + rec_off + 16);
        if (rel == 0xFFFFFFFFu) continue;
        size_t abs_off = pool_off + size_t(rel);
        if (abs_off >= src.size()) return false;
        const uint8_t* p = src.data() + abs_off;
        const uint8_t* end = static_cast<const uint8_t*>(std::memchr(p, 0, src.size() - abs_off));
        if (!end) return false;

        std::string orig(reinterpret_cast<const char*>(p), size_t(end - p));
        std::string simp = conv.convert(orig, out_cps);

        auto it = dedup.find(simp);
        uint32_t new_rel = 0;
        if (it != dedup.end()) {
            new_rel = it->second;
        } else {
            new_rel = uint32_t(new_pool.size());
            dedup.emplace(simp, new_rel);
            new_pool.insert(new_pool.end(), simp.begin(), simp.end());
            new_pool.push_back(0);
        }
        write_be32(out.data() + rec_off + 16, new_rel);
    }

    out.insert(out.end(), new_pool.begin(), new_pool.end());
    return true;
}

// ---- BC3 (DXT5) + GCN Thin1DThin + V-Flip Font Cell Patcher ----
void encode_bc3_block(const uint8_t block_rgba[16][4], uint8_t dst[16]) {
    // 1. Alpha channel (bytes 0..7) using max/min 8-level interpolation
    uint8_t min_a = 255, max_a = 0;
    for (int i = 0; i < 16; ++i) {
        if (block_rgba[i][3] < min_a) min_a = block_rgba[i][3];
        if (block_rgba[i][3] > max_a) max_a = block_rgba[i][3];
    }
    dst[0] = max_a;
    dst[1] = min_a;
    uint64_t abits = 0;
    if (max_a > min_a) {
        uint8_t apal[8] = {
            max_a, min_a,
            uint8_t((6 * int(max_a) + 1 * int(min_a) + 3) / 7),
            uint8_t((5 * int(max_a) + 2 * int(min_a) + 3) / 7),
            uint8_t((4 * int(max_a) + 3 * int(min_a) + 3) / 7),
            uint8_t((3 * int(max_a) + 4 * int(min_a) + 3) / 7),
            uint8_t((2 * int(max_a) + 5 * int(min_a) + 3) / 7),
            uint8_t((1 * int(max_a) + 6 * int(min_a) + 3) / 7)
        };
        for (int i = 0; i < 16; ++i) {
            int a = block_rgba[i][3];
            uint64_t best_idx = 0;
            int best_err = 9999;
            for (int k = 0; k < 8; ++k) {
                int err = std::abs(a - int(apal[k]));
                if (err < best_err) { best_err = err; best_idx = uint64_t(k); }
            }
            abits |= (best_idx << (3 * i));
        }
    }
    for (int b = 0; b < 6; ++b) {
        dst[2 + b] = uint8_t((abits >> (8 * b)) & 0xFF);
    }

    // 2. Color channel (bytes 8..15): grayscale RGB (R==G==B==luma)
    uint8_t min_v = 255, max_v = 0;
    for (int i = 0; i < 16; ++i) {
        uint8_t v = block_rgba[i][0];
        if (v < min_v) min_v = v;
        if (v > max_v) max_v = v;
    }
    auto to_565 = [](uint8_t v) -> uint16_t {
        uint16_t r5 = uint16_t((int(v) * 31 + 127) / 255);
        uint16_t g6 = uint16_t((int(v) * 63 + 127) / 255);
        return uint16_t((r5 << 11) | (g6 << 5) | r5);
    };
    auto from_565 = [](uint16_t c) -> int {
        int r = ((c >> 11) & 31) * 255 / 31;
        int g = ((c >> 5) & 63) * 255 / 63;
        int b = (c & 31) * 255 / 31;
        return (r + g + b) / 3;
    };
    uint16_t c0 = to_565(max_v);
    uint16_t c1 = to_565(min_v);
    dst[8]  = uint8_t(c0 & 0xFF);
    dst[9]  = uint8_t(c0 >> 8);
    dst[10] = uint8_t(c1 & 0xFF);
    dst[11] = uint8_t(c1 >> 8);
    uint32_t cbits = 0;
    if (c0 > c1) {
        int l0 = from_565(c0);
        int l1 = from_565(c1);
        int cpal[4] = { l0, l1, (2 * l0 + l1) / 3, (l0 + 2 * l1) / 3 };
        for (int i = 0; i < 16; ++i) {
            int l = block_rgba[i][0];
            uint32_t best_idx = 0;
            int best_err = 9999;
            for (int k = 0; k < 4; ++k) {
                int err = std::abs(l - cpal[k]);
                if (err < best_err) { best_err = err; best_idx = uint32_t(k); }
            }
            cbits |= (best_idx << (2 * i));
        }
    }
    write_le32(dst + 12, cbits);
}

uint32_t gcn_thin1d_bc3_offset(uint32_t bx, uint32_t by) {
    uint32_t tx = bx >> 3;
    uint32_t ty = by >> 3;
    uint32_t lx = bx & 7u;
    uint32_t ly = by & 7u;
    uint32_t morton = (lx & 1u) | ((ly & 1u) << 1) | ((lx & 2u) << 1) |
                      ((ly & 2u) << 2) | ((lx & 4u) << 2) | ((ly & 4u) << 3);
    constexpr uint32_t kTilesPerRow = uint32_t(kTexWidth / 4) >> 3; // 512 / 8 = 64
    uint32_t tile_idx = ty * kTilesPerRow + tx;
    return (tile_idx * 64u + morton) * 16u;
}

bool patch_font_and_texture(std::vector<uint8_t>& font_bin,
                            std::vector<uint8_t>& font_tex,
                            const std::set<uint16_t>& used_cps,
                            size_t& out_rendered_count) {
    out_rendered_count = 0;
    if (font_bin.size() < 0x580 || std::memcmp(font_bin.data(), "FTTF", 4) != 0) return false;
    if (font_tex.size() != kPhyreHeaderSize + kTexPayloadSize) return false;

    std::vector<bool> have_cp(65536, false);
    std::vector<int32_t> existing_cell(65536, -1);
    std::vector<uint8_t> existing_adv(65536, 0);
    std::array<std::array<bool, kGridCols>, kGridRows> used_cell{};
    for (uint32_t hi = 0; hi < 256; ++hi) {
        uint32_t poff = read_be32(font_bin.data() + 0x54 + hi * 4);
        if (poff == 0 || size_t(poff) + 0x400 > font_bin.size()) continue;
        for (uint32_t lo = 0; lo < 256; ++lo) {
            const uint8_t* rec = font_bin.data() + poff + lo * 4;
            if (rec[0] || rec[1] || rec[2] || rec[3]) {
                uint32_t cp = (hi << 8) | lo;
                have_cp[cp] = true;
                existing_adv[cp] = rec[1];
                if (rec[0] == 0 && rec[3] < kGridRows && rec[2] < kGridCols) {
                    used_cell[rec[3]][rec[2]] = true;
                    existing_cell[cp] = (int32_t(rec[3]) << 8) | int32_t(rec[2]);
                }
            }
        }
    }

    // Re-render ALL used CJK ideographs with one unified font/weight/baseline (also fixing all
    // baked placeholder notdef cells like U+5965 in Patch0101), plus any missing non-CJK glyphs.
    auto is_cjk_ideograph = [](uint16_t cp) -> bool {
        return (cp >= 0x4E00u && cp <= 0x9FFFu) ||
               (cp >= 0x3400u && cp <= 0x4DBFu) ||
               (cp >= 0xF900u && cp <= 0xFAFFu);
    };

    std::vector<uint16_t> to_render;
    size_t need_alloc = 0;
    for (uint16_t cp : used_cps) {
        if (cp < 0x20u) continue;
        if (is_cjk_ideograph(cp) || !have_cp[cp]) {
            to_render.push_back(cp);
            if (existing_cell[cp] < 0) {
                ++need_alloc;
            }
        }
    }
    if (to_render.empty()) return true;

    // Gather free 32x32 cells (prefer bottom free band gy = 97..127 first)
    std::vector<std::pair<uint8_t, uint8_t>> free_cells;
    for (uint32_t gy = 97; gy < kGridRows; ++gy) {
        for (uint32_t gx = 0; gx < kGridCols; ++gx) {
            if (!used_cell[gy][gx]) free_cells.emplace_back(uint8_t(gx), uint8_t(gy));
        }
    }
    for (uint32_t gy = 0; gy < 97; ++gy) {
        for (uint32_t gx = 0; gx < kGridCols; ++gx) {
            if (!used_cell[gy][gx]) free_cells.emplace_back(uint8_t(gx), uint8_t(gy));
        }
    }
    if (free_cells.size() < need_alloc) {
        std::fprintf(stderr, "[zh-CN] WARNING: only %zu free font cells for %zu new glyphs\n",
                     free_cells.size(), need_alloc);
    }

    // Create Win32 GDI 32x32 top-down DIB + primary/fallback fonts matched to PS4 glyph metrics
    HDC screen_dc = GetDC(nullptr);
    HDC mem_dc = CreateCompatibleDC(screen_dc);
    ReleaseDC(nullptr, screen_dc);
    if (!mem_dc) return false;

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth       = 32;
    bmi.bmiHeader.biHeight      = -32; // top-down
    bmi.bmiHeader.biPlanes      = 1;
    bmi.bmiHeader.biBitCount    = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    uint32_t* dib_bits = nullptr;
    HBITMAP dib = CreateDIBSection(mem_dc, &bmi, DIB_RGB_COLORS, reinterpret_cast<void**>(&dib_bits), nullptr, 0);
    if (!dib || !dib_bits) {
        if (dib) DeleteObject(dib);
        DeleteDC(mem_dc);
        return false;
    }
    HGDIOBJ old_bmp = SelectObject(mem_dc, dib);

    HFONT primary_font = CreateFontW(-26, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                     GB2312_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                                     ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei");
    HFONT fallback_font = CreateFontW(-26, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                      GB2312_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                                      ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_MODERN, L"SimHei");
    HGDIOBJ old_font = SelectObject(mem_dc, primary_font ? primary_font : fallback_font);
    SetBkMode(mem_dc, TRANSPARENT);
    SetTextColor(mem_dc, RGB(255, 255, 255));

    uint8_t* payload = font_tex.data() + kPhyreHeaderSize;
    size_t next_free = 0;
    for (uint16_t cp : to_render) {
        uint8_t gx = 0;
        uint8_t gy = 0;
        const bool reused = (existing_cell[cp] >= 0);
        if (reused) {
            gx = uint8_t(existing_cell[cp] & 0xFF);
            gy = uint8_t((existing_cell[cp] >> 8) & 0xFF);
        } else {
            if (next_free >= free_cells.size()) continue;
            gx = free_cells[next_free].first;
            gy = free_cells[next_free].second;
            ++next_free;
        }
        wchar_t wch = wchar_t(cp);

        if (primary_font && fallback_font) {
            SelectObject(mem_dc, primary_font);
            WORD gidx = 0;
            if (GetGlyphIndicesW(mem_dc, &wch, 1, &gidx, GGI_MARK_NONEXISTING_GLYPHS) == GDI_ERROR || gidx == 0xFFFF) {
                SelectObject(mem_dc, fallback_font);
            }
        }

        std::memset(dib_bits, 0, 32 * 32 * 4);
        RECT rc{0, -2, 32, 29};
        DrawTextW(mem_dc, &wch, 1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        GdiFlush();

        uint8_t fill[32][32]{};
        uint8_t alpha[32][32]{};
        for (int y = 0; y < 32; ++y) {
            for (int x = 0; x < 32; ++x) {
                uint32_t px = dib_bits[y * 32 + x];
                fill[y][x] = uint8_t((px >> 8) & 0xFF);
            }
        }
        // Dilate silhouette with calibrated 2px kernel for crisp native SRW black outline
        for (int y = 0; y < 32; ++y) {
            for (int x = 0; x < 32; ++x) {
                int best = int(fill[y][x]);
                for (int dy = -2; dy <= 2; ++dy) {
                    int sy = y + dy;
                    if (sy < 0 || sy >= 32) continue;
                    for (int dx = -2; dx <= 2; ++dx) {
                        int sx = x + dx;
                        if (sx < 0 || sx >= 32) continue;
                        int d2 = dx * dx + dy * dy;
                        if (d2 > 5) continue;
                        int v = int(fill[sy][sx]);
                        if (d2 == 4) v = (v * 4) / 5;
                        else if (d2 == 5) v = (v * 2) / 5;
                        if (v > best) best = v;
                    }
                }
                alpha[y][x] = uint8_t(best);
            }
        }

        // Write 8x8 BC3 blocks for this 32x32 cell with V-flip + GCN Thin1DThin micro-tiling
        for (uint32_t by_l = 0; by_l < 8; ++by_l) {
            uint32_t by = 1023u - (uint32_t(gy) * 8u + by_l);
            for (uint32_t bx_l = 0; bx_l < 8; ++bx_l) {
                uint32_t bx = uint32_t(gx) * 8u + bx_l;
                uint8_t blk_rgba[16][4];
                for (int py = 0; py < 4; ++py) {
                    int cy = int(by_l) * 4 + (3 - py);
                    for (int px = 0; px < 4; ++px) {
                        int cx = int(bx_l) * 4 + px;
                        uint8_t fv = fill[cy][cx];
                        uint8_t av = alpha[cy][cx];
                        int ti = py * 4 + px;
                        blk_rgba[ti][0] = fv;
                        blk_rgba[ti][1] = fv;
                        blk_rgba[ti][2] = fv;
                        blk_rgba[ti][3] = av;
                    }
                }
                uint32_t off = gcn_thin1d_bc3_offset(bx, by);
                encode_bc3_block(blk_rgba, payload + off);
            }
        }

        // Update FTTF font.bin entry (allocate 0x400-byte page if hi page is empty)
        uint32_t hi = (cp >> 8) & 0xFFu;
        uint32_t lo = cp & 0xFFu;
        uint32_t poff = read_be32(font_bin.data() + 0x54 + hi * 4);
        if (poff == 0) {
            poff = uint32_t(font_bin.size());
            font_bin.resize(size_t(poff) + 0x400, 0);
            write_be32(font_bin.data() + 0x54 + hi * 4, poff);
        }
        uint8_t* rec = font_bin.data() + poff + lo * 4;
        rec[0] = 0;                 // page 0 (font00.dds.GNM.phyre)
        rec[1] = (reused && existing_adv[cp] != 0) ? existing_adv[cp] : uint8_t(kGlyphCellW);
        rec[2] = gx;
        rec[3] = gy;
        ++out_rendered_count;
    }

    write_be32(font_bin.data() + 4, uint32_t(font_bin.size()));

    SelectObject(mem_dc, old_font);
    SelectObject(mem_dc, old_bmp);
    if (primary_font) DeleteObject(primary_font);
    if (fallback_font) DeleteObject(fallback_font);
    DeleteObject(dib);
    DeleteDC(mem_dc);
    return true;
}

// ---- PSARC Reader / Writer ----
struct PsarcEntry {
    std::array<uint8_t, 16> md5{};
    uint32_t zidx = 0;
    uint64_t ulen = 0;
    uint64_t offset = 0;
};

struct PsarcArchive {
    uint32_t version = 0;
    char comp[4]{};
    uint32_t toc_len = 0;
    uint32_t toc_esize = 0;
    uint32_t n_files = 0;
    uint32_t blk_sz = 0;
    uint32_t flags = 0;
    std::vector<PsarcEntry> entries;
    std::vector<uint16_t> z_sizes;
    std::vector<std::string> names;
    std::unordered_map<std::string, uint32_t> name_to_idx;
    fs::path path;

    bool load_toc(const fs::path& p) {
        path = p;
        std::ifstream f(p, std::ios::binary);
        if (!f) return false;
        uint8_t hdr[kPsarcHeaderSize];
        if (!f.read(reinterpret_cast<char*>(hdr), kPsarcHeaderSize)) return false;
        if (std::memcmp(hdr, "PSAR", 4) != 0) return false;
        version = read_be32(hdr + 4);
        std::memcpy(comp, hdr + 8, 4);
        toc_len   = read_be32(hdr + 12);
        toc_esize = read_be32(hdr + 16);
        n_files   = read_be32(hdr + 20);
        blk_sz    = read_be32(hdr + 24);
        flags     = read_be32(hdr + 28);
        if (toc_esize != kPsarcEntrySize || blk_sz != kPsarcBlockSize || toc_len < kPsarcHeaderSize) return false;

        std::vector<uint8_t> toc(toc_len - kPsarcHeaderSize);
        if (!f.read(reinterpret_cast<char*>(toc.data()), std::streamsize(toc.size()))) return false;
        size_t pos = 0;
        if (size_t(n_files) * toc_esize > toc.size()) return false;
        entries.resize(n_files);
        for (uint32_t i = 0; i < n_files; ++i) {
            std::memcpy(entries[i].md5.data(), toc.data() + pos, 16);
            entries[i].zidx   = read_be32(toc.data() + pos + 16);
            entries[i].ulen   = read_be40(toc.data() + pos + 20);
            entries[i].offset = read_be40(toc.data() + pos + 25);
            pos += toc_esize;
        }
        size_t nz = (toc.size() - pos) / 2;
        z_sizes.resize(nz);
        for (size_t i = 0; i < nz; ++i) {
            z_sizes[i] = read_be16(toc.data() + pos + i * 2);
        }

        std::vector<uint8_t> manifest;
        if (!read_entry(f, 0, manifest)) return false;
        std::string mstr(manifest.begin(), manifest.end());
        std::istringstream iss(mstr);
        std::string line;
        uint32_t idx = 1;
        while (std::getline(iss, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            names.push_back(line);
            if (idx < n_files) name_to_idx[line] = idx;
            ++idx;
        }
        return true;
    }

    bool read_entry(std::ifstream& f, uint32_t idx, std::vector<uint8_t>& out) const {
        if (idx >= entries.size()) return false;
        const PsarcEntry& e = entries[idx];
        out.clear();
        if (e.ulen == 0) return true;
        out.reserve(size_t(e.ulen));
        f.seekg(std::streamoff(e.offset), std::ios::beg);
        if (!f.good()) return false;

        uint32_t zi = e.zidx;
        std::vector<uint8_t> raw(blk_sz);
        std::vector<uint8_t> dec(blk_sz);
        while (out.size() < e.ulen && zi < z_sizes.size()) {
            uint32_t expected = uint32_t(std::min<uint64_t>(blk_sz, e.ulen - out.size()));
            uint16_t cz = z_sizes[zi++];
            if (cz == 0) {
                if (!f.read(reinterpret_cast<char*>(raw.data()), std::streamsize(expected))) return false;
                out.insert(out.end(), raw.data(), raw.data() + expected);
            } else {
                if (!f.read(reinterpret_cast<char*>(raw.data()), std::streamsize(cz))) return false;
                if (cz == expected) {
                    mz_ulong dlen = expected;
                    int r = mz_uncompress(dec.data(), &dlen, raw.data(), cz);
                    if (r == MZ_OK && dlen == expected) {
                        out.insert(out.end(), dec.data(), dec.data() + expected);
                    } else {
                        out.insert(out.end(), raw.data(), raw.data() + expected);
                    }
                } else {
                    mz_ulong dlen = expected;
                    if (mz_uncompress(dec.data(), &dlen, raw.data(), cz) != MZ_OK || dlen != expected) {
                        return false;
                    }
                    out.insert(out.end(), dec.data(), dec.data() + expected);
                }
            }
        }
        return out.size() == e.ulen;
    }
};

struct OutEntry {
    std::array<uint8_t, 16> md5{};
    uint32_t zidx = 0;
    uint64_t ulen = 0;
    uint64_t offset = 0;
    std::vector<uint16_t> z_sizes;
    std::vector<uint8_t> compressed_payload;
};

void compress_psarc_entry(const std::vector<uint8_t>& plain, OutEntry& oe) {
    oe.ulen = plain.size();
    oe.z_sizes.clear();
    oe.compressed_payload.clear();
    if (plain.empty()) return;

    std::vector<uint8_t> cbuf(mz_compressBound(kPsarcBlockSize));
    size_t pos = 0;
    while (pos < plain.size()) {
        uint32_t chunk_len = uint32_t(std::min<size_t>(kPsarcBlockSize, plain.size() - pos));
        mz_ulong clen = mz_ulong(cbuf.size());
        int r = mz_compress2(cbuf.data(), &clen, plain.data() + pos, chunk_len, MZ_DEFAULT_LEVEL);
        if (r == MZ_OK && clen < chunk_len) {
            oe.z_sizes.push_back(uint16_t(clen));
            oe.compressed_payload.insert(oe.compressed_payload.end(), cbuf.data(), cbuf.data() + clen);
        } else {
            oe.z_sizes.push_back(chunk_len == kPsarcBlockSize ? uint16_t(0) : uint16_t(chunk_len));
            oe.compressed_payload.insert(oe.compressed_payload.end(), plain.data() + pos, plain.data() + pos + chunk_len);
        }
        pos += chunk_len;
    }
}

bool copy_raw_psarc_entry(std::ifstream& f, const PsarcArchive& arc, uint32_t idx, OutEntry& oe) {
    const PsarcEntry& e = arc.entries[idx];
    oe.md5 = e.md5;
    oe.ulen = e.ulen;
    oe.z_sizes.clear();
    oe.compressed_payload.clear();
    if (e.ulen == 0) return true;

    uint64_t nblks = (e.ulen + kPsarcBlockSize - 1) / kPsarcBlockSize;
    uint64_t total_disk = 0;
    uint64_t rem = e.ulen;
    for (uint64_t bi = 0; bi < nblks; ++bi) {
        if (e.zidx + bi >= arc.z_sizes.size()) return false;
        uint16_t cz = arc.z_sizes[e.zidx + bi];
        oe.z_sizes.push_back(cz);
        uint32_t chunk_plain = uint32_t(std::min<uint64_t>(kPsarcBlockSize, rem));
        uint32_t disk_bytes  = (cz == 0) ? chunk_plain : cz;
        total_disk += disk_bytes;
        rem -= chunk_plain;
    }
    oe.compressed_payload.resize(size_t(total_disk));
    f.seekg(std::streamoff(e.offset), std::ios::beg);
    return bool(f.read(reinterpret_cast<char*>(oe.compressed_payload.data()), std::streamsize(total_disk)));
}

std::string build_fingerprint(const fs::path& lang_psarc, const fs::path& patch_psarc,
                              const std::string& glossary_fp) {
    std::error_code ec;
    auto fsize = [&](const fs::path& p) -> uint64_t {
        return fs::exists(p, ec) ? uint64_t(fs::file_size(p, ec)) : 0ULL;
    };
    auto fmtime = [&](const fs::path& p) -> long long {
        if (!fs::exists(p, ec)) return 0LL;
        return static_cast<long long>(fs::last_write_time(p, ec).time_since_epoch().count());
    };
    std::ostringstream os;
    os << "{\n"
       << "  \"builder_version\": " << kBuilderVersion << ",\n"
       << "  \"lang_size\": " << fsize(lang_psarc) << ",\n"
       << "  \"lang_mtime\": " << fmtime(lang_psarc) << ",\n"
       << "  \"patch_size\": " << fsize(patch_psarc) << ",\n"
       << "  \"patch_mtime\": " << fmtime(patch_psarc) << ",\n"
       << "  \"glossary_md5\": \"" << glossary_fp << "\"\n"
       << "}\n";
    return os.str();
}

} // namespace

bool ensure_zhcn_psarc(const fs::path& install_dir,
                       const fs::path& data_dir,
                       const fs::path& build_dir,
                       fs::path& out_psarc_path,
                       bool force_rebuild) {
    const fs::path lang_path  = build_dir / L"archive" / L"lang.psarc";
    const fs::path patch_path = build_dir / L"PATCH" / L"Patch0101.psarc";
    const fs::path cache_dir  = data_dir / L"cache" / L"zh_cn";
    const fs::path psarc_out  = cache_dir / L"lang_zhcn.psarc";
    const fs::path stamp_path = cache_dir / L"zhcn-stamp.json";
    out_psarc_path = psarc_out;

    if (!fs::exists(lang_path)) {
        std::fprintf(stderr, "[zh-CN] ERROR: base archive/lang.psarc not found in %ls\n", build_dir.c_str());
        return false;
    }

    ZhCnConverter conv;
    conv.init(install_dir, data_dir);

    const std::string cur_fp = build_fingerprint(lang_path, patch_path, conv.fingerprint);
    if (!force_rebuild && fs::exists(psarc_out) && fs::exists(stamp_path) &&
        read_text_file(stamp_path) == cur_fp) {
        return true;
    }

    auto t0 = std::chrono::steady_clock::now();
    PsarcArchive lang_arc;
    if (!lang_arc.load_toc(lang_path)) {
        std::fprintf(stderr, "[zh-CN] ERROR: failed to parse %ls\n", lang_path.c_str());
        return false;
    }
    std::ifstream lang_in(lang_path, std::ios::binary);
    if (!lang_in) return false;

    bool have_patch = false;
    PsarcArchive patch_arc;
    std::ifstream patch_in;
    if (fs::exists(patch_path) && patch_arc.load_toc(patch_path)) {
        patch_in.open(patch_path, std::ios::binary);
        have_patch = patch_in.is_open();
    }

    auto read_latest = [&](const std::string& rel_name, std::vector<uint8_t>& dst) -> bool {
        if (have_patch) {
            auto it = patch_arc.name_to_idx.find(rel_name);
            if (it != patch_arc.name_to_idx.end() && patch_arc.read_entry(patch_in, it->second, dst)) {
                return true;
            }
        }
        auto it = lang_arc.name_to_idx.find(rel_name);
        if (it == lang_arc.name_to_idx.end()) return false;
        return lang_arc.read_entry(lang_in, it->second, dst);
    };

    const std::string kFontBin = "Dat/Font/@Zh/font.bin";
    const std::string kFontTex = "Dat/Font/@Zh/phyre/font00.dds.GNM.phyre";

    std::vector<OutEntry> out_entries(lang_arc.n_files);
    // Entry 0: manifest verbatim
    if (!copy_raw_psarc_entry(lang_in, lang_arc, 0, out_entries[0])) return false;

    std::set<uint16_t> used_cps;
    size_t n_mltd = 0, n_bmd = 0;
    uint32_t font_bin_idx = 0, font_tex_idx = 0;

    for (uint32_t i = 1; i < lang_arc.n_files; ++i) {
        const std::string& nm = lang_arc.names[i - 1];
        if (nm == kFontBin) {
            font_bin_idx = i;
            continue;
        }
        if (nm == kFontTex) {
            font_tex_idx = i;
            continue;
        }
        bool is_mltd = nm.size() > 5 && nm.compare(nm.size() - 5, 5, ".mltd") == 0;
        bool is_bmd  = nm.size() > 4 && nm.compare(nm.size() - 4, 4, ".bmd") == 0;

        if (is_mltd || is_bmd) {
            std::vector<uint8_t> plain, transformed;
            if (!read_latest(nm, plain)) return false;
            bool ok = is_mltd ? transform_mltd(plain, conv, used_cps, transformed)
                              : transform_bmd(plain, conv, used_cps, transformed);
            if (!ok) {
                std::fprintf(stderr, "[zh-CN] WARNING: failed to convert %s, keeping original\n", nm.c_str());
                transformed = std::move(plain);
            }
            if (is_mltd) ++n_mltd;
            else ++n_bmd;
            out_entries[i].md5 = md5_bytes(nm.data(), nm.size());
            compress_psarc_entry(transformed, out_entries[i]);
        } else {
            if (!copy_raw_psarc_entry(lang_in, lang_arc, i, out_entries[i])) return false;
        }
    }

    // Extend FTTF font.bin & font00.dds.GNM.phyre with missing Simplified Chinese glyphs
    size_t added_glyphs = 0;
    if (font_bin_idx && font_tex_idx) {
        std::vector<uint8_t> font_bin, font_tex;
        if (!read_latest(kFontBin, font_bin) || !read_latest(kFontTex, font_tex)) return false;
        if (!patch_font_and_texture(font_bin, font_tex, used_cps, added_glyphs)) {
            std::fprintf(stderr, "[zh-CN] ERROR: failed to extend FTTF font atlas\n");
            return false;
        }
        out_entries[font_bin_idx].md5 = md5_bytes(kFontBin.data(), kFontBin.size());
        compress_psarc_entry(font_bin, out_entries[font_bin_idx]);

        out_entries[font_tex_idx].md5 = md5_bytes(kFontTex.data(), kFontTex.size());
        compress_psarc_entry(font_tex, out_entries[font_tex_idx]);
    }

    // Compute flat z_sizes table and exact file offsets
    std::vector<uint16_t> all_z;
    for (uint32_t i = 0; i < lang_arc.n_files; ++i) {
        out_entries[i].zidx = uint32_t(all_z.size());
        all_z.insert(all_z.end(), out_entries[i].z_sizes.begin(), out_entries[i].z_sizes.end());
    }

    uint32_t new_toc_len = uint32_t(kPsarcHeaderSize + lang_arc.n_files * kPsarcEntrySize + all_z.size() * 2);
    uint64_t cur_off = new_toc_len;
    for (uint32_t i = 0; i < lang_arc.n_files; ++i) {
        out_entries[i].offset = cur_off;
        cur_off += out_entries[i].compressed_payload.size();
    }

    std::vector<uint8_t> header_and_toc(new_toc_len, 0);
    std::memcpy(header_and_toc.data(), "PSAR", 4);
    write_be32(header_and_toc.data() + 4, lang_arc.version);
    std::memcpy(header_and_toc.data() + 8, "zlib", 4);
    write_be32(header_and_toc.data() + 12, new_toc_len);
    write_be32(header_and_toc.data() + 16, kPsarcEntrySize);
    write_be32(header_and_toc.data() + 20, lang_arc.n_files);
    write_be32(header_and_toc.data() + 24, kPsarcBlockSize);
    write_be32(header_and_toc.data() + 28, lang_arc.flags);

    for (uint32_t i = 0; i < lang_arc.n_files; ++i) {
        uint8_t* ep = header_and_toc.data() + kPsarcHeaderSize + size_t(i) * kPsarcEntrySize;
        std::memcpy(ep, out_entries[i].md5.data(), 16);
        write_be32(ep + 16, out_entries[i].zidx);
        write_be40(ep + 20, out_entries[i].ulen);
        write_be40(ep + 25, out_entries[i].offset);
    }
    size_t z_off = kPsarcHeaderSize + size_t(lang_arc.n_files) * kPsarcEntrySize;
    for (size_t i = 0; i < all_z.size(); ++i) {
        write_be16(header_and_toc.data() + z_off + i * 2, all_z[i]);
    }

    fs::create_directories(cache_dir);
    fs::path tmp_psarc = psarc_out;
    tmp_psarc += L".tmp";
    {
        std::ofstream os(tmp_psarc, std::ios::binary | std::ios::trunc);
        if (!os) return false;
        os.write(reinterpret_cast<const char*>(header_and_toc.data()), std::streamsize(header_and_toc.size()));
        for (uint32_t i = 0; i < lang_arc.n_files; ++i) {
            if (!out_entries[i].compressed_payload.empty()) {
                os.write(reinterpret_cast<const char*>(out_entries[i].compressed_payload.data()),
                         std::streamsize(out_entries[i].compressed_payload.size()));
            }
        }
        if (!os.good()) return false;
    }
    std::error_code ec;
    fs::rename(tmp_psarc, psarc_out, ec);
    if (ec) {
        fs::remove(psarc_out, ec);
        ec.clear();
        fs::rename(tmp_psarc, psarc_out, ec);
        if (ec) return false;
    }

    write_file_atomic(stamp_path, cur_fp.data(), cur_fp.size());

    double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::fprintf(stderr, "[zh-CN] Built %ls: %zu mltd, %zu bmd, %zu unified glyphs in %.2fs\n",
                 psarc_out.c_str(), n_mltd, n_bmd, added_glyphs, elapsed);
    return true;
}

} // namespace srwogmd
