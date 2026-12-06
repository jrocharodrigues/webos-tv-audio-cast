#include "ui_render.h"
#include <ft2build.h>
#include FT_FREETYPE_H
#include <algorithm>
#include <math.h>
#include <stdio.h>
#include <string.h>

static FT_Library g_ft = NULL;
static FT_Face g_face_reg = NULL;
static FT_Face g_face_bold = NULL;

void ui_init() {
    if (FT_Init_FreeType(&g_ft) == 0) {
        if (FT_New_Face(g_ft, "/usr/share/fonts/LG_Display-Regular.ttf", 0, &g_face_reg) != 0)
            if (FT_New_Face(g_ft, "/usr/share/fonts/DroidSans.ttf", 0, &g_face_reg) != 0)
                FT_New_Face(g_ft, "/System/Library/Fonts/Supplemental/Arial.ttf", 0, &g_face_reg);
        if (FT_New_Face(g_ft, "/usr/share/fonts/LG_Smart_UI-Bold.ttf", 0, &g_face_bold) != 0)
            if (FT_New_Face(g_ft, "/usr/share/fonts/DroidSans.ttf", 0, &g_face_bold) != 0)
                FT_New_Face(g_ft, "/System/Library/Fonts/Supplemental/Arial Bold.ttf", 0, &g_face_bold);
    }
}

void ui_shutdown() {
    if (g_face_reg) { FT_Done_Face(g_face_reg); g_face_reg = NULL; }
    if (g_face_bold) { FT_Done_Face(g_face_bold); g_face_bold = NULL; }
    if (g_ft) { FT_Done_FreeType(g_ft); g_ft = NULL; }
}

struct Color {
    uint8_t r, g, b, a;
};

static inline uint32_t premul_argb(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    uint32_t pr = (r * a + 127) / 255;
    uint32_t pg = (g * a + 127) / 255;
    uint32_t pb = (b * a + 127) / 255;
    return ((uint32_t)a << 24) | (pr << 16) | (pg << 8) | pb;
}

