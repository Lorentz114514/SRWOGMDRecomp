// SPDX-License-Identifier: GPL-2.0-or-later
// Runtime dynamic button prompt hot-swapper for SRWOGMD (exFont0100 512x1280 BGRA8 atlas).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "ps4rt_button_prompts.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/texture_cache/texture_cache.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

extern "C" {
int runtime_pad_active_prompt_style(void);
int ps4rtgpu_swap_confirm(void);
int runtime_memory_write_backing(uintptr_t address, const void* data, uint64_t size);
uint64_t runtime_memory_clamp(uintptr_t address, uint64_t size);
}

namespace Ps4RtButtonPrompts {
namespace {

constexpr uint32_t kAtlasWidth  = 512;
constexpr uint32_t kAtlasHeight = 1280;
constexpr size_t   kAtlasBytes  = size_t(kAtlasWidth) * size_t(kAtlasHeight) * 4u; // 2,621,440 bytes
constexpr uint32_t kTilesPerRow = kAtlasWidth / 8u;                                 // 64

enum PromptStyle : int {
    STYLE_PLAYSTATION = 0,
    STYLE_XBOX        = 1,
    STYLE_SWITCH      = 2,
    STYLE_KBM         = 3,
    STYLE_COUNT       = 4,
};

enum IconVariant {
    VAR_ACTIVE = 0,
    VAR_DIM    = 1,
    VAR_FLAT   = 2,
};

struct ColorBGRA {
    uint8_t b, g, r, a;
};

constexpr size_t gcn_thin1d_px_offset(uint32_t x, uint32_t y_topdown) {
    uint32_t ty_src = (kAtlasHeight - 1u) - y_topdown;
    uint32_t tx     = x >> 3u;
    uint32_t ty     = ty_src >> 3u;
    uint32_t lx     = x & 7u;
    uint32_t ly     = ty_src & 7u;
    uint32_t morton = (lx & 1u) | ((ly & 1u) << 1u) | ((lx & 2u) << 1u) |
                      ((ly & 2u) << 2u) | ((lx & 4u) << 2u) | ((ly & 4u) << 3u);
    return (size_t(ty * kTilesPerRow + tx) * 64u + morton) * 4u;
}

ColorBGRA read_px(const uint8_t* buf, uint32_t x, uint32_t y) {
    const uint8_t* p = buf + gcn_thin1d_px_offset(x, y);
    return {p[0], p[1], p[2], p[3]};
}

void write_px(uint8_t* buf, uint32_t x, uint32_t y, uint8_t b, uint8_t g, uint8_t r, uint8_t a) {
    uint8_t* p = buf + gcn_thin1d_px_offset(x, y);
    p[0] = b;
    p[1] = g;
    p[2] = r;
    p[3] = a;
}

bool rect_has_color(const uint8_t* buf, uint32_t rx, uint32_t ry, uint32_t rw, uint32_t rh,
                    bool (*pred)(const ColorBGRA&)) {
    for (uint32_t y = ry; y < ry + rh; ++y) {
        for (uint32_t x = rx; x < rx + rw; ++x) {
            if (pred(read_px(buf, x, y))) return true;
        }
    }
    return false;
}

bool is_ps_circle_red(const ColorBGRA& c) {
    return c.a > 200 && c.r > 180 && c.g < 100 && c.b < 100;
}
bool is_ps_cross_blue(const ColorBGRA& c) {
    return c.a > 200 && c.b > 180 && c.r < 120;
}
bool is_ps_tri_green(const ColorBGRA& c) {
    return c.a > 200 && c.g > 180 && c.r < 100;
}

std::string clean_key_token(const char* env_name, const char* fallback) {
    const char* raw = std::getenv(env_name);
    if (!raw || !*raw) raw = fallback;
    std::string tok;
    for (const char* p = raw; *p && *p != '|'; ++p) {
        tok.push_back(*p);
    }
    while (!tok.empty() && std::isspace(static_cast<unsigned char>(tok.front()))) tok.erase(tok.begin());
    while (!tok.empty() && std::isspace(static_cast<unsigned char>(tok.back()))) tok.pop_back();
    if (tok.empty()) tok = fallback;

    std::string lower = tok;
    for (char& ch : lower) ch = char(std::tolower(static_cast<unsigned char>(ch)));

    if (lower == "space") return "SPC";
    if (lower == "backspace") return "BS";
    if (lower == "return" || lower == "enter") return "ENT";
    if (lower == "escape" || lower == "esc") return "ESC";
    if (lower == "tab") return "TAB";
    if (lower == "mouse1" || lower == "mouseleft" || lower == "mouse0") return "LMB";
    if (lower == "mouse2" || lower == "mouseright") return "RMB";
    if (lower == "mouse3" || lower == "mousemiddle") return "MMB";
    if (lower == "mouse4" || lower == "mousex1" || lower == "mouseback") return "MB4";
    if (lower == "mouse5" || lower == "mousex2" || lower == "mouseforward") return "MB5";
    if (lower == "wheelup" || lower == "mousewheelup") return "MW+";
    if (lower == "wheeldown" || lower == "mousewheeldown") return "MW-";
    if (lower == "lshift" || lower == "shift" || lower == "left shift" || lower == "leftshift") return "SHF";
    if (lower == "rshift" || lower == "right shift" || lower == "rightshift") return "RSH";
    if (lower == "lctrl" || lower == "ctrl" || lower == "left ctrl" || lower == "leftctrl") return "CTL";
    if (lower == "rctrl" || lower == "right ctrl" || lower == "rightctrl") return "RCT";
    if (lower == "lalt" || lower == "alt" || lower == "left alt" || lower == "leftalt") return "ALT";
    if (lower == "ralt" || lower == "right alt" || lower == "rightalt") return "RAL";
    if (lower == "up") return "UP";
    if (lower == "down") return "DN";
    if (lower == "left") return "LT";
    if (lower == "right") return "RT";
    if (lower.rfind("numpad", 0) == 0 || lower.rfind("keypad", 0) == 0) {
        size_t pos = 6;
        while (pos < lower.size() && (lower[pos] == ' ' || lower[pos] == '_')) ++pos;
        std::string rest = lower.substr(pos);
        if (rest == "plus" || rest == "add" || rest == "+") return "KP+";
        if (rest == "minus" || rest == "subtract" || rest == "-") return "KP-";
        if (rest == "multiply" || rest == "*") return "KP*";
        if (rest == "divide" || rest == "/") return "KP/";
        if (rest == "period" || rest == "decimal" || rest == ".") return "KP.";
        if (rest == "enter" || rest == "return") return "KPE";
        if (!rest.empty()) return std::string("KP") + char(std::toupper(static_cast<unsigned char>(rest[0])));
    }

    std::string up;
    for (char ch : tok) {
        if (up.size() >= 3) break;
        up.push_back(char(std::toupper(static_cast<unsigned char>(ch))));
    }
    return up;
}

// Lightweight RAII Win32 DIB painter for 32-bit BGRA button badges & keycaps
class BadgePainter {
public:
    BadgePainter() {
        HDC screen = GetDC(nullptr);
        dc_ = CreateCompatibleDC(screen);
        ReleaseDC(nullptr, screen);
    }
    ~BadgePainter() {
        release_dib();
        if (dc_) DeleteDC(dc_);
    }

