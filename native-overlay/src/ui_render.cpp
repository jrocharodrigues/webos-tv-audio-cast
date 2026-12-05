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
            FT_New_Face(g_ft, "/usr/share/fonts/DroidSans.ttf", 0, &g_face_reg);
        if (FT_New_Face(g_ft, "/usr/share/fonts/LG_Smart_UI-Bold.ttf", 0, &g_face_bold) != 0)
            FT_New_Face(g_ft, "/usr/share/fonts/DroidSans.ttf", 0, &g_face_bold);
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

static void draw_focus_glow(uint32_t *pixels, int W, int H,
                            double x, double y, double w, double h, double r) {
    Color none = {0, 0, 0, 0};
    draw_round_rect(pixels, W, H, x - 3, y - 3, w + 6, h + 6, r + 3, none, {46, 204, 113, 55}, 5.0);
    draw_round_rect(pixels, W, H, x, y, w, h, r, none, {46, 204, 113, 235}, 2.5);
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
        draw_round_rect(pixels, W, H, cx - 8, cy - 11, 16, 22, 3, none, c, 2.0);
        draw_circle_ring(pixels, W, H, cx, cy - 4, 3.2, 1.8, c, false);
        draw_circle_ring(pixels, W, H, cx, cy + 5, 2.0, 0.0, c, true);
    } else if (type == "group") {
        draw_round_rect(pixels, W, H, cx - 11, cy - 10, 13, 17, 2.5, none, c, 2.0);
        draw_round_rect(pixels, W, H, cx - 2, cy - 5, 13, 17, 2.5, none, c, 2.0);
    } else {
        draw_round_rect(pixels, W, H, cx - 12, cy - 9, 24, 15, 2.5, none, c, 2.0);
        draw_round_rect(pixels, W, H, cx - 6, cy + 9, 12, 2.2, 1.0, c, none, 0);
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
            std::string cand = out + "…";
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

    /* Light scrim so TV content on the left remains clearly visible */
    fill_screen(pixels, W, H, {0, 0, 0, 42});

    const double dw = 520.0;
    const int max_rows = 5;
    int n_targets = (int)st.targets.size();
    int vis_rows = std::max(1, std::min(max_rows, n_targets));
    const double row_h = 54.0;
    const double row_gap = 8.0;
    const double list_h = vis_rows * row_h + (vis_rows - 1) * row_gap;
    bool show_controls = !st.current_target.empty();
    const double ctrl_h = show_controls ? 140.0 : 0.0;
    const double dh = 106.0 + 42.0 + list_h + 18.0 + ctrl_h + 40.0;
    const double dx = 48.0;
    const double dy = (H - dh) * 0.5;

    /* Soft shadow + main side card */
    draw_round_rect(pixels, W, H, dx - 6, dy - 4, dw + 12, dh + 14, 24, {0, 0, 0, 130}, none, 0);
    draw_round_rect(pixels, W, H, dx, dy, dw, dh, 20, {16, 23, 33, 245}, {46, 61, 79, 255}, 1.5);

    double pad = 24.0;
    double cur_y = dy + 26.0;

    /* Header title + live context subtitle */
    draw_text(pixels, W, H, true, 24, "webOS TV → Cast", dx + pad, cur_y + 22, {240, 244, 248, 250});

    std::string sub_line = "Ready to cast TV audio";
    if (st.status.state == "PLAYING") {
        std::string src = st.status.source.empty() ? "TV" : st.status.source;
        sub_line = "Casting " + src + (st.current_target.empty() ? "" : (" → " + st.current_target));
    } else if (st.status.state == "BUFFERING" || st.status.state == "UNKNOWN") {
        sub_line = "Connecting to " + (st.current_target.empty() ? "Cast device" : st.current_target) + "…";
    } else if (st.status.state == "offline") {
        sub_line = "Helper offline on :8081";
    } else if (!st.status.source.empty()) {
        sub_line = "Source: " + st.status.source +
                   (st.current_target.empty() ? "" : ("  •  " + st.current_target));
    }
    draw_text(pixels, W, H, false, 15, sub_line, dx + pad, cur_y + 44, {143, 160, 178, 255}, dw - 2 * pad - 115.0);

    /* Status badge pill */
    std::string badge_txt = "Offline";
    Color badge_bg = {35, 47, 61, 255};
    Color badge_fg = {147, 161, 176, 255};
    if (st.status.state == "PLAYING") {
        badge_txt = "Playing";
        badge_bg = {28, 78, 48, 255};
        badge_fg = {46, 204, 113, 255};
    } else if (st.status.state == "BUFFERING" || st.status.state == "UNKNOWN") {
        badge_txt = "Connecting";
        badge_bg = {70, 62, 24, 255};
        badge_fg = {241, 196, 15, 255};
    } else if (st.status.state == "idle") {
        badge_txt = "Idle";
    }
    double btw = measure_text(true, 15, badge_txt);
    double bw = btw + 28.0, bh = 30.0;
    double bx = dx + dw - pad - bw, by = cur_y + 2.0;
    draw_round_rect(pixels, W, H, bx, by, bw, bh, 15.0, badge_bg, none, 0);
    draw_text(pixels, W, H, true, 15, badge_txt, bx + 14.0, by + 20.0, badge_fg);

    /* Subtle header divider */
    draw_round_rect(pixels, W, H, dx + pad, cur_y + 58.0, dw - 2 * pad, 1.0, 0.0, {36, 49, 64, 200}, none, 0);
    cur_y += 72.0;

    /* Section header + count + Scan */
    if (st.scroll_offset > n_targets - vis_rows) st.scroll_offset = std::max(0, n_targets - vis_rows);
    if (st.scroll_offset < 0) st.scroll_offset = 0;

    char sec_lbl[64];
    if (n_targets > max_rows) {
        snprintf(sec_lbl, sizeof(sec_lbl), "TARGETS (%d–%d of %d)",
                 st.scroll_offset + 1, std::min(n_targets, st.scroll_offset + vis_rows), n_targets);
    } else {
        snprintf(sec_lbl, sizeof(sec_lbl), "CAST TARGETS");
    }
    draw_text(pixels, W, H, true, 14, sec_lbl, dx + pad, cur_y + 20.0, {127, 143, 161, 255});

    double scan_w = 88.0, scan_h = 32.0;
    double scan_x = dx + dw - pad - scan_w, scan_y = cur_y - 2.0;
    int scan_idx = (int)st.items.size();
    st.items.push_back({scan_x, scan_y, scan_w, scan_h, ACT_SCAN, -1});
    bool scan_f = (st.focus_index == scan_idx);
    draw_round_rect(pixels, W, H, scan_x, scan_y, scan_w, scan_h, 9.0,
                    scan_f ? Color{46, 66, 87, 255} : Color{36, 49, 64, 255}, none, 0);
    if (scan_f) draw_focus_glow(pixels, W, H, scan_x, scan_y, scan_w, scan_h, 9.0);
    double sw = measure_text(true, 16, "Scan");
    draw_text(pixels, W, H, true, 16, "Scan", scan_x + (scan_w - sw) * 0.5, scan_y + 21.0, {223, 230, 238, 255});

    cur_y += 40.0;

    /* Targets list */
    double list_w = dw - 2 * pad - (n_targets > max_rows ? 12.0 : 0.0);
    if (n_targets == 0) {
        draw_round_rect(pixels, W, H, dx + pad, cur_y, list_w, row_h, 12.0, {28, 39, 52, 255}, none, 0);
        draw_text(pixels, W, H, false, 19,
                  st.scanning ? "Scanning for Cast devices…" : "No Cast devices found",
                  dx + pad + 16.0, cur_y + 34.0, {143, 160, 178, 255});
        cur_y += row_h + 18.0;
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

            Color bg = {26, 36, 48, 255};
            Color bd = {38, 52, 68, 255};
            if (is_play) { bg = {28, 106, 54, 255}; bd = {46, 204, 113, 255}; }
            else if (is_cur) { bg = {38, 57, 78, 255}; bd = {74, 106, 140, 255}; }
            else if (focused) { bg = {36, 49, 64, 255}; }

            draw_round_rect(pixels, W, H, dx + pad, ry, list_w, row_h, 12.0, bg, bd, 1.2);
            if (focused) draw_focus_glow(pixels, W, H, dx + pad, ry, list_w, row_h, 12.0);

            Color fg = (is_play || focused) ? Color{255, 255, 255, 255} : Color{223, 230, 238, 255};
            Color ic = is_play ? Color{140, 245, 175, 255}
                               : (is_cur ? Color{125, 185, 245, 255} : fg);
            draw_target_icon(pixels, W, H, t.type, dx + pad + 24.0, ry + row_h * 0.5, ic);

            double hint_reserve = is_play ? 105.0 : (is_cur ? 95.0 : 18.0);
            draw_text(pixels, W, H, is_cur || focused, 20, t.name,
                      dx + pad + 48.0, ry + 34.0, fg, list_w - 48.0 - hint_reserve);

            if (is_play || is_cur) {
                const char *htxt = is_play ? "▶ playing" : "● selected";
                double hw = measure_text(false, 15, htxt);
                draw_text(pixels, W, H, false, 15, htxt,
                          dx + pad + list_w - 14.0 - hw, ry + 32.0,
                          is_play ? Color{170, 255, 195, 240} : Color{165, 205, 245, 220});
            }
        }

        if (n_targets > max_rows) {
            double sb_x = dx + dw - pad - 5.0;
            double sb_h = list_h;
            draw_round_rect(pixels, W, H, sb_x, cur_y, 5.0, sb_h, 2.5, {36, 49, 64, 200}, none, 0);
            double thumb_h = std::max(24.0, sb_h * ((double)vis_rows / n_targets));
            double max_off = (double)(n_targets - vis_rows);
            double thumb_y = cur_y + (sb_h - thumb_h) * (st.scroll_offset / max_off);
            draw_round_rect(pixels, W, H, sb_x, thumb_y, 5.0, thumb_h, 2.5, {95, 122, 150, 240}, none, 0);
        }

        cur_y += list_h + 18.0;
    }

    /* Controls */
    if (show_controls) {
        double cw = dw - 2 * pad;
        double tog_h = 52.0;
        int tog_idx = (int)st.items.size();
        st.items.push_back({dx + pad, cur_y, cw, tog_h, ACT_TOGGLE, -1});
        bool tog_f = (st.focus_index == tog_idx);

        Color tbg = st.playing ? Color{156, 50, 50, 255} : Color{31, 122, 61, 255};
        draw_round_rect(pixels, W, H, dx + pad, cur_y, cw, tog_h, 14.0, tbg, none, 0);
        if (tog_f) draw_focus_glow(pixels, W, H, dx + pad, cur_y, cw, tog_h, 14.0);
        std::string tstr = st.playing ? "■  Stop Casting" : ("▶  Cast to " + st.current_target);
        double tw = measure_text(true, 20, tstr);
        draw_text(pixels, W, H, true, 20, tstr, dx + pad + std::max(14.0, (cw - tw) * 0.5),
                  cur_y + 33.0, {255, 255, 255, 255}, cw - 28.0);

        cur_y += tog_h + 14.0;

        double btn_w = 50.0, btn_h = 46.0, mute_w = 102.0, val_w = 56.0, gap = 10.0;
        double vx = dx + pad;
        int vd_idx = (int)st.items.size();
        st.items.push_back({vx, cur_y, btn_w, btn_h, ACT_VOL_DOWN, -1});
        bool vd_f = (st.focus_index == vd_idx);
        draw_round_rect(pixels, W, H, vx, cur_y, btn_w, btn_h, 11.0,
                        vd_f ? Color{46, 66, 87, 255} : Color{36, 49, 64, 255}, none, 0);
        if (vd_f) draw_focus_glow(pixels, W, H, vx, cur_y, btn_w, btn_h, 11.0);
        draw_text(pixels, W, H, true, 22, "−", vx + 19.0, cur_y + 30.0, {223, 230, 238, 255});

        double bar_x = vx + btn_w + gap;
        double bar_w = cw - (btn_w * 2 + mute_w + val_w + gap * 4);
        double bar_y = cur_y + (btn_h - 12.0) * 0.5;
        draw_round_rect(pixels, W, H, bar_x, bar_y, bar_w, 12.0, 6.0, {29, 41, 54, 255}, none, 0);

        double vol = st.status.has_volume ? std::min(1.0, std::max(0.0, st.status.volume)) : 0.4;
        if (vol > 0.01) {
            Color bar_fill = st.status.muted ? Color{100, 116, 139, 255} : Color{46, 204, 113, 255};
            draw_round_rect(pixels, W, H, bar_x, bar_y, std::max(12.0, bar_w * vol), 12.0, 6.0,
                            bar_fill, none, 0);
        }

        double val_x = bar_x + bar_w + gap;
        char vbuf[16];
        if (st.status.has_volume) snprintf(vbuf, sizeof(vbuf), "%d%%", (int)round(vol * 100.0));
        else snprintf(vbuf, sizeof(vbuf), "–");
        draw_text(pixels, W, H, true, 16, vbuf, val_x + 4.0, cur_y + 29.0,
                  st.status.muted ? Color{110, 125, 140, 255} : Color{185, 200, 215, 255});

        double vp_x = val_x + val_w + gap;
        int vp_idx = (int)st.items.size();
        st.items.push_back({vp_x, cur_y, btn_w, btn_h, ACT_VOL_UP, -1});
        bool vp_f = (st.focus_index == vp_idx);
        draw_round_rect(pixels, W, H, vp_x, cur_y, btn_w, btn_h, 11.0,
                        vp_f ? Color{46, 66, 87, 255} : Color{36, 49, 64, 255}, none, 0);
        if (vp_f) draw_focus_glow(pixels, W, H, vp_x, cur_y, btn_w, btn_h, 11.0);
        draw_text(pixels, W, H, true, 22, "+", vp_x + 18.0, cur_y + 30.0, {223, 230, 238, 255});

        double mx = vp_x + btn_w + gap;
        int m_idx = (int)st.items.size();
        st.items.push_back({mx, cur_y, mute_w, btn_h, ACT_MUTE, -1});
        bool m_f = (st.focus_index == m_idx);
        Color mbg = st.status.muted ? Color{140, 75, 40, 255}
                                    : (m_f ? Color{46, 66, 87, 255} : Color{36, 49, 64, 255});
        draw_round_rect(pixels, W, H, mx, cur_y, mute_w, btn_h, 11.0, mbg, none, 0);
        if (m_f) draw_focus_glow(pixels, W, H, mx, cur_y, mute_w, btn_h, 11.0);
        const char *mlabel = st.status.muted ? "Unmute" : "Mute";
        double mw = measure_text(true, 17, mlabel);
        draw_text(pixels, W, H, true, 17, mlabel, mx + (mute_w - mw) * 0.5, cur_y + 29.0, {235, 240, 245, 255});

        cur_y += btn_h + 18.0;
    }

    /* Footer */
    std::string footer = st.toast.empty() ? "OK Select / Play   •   ▲▼ Navigate   •   BACK Close" : st.toast;
    Color fcol = st.toast.empty() ? Color{118, 134, 152, 255} : Color{210, 224, 238, 255};
    double fw = measure_text(false, 15, footer);
    double fx = dx + std::max(pad, (dw - fw) * 0.5);
    draw_text(pixels, W, H, false, 15, footer, fx, cur_y + 16.0, fcol, dw - 2 * pad);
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