static inline void blend_px(uint32_t *dst, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (a == 0) return;
    if (a == 255) {
        *dst = ((uint32_t)255 << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
        return;
    }
    uint32_t d = *dst;
    uint32_t da = (d >> 24) & 0xFF;
    uint32_t dr = (d >> 16) & 0xFF;
    uint32_t dg = (d >> 8) & 0xFF;
    uint32_t db = d & 0xFF;
    uint32_t inv = 255 - a;
    uint32_t oa = a + (da * inv + 127) / 255;
    uint32_t or_ = (r * a + dr * inv + 127) / 255;
    uint32_t og = (g * a + dg * inv + 127) / 255;
    uint32_t ob = (b * a + db * inv + 127) / 255;
    *dst = (oa << 24) | (or_ << 16) | (og << 8) | ob;
}

static void fill_screen(uint32_t *pixels, int w, int h, Color c) {
    uint32_t v = premul_argb(c.r, c.g, c.b, c.a);
    int n = w * h;
    for (int i = 0; i < n; i++) pixels[i] = v;
}

static inline float sd_round_box(float px, float py, float hx, float hy, float r) {
    float qx = fabsf(px) - hx + r;
    float qy = fabsf(py) - hy + r;
    float ox = qx > 0 ? qx : 0;
    float oy = qy > 0 ? qy : 0;
    float m = qx > qy ? qx : qy;
    return sqrtf(ox * ox + oy * oy) + (m < 0 ? m : 0) - r;
}

static void draw_round_rect(uint32_t *pixels, int W, int H,
                            double x, double y, double w, double h, double r,
                            Color fill, Color border, double border_w) {
    float cx = (float)(x + w * 0.5);
    float cy = (float)(y + h * 0.5);
    float hx = (float)(w * 0.5);
    float hy = (float)(h * 0.5);
    float rad = (float)std::min(r, std::min(w, h) * 0.5);
    float bw = (float)border_w;

    int x0 = std::max(0, (int)floor(x - bw - 2));
    int y0 = std::max(0, (int)floor(y - bw - 2));
    int x1 = std::min(W - 1, (int)ceil(x + w + bw + 2));
    int y1 = std::min(H - 1, (int)ceil(y + h + bw + 2));

    for (int py = y0; py <= y1; py++) {
        uint32_t *row = pixels + py * W;
        float dy = (py + 0.5f) - cy;
        for (int px = x0; px <= x1; px++) {
            float dx = (px + 0.5f) - cx;
            float d = sd_round_box(dx, dy, hx, hy, rad);
            if (fill.a > 0) {
                float cov = std::min(1.0f, std::max(0.0f, 0.5f - d));
                if (cov > 0.0f) {
                    blend_px(&row[px], fill.r, fill.g, fill.b, (uint8_t)(fill.a * cov + 0.5f));
                }
            }
            if (border.a > 0 && bw > 0.0f) {
                float bd = fabsf(d) - bw * 0.5f;
                float cov = std::min(1.0f, std::max(0.0f, 0.5f - bd));
                if (cov > 0.0f) {
                    blend_px(&row[px], border.r, border.g, border.b, (uint8_t)(border.a * cov + 0.5f));
                }
            }
        }
    }
}

static void draw_circle_ring(uint32_t *pixels, int W, int H,
                             double cx, double cy, double r, double bw, Color c, bool filled) {
    int x0 = std::max(0, (int)floor(cx - r - bw - 2));
    int y0 = std::max(0, (int)floor(cy - r - bw - 2));
    int x1 = std::min(W - 1, (int)ceil(cx + r + bw + 2));
    int y1 = std::min(H - 1, (int)ceil(cy + r + bw + 2));
    for (int py = y0; py <= y1; py++) {
        for (int px = x0; px <= x1; px++) {
            float dist = sqrtf((px + 0.5f - (float)cx) * (px + 0.5f - (float)cx) +
                               (py + 0.5f - (float)cy) * (py + 0.5f - (float)cy)) - (float)r;
            float cov = filled ? std::min(1.0f, std::max(0.0f, 0.5f - dist))
                               : std::min(1.0f, std::max(0.0f, 0.5f - (fabsf(dist) - (float)bw * 0.5f)));
            if (cov > 0.0f) {
                blend_px(&pixels[py * W + px], c.r, c.g, c.b, (uint8_t)(c.a * cov + 0.5f));
            }
        }
    }
}

static void draw_target_icon(uint32_t *pixels, int W, int H,
                             const std::string &type, double cx, double cy, Color c) {
    Color none = {0, 0, 0, 0};
    if (type == "audio") {
        draw_round_rect(pixels, W, H, cx - 7, cy - 10, 14, 20, 3, none, c, 1.8);
        draw_circle_ring(pixels, W, H, cx, cy - 3.5, 2.8, 1.6, c, false);
        draw_circle_ring(pixels, W, H, cx, cy + 4.5, 1.8, 0.0, c, true);
    } else if (type == "group") {
        draw_round_rect(pixels, W, H, cx - 10, cy - 9, 12, 16, 2.5, none, c, 1.8);
        draw_round_rect(pixels, W, H, cx - 2, cy - 4, 12, 16, 2.5, none, c, 1.8);
    } else {
        draw_round_rect(pixels, W, H, cx - 11, cy - 8, 22, 14, 2.5, none, c, 1.8);
        draw_round_rect(pixels, W, H, cx - 5, cy + 8, 10, 2.0, 1.0, c, none, 0);
    }
}

static uint32_t next_utf8(const char *&p) {
    unsigned char c = (unsigned char)*p;
    if (!c) return 0;
    if (c < 0x80) { p++; return c; }
    uint32_t cp = 0;
    int extra = 0;
    if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; extra = 1; }
    else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; extra = 2; }
    else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; extra = 3; }
    else { p++; return '?'; }
    p++;
    for (int i = 0; i < extra && (*p & 0xC0) == 0x80; i++) {
        cp = (cp << 6) | ((unsigned char)*p & 0x3F);
        p++;
    }
    return cp;
}

static FT_Face get_face(bool bold, int px_size) {
    FT_Face f = bold ? (g_face_bold ? g_face_bold : g_face_reg)
                     : (g_face_reg ? g_face_reg : g_face_bold);
    if (f) FT_Set_Pixel_Sizes(f, 0, (FT_UInt)px_size);
    return f;
}

static double measure_text(bool bold, int px_size, const std::string &text) {
    FT_Face f = get_face(bold, px_size);
    if (!f) return text.size() * px_size * 0.55;
    double adv = 0;
    const char *p = text.c_str();
    while (*p) {
        uint32_t cp = next_utf8(p);
        if (FT_Load_Char(f, cp, FT_LOAD_DEFAULT) == 0)
            adv += f->glyph->advance.x / 64.0;
    }
    return adv;
}