    void draw_text_centered(int w, int h, const std::wstring& text, int font_px,
                            COLORREF text_rgb, std::vector<uint8_t>& out_alpha_text,
                            int ox = 0, int oy = 0, int rw = 0, int rh = 0) {
        if (!dc_) return;
        ensure_size(w, h);
        std::memset(bits_, 0, size_t(cap_w_) * size_t(cap_h_) * 4u);
        HFONT font = CreateFontW(-font_px, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        HGDIOBJ old_font = SelectObject(dc_, font);
        SetBkMode(dc_, TRANSPARENT);
        SetTextColor(dc_, RGB(255, 255, 255));
        RECT rc{ox, oy, rw > 0 ? ox + rw : w, rh > 0 ? oy + rh : h};
        DrawTextW(dc_, text.c_str(), int(text.size()), &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        GdiFlush();
        SelectObject(dc_, old_font);
        if (font) DeleteObject(font);

        (void)text_rgb;
        out_alpha_text.resize(size_t(w) * size_t(h));
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                out_alpha_text[size_t(y) * size_t(w) + size_t(x)] =
                    uint8_t((bits_[size_t(y) * size_t(cap_w_) + size_t(x)] >> 8) & 0xFFu);
            }
        }
    }

private:
    void ensure_size(int w, int h) {
        if (w <= cap_w_ && h <= cap_h_ && dib_) return;
        release_dib();
        cap_w_ = std::max(w, 96);
        cap_h_ = std::max(h, 64);
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth       = cap_w_;
        bmi.bmiHeader.biHeight      = -cap_h_;
        bmi.bmiHeader.biPlanes      = 1;
        bmi.bmiHeader.biBitCount    = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        dib_ = CreateDIBSection(dc_, &bmi, DIB_RGB_COLORS, reinterpret_cast<void**>(&bits_), nullptr, 0);
        if (dib_) old_bmp_ = SelectObject(dc_, dib_);
    }
    void release_dib() {
        if (dc_ && old_bmp_) {
            SelectObject(dc_, old_bmp_);
            old_bmp_ = nullptr;
        }
        if (dib_) {
            DeleteObject(dib_);
            dib_ = nullptr;
        }
        bits_ = nullptr;
    }

