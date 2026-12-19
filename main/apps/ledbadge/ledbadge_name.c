// Full-screen name layout + RGB565 raster for LED Badge.
#include "ledbadge_name.h"

#include <string.h>

#define GLYPH_W     5
#define GLYPH_H     7
#define LINE_GAP    1           // font units between wrapped lines
#define MARGIN      4

static const uint8_t font_az[26][5] = {
    {0x3E,0x09,0x09,0x09,0x3E}, {0x3F,0x25,0x25,0x25,0x1A}, {0x1E,0x21,0x21,0x21,0x12},
    {0x3F,0x21,0x21,0x12,0x0C}, {0x3F,0x25,0x25,0x25,0x21}, {0x3F,0x05,0x05,0x05,0x01},
    {0x1E,0x21,0x25,0x25,0x1D}, {0x3F,0x04,0x04,0x04,0x3F}, {0x00,0x21,0x3F,0x21,0x00},
    {0x10,0x20,0x21,0x1F,0x01}, {0x3F,0x04,0x0A,0x11,0x20}, {0x3F,0x20,0x20,0x20,0x20},
    {0x3F,0x02,0x04,0x02,0x3F}, {0x3F,0x02,0x04,0x08,0x3F}, {0x1E,0x21,0x21,0x21,0x1E},
    {0x3F,0x09,0x09,0x09,0x06}, {0x1E,0x21,0x29,0x11,0x2E}, {0x3F,0x09,0x19,0x29,0x26},
    {0x22,0x25,0x25,0x25,0x19}, {0x01,0x01,0x3F,0x01,0x01}, {0x1F,0x20,0x20,0x20,0x1F},
    {0x0F,0x10,0x20,0x10,0x0F}, {0x1F,0x20,0x18,0x20,0x1F}, {0x31,0x0A,0x04,0x0A,0x31},
    {0x07,0x08,0x30,0x08,0x07}, {0x31,0x29,0x25,0x23,0x21},
};
static const uint8_t font_09[10][5] = {
    {0x1E,0x29,0x25,0x23,0x1E}, {0x00,0x22,0x3F,0x20,0x00}, {0x32,0x29,0x29,0x29,0x26},
    {0x12,0x21,0x25,0x25,0x1A}, {0x0C,0x0A,0x09,0x3F,0x08}, {0x27,0x25,0x25,0x25,0x19},
    {0x1E,0x25,0x25,0x25,0x18}, {0x01,0x39,0x05,0x03,0x01}, {0x1A,0x25,0x25,0x25,0x1A},
    {0x06,0x29,0x29,0x29,0x1E},
};
static const uint8_t font_sp[5] = {0, 0, 0, 0, 0};
static const uint8_t font_ex[5] = {0x00, 0x00, 0x2F, 0x00, 0x00};
static const uint8_t font_dash[5] = {0x08, 0x08, 0x08, 0x08, 0x08};
static const uint8_t font_dot[5] = {0x00, 0x30, 0x30, 0x00, 0x00};

const uint8_t *ledbadge_glyph_cols(char c, int *n)
{
    *n = GLYPH_W;
    if (c >= 'a' && c <= 'z') {
        c = (char)(c - 'a' + 'A');
    }
    if (c >= 'A' && c <= 'Z') {
        return font_az[c - 'A'];
    }
    if (c >= '0' && c <= '9') {
        return font_09[c - '0'];
    }
    if (c == '!') {
        return font_ex;
    }
    if (c == '-') {
        return font_dash;
    }
    if (c == '.' || c == ',') {
        return font_dot;
    }
    return font_sp;
}

int ledbadge_text_cols(const char *s)
{
    int w = 0;
    if (!s) {
        return 0;
    }
    for (; *s; s++) {
        int n;
        ledbadge_glyph_cols(*s, &n);
        w += n + 1;
    }
    if (w > 0) {
        w--;
    }
    return w;
}