static void draw_text(uint32_t *pixels, int W, int H, bool bold, int px_size,
                      const std::string &text, double x, double baseline_y, Color c, double max_w = 0) {
    FT_Face f = get_face(bold, px_size);
    if (!f) return;

    std::string out = text;
    if (max_w > 0 && measure_text(bold, px_size, out) > max_w) {
        while (out.size() > 3) {
            out.pop_back();
            while (!out.empty() && ((unsigned char)out.back() & 0xC0) == 0x80) out.pop_back();
            std::string cand = out + "...";
            if (measure_text(bold, px_size, cand) <= max_w) {
                out = cand;
                break;
            }
        }
    }

    double pen_x = x;
    const char *p = out.c_str();
    while (*p) {
        uint32_t cp = next_utf8(p);
        if (FT_Load_Char(f, cp, FT_LOAD_RENDER) != 0) continue;
        FT_GlyphSlot g = f->glyph;
        int gx = (int)round(pen_x) + g->bitmap_left;
        int gy = (int)round(baseline_y) - g->bitmap_top;
        int bw = (int)g->bitmap.width;
        int bh = (int)g->bitmap.rows;
        for (int row = 0; row < bh; row++) {
            int dy = gy + row;
            if (dy < 0 || dy >= H) continue;
            for (int col = 0; col < bw; col++) {
                int dx = gx + col;
                if (dx < 0 || dx >= W) continue;
                uint8_t ga = g->bitmap.buffer[row * g->bitmap.pitch + col];
                if (ga == 0) continue;
                uint8_t a = (uint8_t)((ga * c.a + 127) / 255);
                blend_px(&pixels[dy * W + dx], c.r, c.g, c.b, a);
            }
        }
        pen_x += g->advance.x / 64.0;
    }
}