    HDC      dc_      = nullptr;
    HBITMAP  dib_     = nullptr;
    HGDIOBJ  old_bmp_ = nullptr;
    uint32_t* bits_   = nullptr;
    int      cap_w_   = 0;
    int      cap_h_   = 0;
};

float sd_round_box(float px, float py, float half_w, float half_h, float radius) {
    float qx = std::abs(px) - (half_w - radius);
    float qy = std::abs(py) - (half_h - radius);
    float ax = std::max(qx, 0.0f);
    float ay = std::max(qy, 0.0f);
    float outside = std::sqrt(ax * ax + ay * ay);
    float inside  = std::min(std::max(qx, qy), 0.0f);
    return outside + inside - radius;
}

uint8_t scale_c(int v, float factor) {
    int s = int(float(v) * factor + 0.5f);
    return uint8_t(std::clamp(s, 0, 255));
}

void draw_keycap_rect(BadgePainter& painter, uint8_t* atlas, uint32_t rx, uint32_t ry,
                      uint32_t rw, uint32_t rh, const std::string& label,
                      bool is_circle, uint8_t border_r, uint8_t border_g, uint8_t border_b,
                      uint8_t fill_r, uint8_t fill_g, uint8_t fill_b,
                      uint8_t txt_r, uint8_t txt_g, uint8_t txt_b, IconVariant var) {
    float dim_rgb = (var == VAR_DIM) ? 0.55f : 1.0f;
    float dim_a   = (var == VAR_DIM) ? 0.85f : 1.0f;

    int pad_x = is_circle ? 3 : 2;
    int pad_y = is_circle ? 3 : 2;
    float half_w = float(rw) * 0.5f - float(pad_x);
    float half_h = float(rh) * 0.5f - float(pad_y);
    float radius = is_circle ? std::min(half_w, half_h) : 4.5f;

    int len = int(label.size());
    int font_px = 14;
    if (rw <= 32 && rh <= 24) {
        font_px = (len <= 1) ? 14 : (len == 2 ? 12 : 10);
    } else if (rw <= 32) {
        font_px = (len <= 1) ? 16 : (len == 2 ? 13 : 10);
    } else {
        font_px = (len <= 2) ? 14 : (len == 3 ? 12 : 10);
    }
    if (var == VAR_FLAT && !is_circle) font_px = std::max(9, font_px - 1);

    std::wstring wlbl(label.begin(), label.end());
    std::vector<uint8_t> tmask;
    painter.draw_text_centered(int(rw), int(rh), wlbl, font_px, 0, tmask);

    for (uint32_t y = 0; y < rh; ++y) {
        float cy = (float(y) + 0.5f) - float(rh) * 0.5f;
        for (uint32_t x = 0; x < rw; ++x) {
            float cx = (float(x) + 0.5f) - float(rw) * 0.5f;
            float d  = sd_round_box(cx, cy, half_w, half_h, radius);

            // Coverage + crisp 1.5px dark outer border
            float shape_a = std::clamp(1.5f - d, 0.0f, 1.0f);
            if (shape_a <= 0.01f) {
                write_px(atlas, rx + x, ry + y, 0, 0, 0, 0);
                continue;
            }

            float rr = float(fill_r), gg = float(fill_g), bb = float(fill_b);
            // Rim highlight around border (d in [-2.2, 0.2])
            if (d > -0.6f) {
                rr = 10.0f; gg = 14.0f; bb = 20.0f;
            } else if (d > -2.1f) {
                rr = float(border_r); gg = float(border_g); bb = float(border_b);
            } else {
                // Subtle top-to-bottom shading
                float grad = 1.0f - (float(y) / float(rh)) * 0.22f;
                rr *= grad; gg *= grad; bb *= grad;
            }

            float ta = float(tmask[size_t(y) * rw + x]) / 255.0f;
            if (ta > 0.0f) {
                rr = rr * (1.0f - ta) + float(txt_r) * ta;
                gg = gg * (1.0f - ta) + float(txt_g) * ta;
                bb = bb * (1.0f - ta) + float(txt_b) * ta;
            }

            uint8_t out_a = scale_c(int(shape_a * 255.0f), dim_a);
            write_px(atlas, rx + x, ry + y,
                     scale_c(int(bb), dim_rgb),
                     scale_c(int(gg), dim_rgb),
                     scale_c(int(rr), dim_rgb),
                     out_a);
        }
    }
}

void draw_help_touchpad_badge(BadgePainter& painter, uint8_t* atlas, uint32_t rx, uint32_t ry,
                              const std::string& label, uint8_t br, uint8_t bg, uint8_t bb,
                              bool dim) {
    // 72x32 pill: left 24px '?' icon badge, right 44px keycap/button label
    std::vector<uint8_t> qmask, lmask;
    painter.draw_text_centered(26, 32, L"?", 18, 0, qmask);
    std::wstring wlbl(label.begin(), label.end());
    int fpx = (label.size() <= 1) ? 14 : (label.size() <= 3 ? 12 : 10);
    painter.draw_text_centered(44, 32, wlbl, fpx, 0, lmask);

    float dim_rgb = dim ? 0.55f : 1.0f;
    float dim_a   = dim ? 0.85f : 1.0f;

    for (uint32_t y = 0; y < 32; ++y) {
        float cy = (float(y) + 0.5f) - 16.0f;
        for (uint32_t x = 0; x < 72; ++x) {
            float cx = (float(x) + 0.5f) - 36.0f;
            float d  = sd_round_box(cx, cy, 34.0f, 13.0f, 6.0f);
            float sa = std::clamp(1.5f - d, 0.0f, 1.0f);
            if (sa <= 0.01f) {
                write_px(atlas, rx + x, ry + y, 0, 0, 0, 0);
                continue;
            }
            float rr = (x < 26) ? 16.0f : 26.0f;
            float gg = (x < 26) ? 130.0f : 32.0f;
            float bcv = (x < 26) ? 148.0f : 44.0f;
            if (d > -0.6f) {
                rr = 10.0f; gg = 14.0f; bcv = 20.0f;
            } else if (d > -2.0f) {
                rr = float(br); gg = float(bg); bcv = float(bb);
            }
            if (x < 26) {
                float ta = float(qmask[size_t(y) * 26u + x]) / 255.0f;
                rr = rr * (1.0f - ta) + 255.0f * ta;
                gg = gg * (1.0f - ta) + 255.0f * ta;
                bcv = bcv * (1.0f - ta) + 255.0f * ta;
            } else if (x >= 27 && x < 71) {
                float ta = float(lmask[size_t(y) * 44u + (x - 27u)]) / 255.0f;
                rr = rr * (1.0f - ta) + 245.0f * ta;
                gg = gg * (1.0f - ta) + 248.0f * ta;
                bcv = bcv * (1.0f - ta) + 255.0f * ta;
            }
            write_px(atlas, rx + x, ry + y,
                     scale_c(int(bcv), dim_rgb),
                     scale_c(int(gg), dim_rgb),
                     scale_c(int(rr), dim_rgb),
                     scale_c(int(sa * 255.0f), dim_a));
        }
    }
}

enum DpadHighlight : uint8_t {
    DP_DARK = 0,
    DP_GRAY = 1,
    DP_CYAN = 2,
};

void draw_wasd_cluster_48(BadgePainter& painter, uint8_t* atlas, uint32_t rx, uint32_t ry,
                          const std::string& lu, const std::string& ld,
                          const std::string& ll, const std::string& lr,
                          DpadHighlight u, DpadHighlight d, DpadHighlight l, DpadHighlight r) {
    // Clear 48x48 tile first
    for (uint32_t y = 0; y < 48; ++y) {
        for (uint32_t x = 0; x < 48; ++x) {
            write_px(atlas, rx + x, ry + y, 0, 0, 0, 0);
        }
    }
    struct KeySpec { const char* lbl; uint32_t kx, ky; DpadHighlight hl; };
    const KeySpec keys[4] = {
        {lu.c_str(), 16,  6, u},
        {ll.c_str(),  1, 24, l},
        {ld.c_str(), 16, 24, d},
        {lr.c_str(), 31, 24, r},
    };
    for (const auto& k : keys) {
        uint8_t br = 90, bg = 98, bb = 112;
        uint8_t fr = 24, fg = 28, fb = 36;
        uint8_t tr = 155, tg = 165, tb = 180;
        if (k.hl == DP_GRAY) {
            br = 175; bg = 185; bb = 200;
            fr = 62;  fg = 70;  fb = 84;
            tr = 235; tg = 240; tb = 248;
        } else if (k.hl == DP_CYAN) {
            br = 90;  bg = 250; bb = 232;
            fr = 20;  fg = 148; fb = 148;
            tr = 255; tg = 255; tb = 255;
        }
        draw_keycap_rect(painter, atlas, rx + k.kx, ry + k.ky, 16, 17, k.lbl,
                         false, br, bg, bb, fr, fg, fb, tr, tg, tb, VAR_ACTIVE);
    }
}

std::vector<uint8_t> build_styled_atlas(const std::vector<uint8_t>& orig_atlas, int style, bool swap_pad) {
    std::vector<uint8_t> out = orig_atlas;
    if (out.size() != kAtlasBytes) {
        return out;
    }

    struct ButtonSlot {
        uint32_t x, y, w, h;
        IconVariant var;
    };
    const ButtonSlot circle_slots[] = {{33, 852, 32, 32, VAR_ACTIVE}, {66, 852, 32, 32, VAR_DIM}, {429, 852, 32, 32, VAR_FLAT}};
    const ButtonSlot cross_slots[]  = {{99, 852, 32, 32, VAR_ACTIVE}, {132, 852, 32, 32, VAR_DIM}, {462, 852, 32, 32, VAR_FLAT}};

    if (style == STYLE_PLAYSTATION) {
        if (swap_pad) {
            // Physically swap original PS4 Circle and Cross icon tiles when Confirm/Cancel is swapped
            for (int i = 0; i < 3; ++i) {
                for (uint32_t y = 0; y < 32; ++y) {
                    for (uint32_t x = 0; x < 32; ++x) {
                        const ColorBGRA c0 = read_px(orig_atlas.data(), circle_slots[i].x + x, circle_slots[i].y + y);
                        const ColorBGRA c1 = read_px(orig_atlas.data(), cross_slots[i].x + x, cross_slots[i].y + y);
                        write_px(out.data(), circle_slots[i].x + x, circle_slots[i].y + y, c1.b, c1.g, c1.r, c1.a);
                        write_px(out.data(), cross_slots[i].x + x, cross_slots[i].y + y, c0.b, c0.g, c0.r, c0.a);
                    }
                }
            }
        }
        return out;
    }

    BadgePainter painter;
    const std::string k_confirm = clean_key_token("SRWOGMD_KEY_CONFIRM", "mouse1");
    const std::string k_cancel  = clean_key_token("SRWOGMD_KEY_CANCEL", "mouse2");
    const std::string k_tri     = clean_key_token("SRWOGMD_KEY_TRIANGLE", "mouse3");
    const std::string k_sq      = clean_key_token("SRWOGMD_KEY_SQUARE", "LeftShift");
    const std::string k_l1      = clean_key_token("SRWOGMD_KEY_L1", "Q");
    const std::string k_r1      = clean_key_token("SRWOGMD_KEY_R1", "E");
    const std::string k_l2      = clean_key_token("SRWOGMD_KEY_L2", "1");
    const std::string k_r2      = clean_key_token("SRWOGMD_KEY_R2", "3");
    const std::string k_l3      = clean_key_token("SRWOGMD_KEY_L3", "V");
    const std::string k_r3      = clean_key_token("SRWOGMD_KEY_R3", "B");
    const std::string k_opt     = clean_key_token("SRWOGMD_KEY_OPTIONS", "Tab");
    const std::string k_tp      = clean_key_token("SRWOGMD_KEY_TOUCHPAD", "C");
    const std::string k_up      = clean_key_token("SRWOGMD_KEY_UP", "W");
    const std::string k_down    = clean_key_token("SRWOGMD_KEY_DOWN", "S");
    const std::string k_left    = clean_key_token("SRWOGMD_KEY_LEFT", "A");
    const std::string k_right   = clean_key_token("SRWOGMD_KEY_RIGHT", "D");
    const char* native_cross_env = std::getenv("SRWOGMD_NATIVE_CROSS");
    const bool native_cross = (native_cross_env && std::strcmp(native_cross_env, "1") == 0);

    const std::string k_circle_lbl = native_cross ? k_cancel : k_confirm;
    const std::string k_cross_lbl  = native_cross ? k_confirm : k_cancel;

    auto paint_group = [&](const ButtonSlot* slots, size_t n, const std::string& label, bool circle_shape,
                           uint8_t br, uint8_t bg, uint8_t bb,
                           uint8_t fr, uint8_t fg, uint8_t fb,
                           uint8_t tr, uint8_t tg, uint8_t tb) {
        for (size_t i = 0; i < n; ++i) {
            draw_keycap_rect(painter, out.data(), slots[i].x, slots[i].y, slots[i].w, slots[i].h,
                             label, circle_shape, br, bg, bb, fr, fg, fb, tr, tg, tb, slots[i].var);
        }
    };

    const ButtonSlot tri_slots[]    = {{165, 852, 32, 32, VAR_ACTIVE}, {198, 852, 32, 32, VAR_DIM}, {0, 885, 32, 32, VAR_FLAT}};
    const ButtonSlot sq_slots[]     = {{231, 852, 32, 32, VAR_ACTIVE}, {264, 852, 32, 32, VAR_DIM}, {33, 885, 32, 32, VAR_FLAT}};
    const ButtonSlot l3_slots[]     = {{297, 852, 32, 32, VAR_ACTIVE}, {330, 852, 32, 32, VAR_DIM}, {66, 885, 32, 32, VAR_FLAT}};
    const ButtonSlot r3_slots[]     = {{363, 852, 32, 32, VAR_ACTIVE}, {396, 852, 32, 32, VAR_DIM}, {99, 885, 32, 32, VAR_FLAT}};
    const ButtonSlot l1_slots[]     = {{0, 967, 32, 24, VAR_ACTIVE}, {33, 967, 32, 24, VAR_DIM}, {264, 967, 32, 24, VAR_FLAT}};
    const ButtonSlot r1_slots[]     = {{66, 967, 32, 24, VAR_ACTIVE}, {99, 967, 32, 24, VAR_DIM}, {297, 967, 32, 24, VAR_FLAT}};
    const ButtonSlot l2_slots[]     = {{132, 967, 32, 24, VAR_ACTIVE}, {165, 967, 32, 24, VAR_DIM}, {330, 967, 32, 24, VAR_FLAT}};
    const ButtonSlot r2_slots[]     = {{198, 967, 32, 24, VAR_ACTIVE}, {231, 967, 32, 24, VAR_DIM}, {363, 967, 32, 24, VAR_FLAT}};
    const ButtonSlot opt_slots[]    = {{0, 792, 42, 24, VAR_ACTIVE}, {385, 792, 42, 24, VAR_DIM}, {274, 942, 42, 24, VAR_FLAT}};
    const ButtonSlot tp_slots[]     = {{428, 792, 42, 24, VAR_ACTIVE}, {231, 942, 42, 24, VAR_DIM}, {317, 942, 42, 24, VAR_FLAT}};

    if (style == STYLE_KBM) {
        paint_group(circle_slots, 3, k_circle_lbl, false, 95, 225, 245, 22, 46, 62, 250, 252, 255);
        paint_group(cross_slots,  3, k_cross_lbl,  false, 225, 115, 115, 48, 24, 28, 250, 245, 245);
        paint_group(tri_slots,    3, k_tri,        false, 110, 220, 145, 24, 48, 34, 245, 255, 248);
        paint_group(sq_slots,     3, k_sq,         false, 225, 155, 235, 46, 28, 52, 255, 248, 255);
        paint_group(l3_slots,     3, k_l3,         false, 160, 175, 195, 32, 36, 44, 245, 248, 255);
        paint_group(r3_slots,     3, k_r3,         false, 160, 175, 195, 32, 36, 44, 245, 248, 255);
        paint_group(l1_slots,     3, k_l1,         false, 175, 190, 210, 34, 38, 48, 250, 252, 255);
        paint_group(r1_slots,     3, k_r1,         false, 175, 190, 210, 34, 38, 48, 250, 252, 255);
        paint_group(l2_slots,     3, k_l2,         false, 175, 190, 210, 34, 38, 48, 250, 252, 255);
        paint_group(r2_slots,     3, k_r2,         false, 175, 190, 210, 34, 38, 48, 250, 252, 255);
        paint_group(opt_slots,    3, k_opt,        false, 175, 190, 210, 30, 34, 42, 250, 252, 255);
        paint_group(tp_slots,     3, k_tp,         false, 130, 200, 225, 28, 36, 46, 250, 252, 255);
        draw_help_touchpad_badge(painter, out.data(), 410, 456, k_tp, 120, 210, 235, false);
        draw_help_touchpad_badge(painter, out.data(), 410, 489, k_tp, 120, 210, 235, true);

        // Replace 48x48 PS4 D-Pad prompt boxes with highlighted directional keycaps
        auto dp = [&](uint32_t x, uint32_t y, DpadHighlight u, DpadHighlight d, DpadHighlight l, DpadHighlight r) {
            draw_wasd_cluster_48(painter, out.data(), x, y, k_up, k_down, k_left, k_right, u, d, l, r);
        };
        dp(  0, 535, DP_GRAY, DP_GRAY, DP_DARK, DP_DARK);
        dp( 49, 535, DP_CYAN, DP_GRAY, DP_DARK, DP_DARK);
        dp( 98, 535, DP_GRAY, DP_CYAN, DP_DARK, DP_DARK);
        dp(147, 535, DP_DARK, DP_DARK, DP_GRAY, DP_GRAY);
        dp(196, 535, DP_DARK, DP_DARK, DP_CYAN, DP_GRAY);
        dp(245, 535, DP_DARK, DP_DARK, DP_GRAY, DP_CYAN);
        dp(294, 535, DP_DARK, DP_DARK, DP_DARK, DP_DARK);
        dp(343, 535, DP_DARK, DP_DARK, DP_DARK, DP_DARK);
        dp(392, 535, DP_CYAN, DP_DARK, DP_DARK, DP_DARK);
        dp(441, 535, DP_DARK, DP_CYAN, DP_DARK, DP_DARK);
        dp(  0, 584, DP_GRAY, DP_GRAY, DP_DARK, DP_DARK);
        dp( 49, 584, DP_DARK, DP_DARK, DP_GRAY, DP_GRAY);
        dp( 98, 584, DP_GRAY, DP_DARK, DP_DARK, DP_DARK);
        dp(147, 584, DP_DARK, DP_DARK, DP_DARK, DP_DARK);
        dp(196, 584, DP_DARK, DP_GRAY, DP_DARK, DP_DARK);
        dp(245, 584, DP_DARK, DP_DARK, DP_DARK, DP_DARK);
        dp(294, 584, DP_DARK, DP_DARK, DP_CYAN, DP_CYAN);
        dp(343, 584, DP_CYAN, DP_CYAN, DP_DARK, DP_DARK);
        dp(392, 584, DP_GRAY, DP_GRAY, DP_GRAY, DP_GRAY);
        dp(441, 584, DP_DARK, DP_DARK, DP_DARK, DP_DARK);
    } else if (style == STYLE_XBOX) {
        const ButtonSlot* xb_b = swap_pad ? cross_slots : circle_slots;
        const ButtonSlot* xb_a = swap_pad ? circle_slots : cross_slots;
        paint_group(xb_b,         3, "B",    true,  235,  65,  65, 42, 18, 18, 255, 110, 110);
        paint_group(xb_a,         3, "A",    true,   75, 215,  90, 18, 42, 22, 115, 245, 125);
        paint_group(tri_slots,    3, "Y",    true,  235, 195,  55, 44, 38, 14, 255, 220,  85);
        paint_group(sq_slots,     3, "X",    true,   70, 155, 245, 18, 30, 52, 110, 190, 255);
        paint_group(l3_slots,     3, "LS",   true,  155, 165, 180, 28, 32, 38, 240, 244, 250);
        paint_group(r3_slots,     3, "RS",   true,  155, 165, 180, 28, 32, 38, 240, 244, 250);
        paint_group(l1_slots,     3, "LB",   false, 175, 185, 200, 32, 36, 44, 245, 248, 255);
        paint_group(r1_slots,     3, "RB",   false, 175, 185, 200, 32, 36, 44, 245, 248, 255);
        paint_group(l2_slots,     3, "LT",   false, 175, 185, 200, 32, 36, 44, 245, 248, 255);
        paint_group(r2_slots,     3, "RT",   false, 175, 185, 200, 32, 36, 44, 245, 248, 255);
        paint_group(opt_slots,    3, "MENU", false, 175, 185, 200, 28, 32, 40, 245, 248, 255);
        paint_group(tp_slots,     3, "VIEW", false, 175, 185, 200, 28, 32, 40, 245, 248, 255);
        draw_help_touchpad_badge(painter, out.data(), 410, 456, "VIEW", 130, 210, 235, false);
        draw_help_touchpad_badge(painter, out.data(), 410, 489, "VIEW", 130, 210, 235, true);
    } else if (style == STYLE_SWITCH) {
        const ButtonSlot* sw_a = swap_pad ? cross_slots : circle_slots;
        const ButtonSlot* sw_b = swap_pad ? circle_slots : cross_slots;
        paint_group(sw_a,         3, "A",  true,  235,  80,  80, 34, 24, 28, 255, 145, 145);
        paint_group(sw_b,         3, "B",  true,  180, 190, 205, 30, 34, 42, 245, 248, 255);
        paint_group(tri_slots,    3, "X",  true,  180, 190, 205, 30, 34, 42, 245, 248, 255);
        paint_group(sq_slots,     3, "Y",  true,  180, 190, 205, 30, 34, 42, 245, 248, 255);
        paint_group(l3_slots,     3, "LS", true,  155, 165, 180, 28, 32, 38, 240, 244, 250);
        paint_group(r3_slots,     3, "RS", true,  155, 165, 180, 28, 32, 38, 240, 244, 250);
        paint_group(l1_slots,     3, "L",  false, 175, 185, 200, 32, 36, 44, 245, 248, 255);
        paint_group(r1_slots,     3, "R",  false, 175, 185, 200, 32, 36, 44, 245, 248, 255);
        paint_group(l2_slots,     3, "ZL", false, 175, 185, 200, 32, 36, 44, 245, 248, 255);
        paint_group(r2_slots,     3, "ZR", false, 175, 185, 200, 32, 36, 44, 245, 248, 255);
        paint_group(opt_slots,    3, "+",  false, 175, 185, 200, 28, 32, 40, 245, 248, 255);
        paint_group(tp_slots,     3, "-",  false, 175, 185, 200, 28, 32, 40, 245, 248, 255);
        draw_help_touchpad_badge(painter, out.data(), 410, 456, "-", 130, 210, 235, false);
        draw_help_touchpad_badge(painter, out.data(), 410, 489, "-", 130, 210, 235, true);
    }

    return out;
}

const char* style_name(int s) {
    switch (s) {
    case STYLE_PLAYSTATION: return "playstation";
    case STYLE_XBOX:        return "xbox";
    case STYLE_SWITCH:      return "switch";
    case STYLE_KBM:         return "keyboard";
    default:                return "unknown";
    }
}

struct PromptState {
    std::mutex mu;
    uint64_t tracked_addr = 0;
    int applied_style = -1;
    bool applied_swap = false;
    std::vector<uint8_t> orig_ps_atlas;
    std::array<std::vector<uint8_t>, STYLE_COUNT> variants;
    int diag_logged = 0;
};

PromptState& state() {
    static PromptState s;
    return s;
}

std::atomic<bool> g_has_tracked{false};
std::atomic<int>  g_last_style{-1};
std::atomic<bool> g_last_swap{false};

} // namespace

void OnTextureRefresh(uint32_t width, uint32_t height, uint32_t pixel_format,
                      uint64_t guest_address, uint64_t guest_size,
                      VideoCore::TextureCache& /*tc*/) {
    if (width != kAtlasWidth || height != kAtlasHeight || guest_size < kAtlasBytes) {
        return;
    }

    PromptState& st = state();
    std::scoped_lock lock{st.mu};

    if (st.tracked_addr == guest_address && !st.orig_ps_atlas.empty()) {
        return;
    }

    if (st.diag_logged < 5) {
        std::fprintf(stderr, "[Prompts] Inspecting %ux%u texture upload: fmt=%u addr=0x%llx size=%llu\n",
                     width, height, pixel_format,
                     static_cast<unsigned long long>(guest_address),
                     static_cast<unsigned long long>(guest_size));
        ++st.diag_logged;
    }

    if (runtime_memory_clamp(uintptr_t(guest_address), kAtlasBytes) < kAtlasBytes) {
        return;
    }

    const uint8_t* mem = reinterpret_cast<const uint8_t*>(uintptr_t(guest_address));
    const bool match = rect_has_color(mem,  33, 852, 32, 32, is_ps_circle_red) &&
                       rect_has_color(mem,  99, 852, 32, 32, is_ps_cross_blue) &&
                       rect_has_color(mem, 165, 852, 32, 32, is_ps_tri_green);
    if (!match) {
        return;
    }

    // Capture authentic unmodified PlayStation atlas and invalidate stale style variants
    for (int i = 0; i < STYLE_COUNT; ++i) st.variants[i].clear();
    st.orig_ps_atlas.resize(kAtlasBytes);
    std::memcpy(st.orig_ps_atlas.data(), mem, kAtlasBytes);
    st.tracked_addr = guest_address;
    st.applied_style = STYLE_PLAYSTATION;
    st.applied_swap = false;

    std::fprintf(stderr, "[Prompts] Tracked exFont0100 button atlas at 0x%llx (512x1280 BGRA8)\n",
                 static_cast<unsigned long long>(guest_address));

    const int desired = std::clamp(runtime_pad_active_prompt_style(), 0, STYLE_COUNT - 1);
    const bool want_swap = ps4rtgpu_swap_confirm() != 0;
    if (desired != STYLE_PLAYSTATION || want_swap) {
        st.variants[desired] = build_styled_atlas(st.orig_ps_atlas, desired, want_swap);
        if (runtime_memory_write_backing(uintptr_t(guest_address), st.variants[desired].data(), kAtlasBytes)) {
            st.applied_style = desired;
            st.applied_swap = want_swap;
            std::fprintf(stderr, "[Prompts] Switched in-game button prompts -> %s (swap=%d)\n",
                         style_name(desired), int(want_swap));
        } else {
            std::fprintf(stderr, "[Prompts] WARNING: runtime_memory_write_backing failed on initial apply\n");
        }
    }

    g_last_style.store(st.applied_style, std::memory_order_release);
    g_last_swap.store(st.applied_swap, std::memory_order_release);
    g_has_tracked.store(true, std::memory_order_release);
}

void ApplyIfNeeded(VideoCore::TextureCache& tc) {
    if (!g_has_tracked.load(std::memory_order_acquire)) {
        return;
    }
    const int desired = std::clamp(runtime_pad_active_prompt_style(), 0, STYLE_COUNT - 1);
    const bool want_swap = ps4rtgpu_swap_confirm() != 0;
    if (desired == g_last_style.load(std::memory_order_relaxed) &&
        want_swap == g_last_swap.load(std::memory_order_relaxed)) {
        return;
    }

    PromptState& st = state();
    std::scoped_lock lock{st.mu};
    if (!st.tracked_addr || st.orig_ps_atlas.empty()) {
        return;
    }
    if (want_swap != st.applied_swap) {
        for (int i = 0; i < STYLE_COUNT; ++i) st.variants[i].clear();
    }
    if (desired == st.applied_style && want_swap == st.applied_swap) {
        g_last_style.store(desired, std::memory_order_release);
        g_last_swap.store(want_swap, std::memory_order_release);
        return;
    }

    if (st.variants[desired].empty()) {
        st.variants[desired] = build_styled_atlas(st.orig_ps_atlas, desired, want_swap);
    }
    if (runtime_memory_write_backing(uintptr_t(st.tracked_addr), st.variants[desired].data(), kAtlasBytes)) {
        tc.NoteBackingWrite(::VAddr(st.tracked_addr), kAtlasBytes);
        st.applied_style = desired;
        st.applied_swap = want_swap;
        g_last_style.store(desired, std::memory_order_release);
        g_last_swap.store(want_swap, std::memory_order_release);
        std::fprintf(stderr, "[Prompts] Switched in-game button prompts -> %s (swap=%d)\n",
                     style_name(desired), int(want_swap));
    }
}

} // namespace Ps4RtButtonPrompts