static uint16_t rgb565(uint32_t c)
{
    uint8_t r = (uint8_t)((c >> 16) & 0xFF);
    uint8_t g = (uint8_t)((c >> 8) & 0xFF);
    uint8_t b = (uint8_t)(c & 0xFF);
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

static int fit_scale(int longest_cols, int lines)
{
    if (longest_cols < 1 || lines < 1) {
        return 0;
    }
    int block_h = lines * GLYPH_H + (lines - 1) * LINE_GAP;
    int sw = (LEDBADGE_LCD_W - 2 * MARGIN) / longest_cols;
    int sh = (LEDBADGE_LCD_H - 2 * MARGIN) / block_h;
    int s = sw < sh ? sw : sh;
    return s < 1 ? 1 : s;
}

static void copy_line(ledbadge_name_layout_t *out, int i, const char *src, int n)
{
    if (n >= LEDBADGE_NAME_CAP) {
        n = LEDBADGE_NAME_CAP - 1;
    }
    memcpy(out->line[i], src, (size_t)n);
    out->line[i][n] = 0;
    // Trim spaces that landed on a wrap edge.
    while (n > 0 && out->line[i][n - 1] == ' ') {
        out->line[i][--n] = 0;
    }
    int start = 0;
    while (out->line[i][start] == ' ') {
        start++;
    }
    if (start) {
        memmove(out->line[i], out->line[i] + start, (size_t)(n - start + 1));
    }
    out->line_cols[i] = ledbadge_text_cols(out->line[i]);
}

static int word_count(const char *name, int *starts, int *lens, int max)
{
    int n = 0;
    const char *p = name;
    while (*p && n < max) {
        while (*p == ' ') {
            p++;
        }
        if (!*p) {
            break;
        }
        starts[n] = (int)(p - name);
        const char *q = p;
        while (*q && *q != ' ') {
            q++;
        }
        lens[n] = (int)(q - p);
        n++;
        p = q;
    }
    return n;
}

// Partition words into `lines` rows, greedily filling toward equal column width.
static void wrap_words(const char *name, int lines, ledbadge_name_layout_t *tmp)
{
    int starts[LEDBADGE_NAME_CAP];
    int lens[LEDBADGE_NAME_CAP];
    int nw = word_count(name, starts, lens, LEDBADGE_NAME_CAP);
    memset(tmp->line, 0, sizeof(tmp->line));
    tmp->lines = 0;
    tmp->longest_cols = 0;
    if (nw < 1 || lines < 1) {
        return;
    }
    if (lines > nw) {
        lines = nw;
    }
    int total = ledbadge_text_cols(name);
    int target = (total + lines - 1) / lines;
    int wi = 0;
    for (int li = 0; li < lines && wi < nw; li++) {
        int remain_lines = lines - li;
        int remain_words = nw - wi;
        char buf[LEDBADGE_NAME_CAP];
        int used = 0;
        buf[0] = 0;
        while (wi < nw) {
            int need_left = remain_words - 1;
            int slots_left = remain_lines - 1;
            // Keep at least one word for each remaining line.
            if (used > 0 && need_left < slots_left) {
                break;
            }
            int add = lens[wi];
            int next_used = used ? used + 1 + add : add;
            if (used > 0 && next_used > target && need_left >= slots_left) {
                break;
            }
            if (used) {
                buf[used++] = ' ';
            }
            memcpy(buf + used, name + starts[wi], (size_t)add);
            used += add;
            buf[used] = 0;
            wi++;
            remain_words = nw - wi;
            if (wi >= nw) {
                break;
            }
        }
        copy_line(tmp, li, buf, used);
        if (tmp->line_cols[li] > tmp->longest_cols) {
            tmp->longest_cols = tmp->line_cols[li];
        }
        tmp->lines++;
    }
}

static void apply_fit(ledbadge_name_layout_t *out)
{
    out->scale = fit_scale(out->longest_cols, out->lines);
    int block_h = (out->lines * GLYPH_H + (out->lines - 1) * LINE_GAP) * out->scale;
    int longest_px = out->longest_cols * out->scale;
    out->origin_x = (LEDBADGE_LCD_W - longest_px) / 2;
    out->origin_y = (LEDBADGE_LCD_H - block_h) / 2;
    if (out->origin_x < 0) {
        out->origin_x = 0;
    }
    if (out->origin_y < 0) {
        out->origin_y = 0;
    }
}

static void recenter_name(ledbadge_name_layout_t *out, bool scroll)
{
    if (scroll) {
        int h = GLYPH_H * out->scale;
        out->origin_x = 0;
        out->origin_y = (LEDBADGE_LCD_H - h) / 2;
        if (out->origin_y < 0) {
            out->origin_y = 0;
        }
        return;
    }
    int block_h = (out->lines * GLYPH_H + (out->lines - 1) * LINE_GAP) * out->scale;
    int longest_px = out->longest_cols * out->scale;
    out->origin_x = (LEDBADGE_LCD_W - longest_px) / 2;
    out->origin_y = (LEDBADGE_LCD_H - block_h) / 2;
    if (out->origin_x < 0) {
        out->origin_x = 0;
    }
    if (out->origin_y < 0) {
        out->origin_y = 0;
    }
}

static void apply_name_size(ledbadge_name_layout_t *out, bool scroll, int size)
{
    static const int pct[LEDBADGE_NAME_SIZE_COUNT] = { 35, 55, 75, 100 };
    if (!out || out->scale < 1) {
        return;
    }
    if (size < 0 || size >= LEDBADGE_NAME_SIZE_COUNT) {
        size = LEDBADGE_NAME_SIZE_FULL;
    }
    int scale = (out->scale * pct[size] + 50) / 100;
    if (scale < 1) {
        scale = 1;
    }
    // Keep Small readable when the fitted maximum is already modest.
    if (scale < 4 && out->scale >= 4) {
        scale = 4;
    }
    if (scale > out->scale) {
        scale = out->scale;
    }
    out->scale = scale;
    recenter_name(out, scroll);
}

void ledbadge_name_layout(const char *name, bool scroll, int size, ledbadge_name_layout_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!name || !name[0]) {
        return;
    }
    if (scroll) {
        copy_line(out, 0, name, (int)strlen(name));
        out->lines = 1;
        out->longest_cols = out->line_cols[0];
        // Scroll: fill the panel height; width may overflow and marquee.
        int sh = (LEDBADGE_LCD_H - 2 * MARGIN) / GLYPH_H;
        int sw = out->longest_cols > 0 ? (LEDBADGE_LCD_W - 2 * MARGIN) / out->longest_cols : sh;
        out->scale = sh;
        if (sw >= 1 && sw < out->scale) {
            // Short names still grow to the width so they read as a badge.
            // Long names keep the height scale and scroll.
            if (out->longest_cols * sh <= LEDBADGE_LCD_W - 2 * MARGIN) {
                out->scale = sh < sw ? sh : sw;
            }
        }
        if (out->scale < 1) {
            out->scale = 1;
        }
        apply_name_size(out, true, size);
        return;
    }

    ledbadge_name_layout_t best;
    memset(&best, 0, sizeof(best));
    int nwords_starts[LEDBADGE_NAME_CAP];
    int nwords_lens[LEDBADGE_NAME_CAP];
    int nw = word_count(name, nwords_starts, nwords_lens, LEDBADGE_NAME_CAP);
    int max_lines = nw > 0 ? nw : 1;
    if (max_lines > LEDBADGE_NAME_LINES_MAX) {
        max_lines = LEDBADGE_NAME_LINES_MAX;
    }
    for (int lines = 1; lines <= max_lines; lines++) {
        ledbadge_name_layout_t cand;
        memset(&cand, 0, sizeof(cand));
        wrap_words(name, lines, &cand);
        if (cand.lines < 1 || cand.longest_cols < 1) {
            continue;
        }
        apply_fit(&cand);
        if (cand.scale > best.scale ||
            (cand.scale == best.scale && cand.lines < best.lines) ||
            best.scale == 0) {
            best = cand;
        }
    }
    // A long unspaced token can still be tiny on one line: wrap characters
    // only when that makes the glyphs meaningfully larger.
    if (nw <= 1 && best.scale > 0 && best.scale < 6) {
        int len = (int)strlen(name);
        int max_c = len < LEDBADGE_NAME_LINES_MAX ? len : LEDBADGE_NAME_LINES_MAX;
        for (int lines = 2; lines <= max_c; lines++) {
            ledbadge_name_layout_t cand;
            memset(&cand, 0, sizeof(cand));
            int base = len / lines;
            int extra = len % lines;
            int at = 0;
            cand.longest_cols = 0;
            for (int li = 0; li < lines; li++) {
                int n = base + (li < extra ? 1 : 0);
                copy_line(&cand, li, name + at, n);
                at += n;
                if (cand.line_cols[li] > cand.longest_cols) {
                    cand.longest_cols = cand.line_cols[li];
                }
                cand.lines++;
            }
            apply_fit(&cand);
            if (cand.scale > best.scale) {
                best = cand;
            }
        }
    }
    *out = best;
    apply_name_size(out, false, size);
}