void ui_render(uint32_t *pixels, int W, int H, UiState &st) {
    st.items.clear();
    Color none = {0, 0, 0, 0};

    /* Subtle webOS Quick-Settings style backdrop scrim */
    fill_screen(pixels, W, H, {0, 0, 0, 38});

    /* webOS 23/24 neutral graphite palette */
    const Color panel_bg   = {24, 26, 31, 244};
    const Color panel_bd   = {54, 59, 69, 230};
    const Color item_bg    = {34, 37, 44, 255};
    const Color item_bd    = {48, 52, 62, 255};
    const Color focus_bg   = {238, 241, 246, 255}; /* LG high-contrast white focus pill */
    const Color focus_fg   = {20, 22, 26, 255};
    const Color text_pri   = {240, 242, 246, 255};
    const Color text_sec   = {146, 153, 166, 255};
    const Color lg_accent  = {207, 6, 82, 255};    /* LG webOS signature crimson */
    const Color play_green = {46, 204, 113, 255};

    const double dw = 560.0;
    const int max_rows = 5;
    int n_targets = (int)st.targets.size();
    int vis_rows = max_rows;
    const double row_h = 62.0;
    const double row_gap = 10.0;
    const double list_h = vis_rows * row_h + (vis_rows - 1) * row_gap;
    bool has_target = !st.current_target.empty();
    const double ctrl_h = 156.0;
    const double dh = 116.0 + 46.0 + list_h + 20.0 + ctrl_h + 44.0;
    const double dx = 48.0;
    const double dy = (H - dh) * 0.5;

    /* Panel shadow + container */
    draw_round_rect(pixels, W, H, dx - 6, dy - 4, dw + 12, dh + 16, 20, {0, 0, 0, 120}, none, 0);
    draw_round_rect(pixels, W, H, dx, dy, dw, dh, 16, panel_bg, panel_bd, 1.2);

    double pad = 26.0;
    double cur_y = dy + 28.0;

    /* Header: TV Audio Cast */
    draw_text(pixels, W, H, true, 28, "TV Audio Cast", dx + pad, cur_y + 25, text_pri);

    std::string sub_line = "Select a Cast device";
    if (st.status.state == "PLAYING") {
        std::string src = st.status.source.empty() ? "TV" : st.status.source;
        sub_line = src + (st.current_target.empty() ? "" : ("  ·  " + st.current_target));
        if (has_target && st.status.has_volume) {
            char vbuf[24];
            snprintf(vbuf, sizeof(vbuf), "  ·  %d%%", (int)round(std::min(1.0, std::max(0.0, st.status.volume)) * 100.0));
            sub_line += vbuf;
        }
    } else if (st.status.state == "BUFFERING" || st.status.state == "UNKNOWN") {
        sub_line = "Connecting to " + (st.current_target.empty() ? "device" : st.current_target) + "...";
    } else if (st.status.state == "offline") {
        sub_line = "Service offline";
    } else if (!st.status.source.empty()) {
        sub_line = st.status.source +
                   (st.current_target.empty() ? "  ·  Select device" : ("  ·  " + st.current_target));
    }
    draw_text(pixels, W, H, false, 18, sub_line, dx + pad, cur_y + 50, text_sec, dw - 2 * pad - 130.0);

    /* Minimal webOS status pill with dot */
    std::string badge_txt = "Offline";
    Color dot_col = {115, 122, 134, 255};
    Color badge_bg = item_bg;
    Color badge_fg = text_sec;
    if (st.status.state == "PLAYING") {
        badge_txt = "Playing";
        dot_col = play_green;
        badge_bg = {28, 62, 42, 255};
        badge_fg = {160, 240, 190, 255};
    } else if (st.status.state == "BUFFERING" || st.status.state == "UNKNOWN") {
        badge_txt = "Connecting";
        dot_col = {241, 196, 15, 255};
        badge_bg = {62, 54, 24, 255};
        badge_fg = {245, 215, 110, 255};
    } else if (st.status.state == "idle") {
        badge_txt = "Ready";
        dot_col = {146, 153, 166, 255};
    }
    double btw = measure_text(true, 17, badge_txt);
    double bw = btw + 40.0, bh = 32.0;
    double bx = dx + dw - pad - bw, by = cur_y + 2.0;
    draw_round_rect(pixels, W, H, bx, by, bw, bh, 16.0, badge_bg, none, 0);
    draw_circle_ring(pixels, W, H, bx + 15.0, by + 16.0, 4.0, 0, dot_col, true);
    draw_text(pixels, W, H, true, 17, badge_txt, bx + 26.0, by + 22.0, badge_fg);

    /* Hairline divider */
    draw_round_rect(pixels, W, H, dx + pad, cur_y + 66.0, dw - 2 * pad, 1.0, 0.0, {46, 50, 60, 220}, none, 0);
    cur_y += 80.0;

    /* Section header + Scan */
    if (st.scroll_offset > n_targets - vis_rows) st.scroll_offset = std::max(0, n_targets - vis_rows);
    if (st.scroll_offset < 0) st.scroll_offset = 0;

    char sec_lbl[64];
    if (n_targets > 0) {
        int cur_num = (st.focus_index >= 1 && st.focus_index <= vis_rows)
                          ? (st.scroll_offset + st.focus_index)
                          : (st.scroll_offset + 1);
        cur_num = std::max(1, std::min(n_targets, cur_num));
        snprintf(sec_lbl, sizeof(sec_lbl), "Cast Devices  %d/%d", cur_num, n_targets);
    } else {
        snprintf(sec_lbl, sizeof(sec_lbl), "Cast Devices");
    }
    draw_text(pixels, W, H, true, 18, sec_lbl, dx + pad, cur_y + 24.0, text_sec);

    double scan_w = 92.0, scan_h = 36.0;
    double scan_x = dx + dw - pad - scan_w, scan_y = cur_y - 2.0;
    int scan_idx = (int)st.items.size();
    st.items.push_back({scan_x, scan_y, scan_w, scan_h, ACT_SCAN, -1});
    bool scan_f = (st.focus_index == scan_idx);
    draw_round_rect(pixels, W, H, scan_x, scan_y, scan_w, scan_h, 9.0,
                    scan_f ? focus_bg : item_bg, scan_f ? none : item_bd, 1.0);
    double sw = measure_text(true, 17, "Scan");
    draw_text(pixels, W, H, true, 17, "Scan", scan_x + (scan_w - sw) * 0.5, scan_y + 24.0,
              scan_f ? focus_fg : text_pri);

    cur_y += 46.0;

    /* Target list (always reserves max_rows height for zero layout jump) */
    double list_w = dw - 2 * pad - (n_targets > max_rows ? 12.0 : 0.0);
    if (n_targets == 0) {
        draw_round_rect(pixels, W, H, dx + pad, cur_y, list_w, row_h, 12.0, item_bg, item_bd, 1.0);
        draw_text(pixels, W, H, false, 21,
                  st.scanning ? "Searching for Cast devices..." : "No Cast devices found",
                  dx + pad + 18.0, cur_y + 38.0, text_sec);
        cur_y += list_h + 20.0;
    } else {
        for (int i = 0; i < vis_rows; i++) {
            int idx = st.scroll_offset + i;
            if (idx >= n_targets) break;
            const CastTarget &t = st.targets[idx];
            double ry = cur_y + i * (row_h + row_gap);
            int item_idx = (int)st.items.size();
            st.items.push_back({dx + pad, ry, list_w, row_h, ACT_TARGET, idx});

            bool focused = (st.focus_index == item_idx);
            bool is_cur = (t.name == st.current_target);
            bool is_play = is_cur && st.playing;

            Color bg = item_bg;
            Color bd = item_bd;
            Color fg = text_pri;
            Color ic = text_sec;
            if (focused) {
                bg = focus_bg;
                bd = none;
                fg = focus_fg;
                ic = is_play ? Color{20, 140, 65, 255} : focus_fg;
            } else if (is_play) {
                bg = {28, 56, 40, 255};
                bd = play_green;
                ic = play_green;
            } else if (is_cur) {
                bg = {44, 48, 58, 255};
                bd = {92, 99, 114, 255};
                ic = text_pri;
            }

            draw_round_rect(pixels, W, H, dx + pad, ry, list_w, row_h, 12.0, bg, bd, is_play && !focused ? 1.5 : 1.0);
            draw_target_icon(pixels, W, H, t.type, dx + pad + 26.0, ry + row_h * 0.5, ic);

            double hint_reserve = (is_play || is_cur) ? 105.0 : 18.0;
            draw_text(pixels, W, H, focused || is_cur, 22, t.name,
                      dx + pad + 52.0, ry + 39.0, fg, list_w - 52.0 - hint_reserve);

            if (is_play || is_cur) {
                const char *htxt = is_play ? "Playing" : "Selected";
                Color hcol = focused ? (is_play ? Color{20, 130, 60, 255} : Color{80, 86, 98, 255})
                                     : (is_play ? play_green : text_sec);
                double hw = measure_text(true, 17, htxt);
                draw_text(pixels, W, H, true, 17, htxt,
                          dx + pad + list_w - 16.0 - hw, ry + 37.0, hcol);
            }
        }

        if (n_targets > max_rows) {
            double sb_x = dx + dw - pad - 5.0;
            double sb_h = list_h;
            draw_round_rect(pixels, W, H, sb_x, cur_y, 5.0, sb_h, 2.5, {42, 46, 54, 200}, none, 0);
            double thumb_h = std::max(26.0, sb_h * ((double)vis_rows / n_targets));
            double max_off = (double)(n_targets - vis_rows);
            double thumb_y = cur_y + (sb_h - thumb_h) * (st.scroll_offset / max_off);
            draw_round_rect(pixels, W, H, sb_x, thumb_y, 5.0, thumb_h, 2.5, {130, 138, 152, 230}, none, 0);
        }

        cur_y += list_h + 20.0;
    }

    /* Playback & Volume controls (always rendered; dimmed until a target is selected) */
    {
        double cw = dw - 2 * pad;
        double tog_h = 56.0;
        bool tog_f = false;
        if (has_target) {
            int tog_idx = (int)st.items.size();
            st.items.push_back({dx + pad, cur_y, cw, tog_h, ACT_TOGGLE, -1});
            tog_f = (st.focus_index == tog_idx);
        }

        Color dis_bg = {30, 33, 39, 255};
        Color dis_bd = {42, 46, 54, 255};
        Color dis_fg = {92, 98, 110, 255};

        Color tbg = !has_target ? dis_bg : (st.playing ? lg_accent : Color{44, 48, 58, 255});
        Color tfg = !has_target ? dis_fg : text_pri;
        Color tbd = !has_target ? dis_bd : (st.playing ? none : Color{76, 82, 96, 255});
        if (tog_f) {
            tbg = focus_bg;
            tfg = focus_fg;
            tbd = none;
        }
        draw_round_rect(pixels, W, H, dx + pad, cur_y, cw, tog_h, 12.0, tbg, tbd, 1.0);
        std::string tstr = !has_target ? "Select a Cast Device"
                                       : (st.playing ? "Stop Casting" : ("Cast to " + st.current_target));
        double tw = measure_text(true, 21, tstr);
        draw_text(pixels, W, H, true, 21, tstr, dx + pad + std::max(16.0, (cw - tw) * 0.5),
                  cur_y + 35.0, tfg, cw - 32.0);

        cur_y += tog_h + 16.0;

        /* Volume row: [ - ] [ bar ] [ + ] [ Mute ] */
        double btn_w = 52.0, btn_h = 50.0, mute_w = 108.0, gap = 12.0;
        double vx = dx + pad;
        bool vd_f = false;
        if (has_target) {
            int vd_idx = (int)st.items.size();
            st.items.push_back({vx, cur_y, btn_w, btn_h, ACT_VOL_DOWN, -1});
            vd_f = (st.focus_index == vd_idx);
        }
        draw_round_rect(pixels, W, H, vx, cur_y, btn_w, btn_h, 10.0,
                        !has_target ? dis_bg : (vd_f ? focus_bg : item_bg),
                        !has_target ? dis_bd : (vd_f ? none : item_bd), 1.0);
        draw_text(pixels, W, H, true, 24, "−", vx + 19.0, cur_y + 33.0,
                  !has_target ? dis_fg : (vd_f ? focus_fg : text_pri));

        double bar_x = vx + btn_w + gap;
        double bar_w = cw - (btn_w * 2 + mute_w + gap * 3);
        double bar_y = cur_y + (btn_h - 8.0) * 0.5;
        draw_round_rect(pixels, W, H, bar_x, bar_y, bar_w, 8.0, 4.0,
                        has_target ? Color{52, 56, 66, 255} : dis_bg, none, 0);

        double vol = (has_target && st.status.has_volume) ? std::min(1.0, std::max(0.0, st.status.volume)) : 0.0;
        if (has_target) {
            Color bar_fill = st.status.muted ? Color{100, 106, 118, 255} : text_pri;
            double fill_w = std::max(8.0, bar_w * vol);
            if (vol > 0.01) {
                draw_round_rect(pixels, W, H, bar_x, bar_y, fill_w, 8.0, 4.0, bar_fill, none, 0);
            }
            draw_circle_ring(pixels, W, H, bar_x + (vol > 0.01 ? fill_w : 4.0), cur_y + btn_h * 0.5,
                             8.0, 0, st.status.muted ? Color{125, 131, 142, 255} : text_pri, true);
        }

        double vp_x = bar_x + bar_w + gap;
        bool vp_f = false;
        if (has_target) {
            int vp_idx = (int)st.items.size();
            st.items.push_back({vp_x, cur_y, btn_w, btn_h, ACT_VOL_UP, -1});
            vp_f = (st.focus_index == vp_idx);
        }
        draw_round_rect(pixels, W, H, vp_x, cur_y, btn_w, btn_h, 10.0,
                        !has_target ? dis_bg : (vp_f ? focus_bg : item_bg),
                        !has_target ? dis_bd : (vp_f ? none : item_bd), 1.0);
        draw_text(pixels, W, H, true, 24, "+", vp_x + 19.0, cur_y + 33.0,
                  !has_target ? dis_fg : (vp_f ? focus_fg : text_pri));

        double mx = vp_x + btn_w + gap;
        bool m_f = false;
        if (has_target) {
            int m_idx = (int)st.items.size();
            st.items.push_back({mx, cur_y, mute_w, btn_h, ACT_MUTE, -1});
            m_f = (st.focus_index == m_idx);
        }
        Color mbg = !has_target ? dis_bg : (m_f ? focus_bg : (st.status.muted ? lg_accent : item_bg));
        Color mfg = !has_target ? dis_fg : (m_f ? focus_fg : text_pri);
        draw_round_rect(pixels, W, H, mx, cur_y, mute_w, btn_h, 10.0, mbg,
                        (!has_target || !m_f) && !st.status.muted ? dis_bd : none, 1.0);
        const char *mlabel = (has_target && st.status.muted) ? "Unmute" : "Mute";
        double mw = measure_text(true, 18, mlabel);
        draw_text(pixels, W, H, true, 18, mlabel, mx + (mute_w - mw) * 0.5, cur_y + 31.0, mfg);

        cur_y += btn_h + 18.0;
    }

    /* Footer */
    std::string footer = st.toast.empty() ? "OK Select   ·   BACK Close" : st.toast;
    Color fcol = st.toast.empty() ? Color{125, 132, 145, 255} : text_pri;
    double fw = measure_text(false, 17, footer);
    double fx = dx + std::max(pad, (dw - fw) * 0.5);
    draw_text(pixels, W, H, false, 17, footer, fx, cur_y + 18.0, fcol, dw - 2 * pad);
}

int ui_hit_test(const UiState &st, double px, double py) {
    for (int i = 0; i < (int)st.items.size(); i++) {
        const FocusItem &it = st.items[i];
        if (px >= it.x && px <= it.x + it.w && py >= it.y && py <= it.y + it.h) {
            return i;
        }
    }
    return -1;
}