static void fill_rect(uint16_t *fb, int x, int y, int w, int h, uint16_t c)
{
    if (w <= 0 || h <= 0) {
        return;
    }
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + w;
    int y1 = y + h;
    if (x1 > LEDBADGE_LCD_W) {
        x1 = LEDBADGE_LCD_W;
    }
    if (y1 > LEDBADGE_LCD_H) {
        y1 = LEDBADGE_LCD_H;
    }
    for (int py = y0; py < y1; py++) {
        uint16_t *row = fb + py * LEDBADGE_LCD_W;
        for (int px = x0; px < x1; px++) {
            row[px] = c;
        }
    }
}

static void draw_glyph(uint16_t *fb, int x, int y, int scale, char ch, uint16_t ink)
{
    int n;
    const uint8_t *g = ledbadge_glyph_cols(ch, &n);
    for (int col = 0; col < n; col++) {
        uint8_t bits = g[col];
        for (int row = 0; row < GLYPH_H; row++) {
            if (bits & (1u << row)) {
                fill_rect(fb, x + col * scale, y + row * scale, scale, scale, ink);
            }
        }
    }
}

static void draw_line(uint16_t *fb, const char *s, int x, int y, int scale, uint16_t ink)
{
    for (; *s; s++) {
        int n;
        ledbadge_glyph_cols(*s, &n);
        draw_glyph(fb, x, y, scale, *s, ink);
        x += (n + 1) * scale;
    }
}

void ledbadge_name_raster(uint16_t *fb, const char *name, uint32_t rgb,
                          bool scroll, int scroll_px, const ledbadge_name_layout_t *lay)
{
    if (!fb) {
        return;
    }
    uint16_t ink = rgb565(rgb ? rgb : 0xFFFFFF);
    memset(fb, 0, (size_t)LEDBADGE_LCD_W * LEDBADGE_LCD_H * sizeof(uint16_t));
    if (!name || !name[0] || !lay || lay->scale < 1) {
        return;
    }
    if (scroll) {
        int cols = lay->longest_cols;
        int text_w = cols * lay->scale;
        int period = text_w + LEDBADGE_LCD_W;
        if (period < 1) {
            period = 1;
        }
        int off = scroll_px % period;
        if (off < 0) {
            off += period;
        }
        const char *line = lay->line[0][0] ? lay->line[0] : name;
        int x = -off;
        draw_line(fb, line, x, lay->origin_y, lay->scale, ink);
        draw_line(fb, line, x + period, lay->origin_y, lay->scale, ink);
        return;
    }
    int gap = LINE_GAP * lay->scale;
    int y = lay->origin_y;
    for (int i = 0; i < lay->lines; i++) {
        int line_px = lay->line_cols[i] * lay->scale;
        int x = (LEDBADGE_LCD_W - line_px) / 2;
        draw_line(fb, lay->line[i], x, y, lay->scale, ink);
        y += GLYPH_H * lay->scale + gap;
    }
}
