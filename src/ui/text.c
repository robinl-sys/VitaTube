#include "text.h"

#include <stdio.h>
#include <string.h>

#define FONT_PATH "app0:assets/fonts/NotoSans-Medium.ttf"

/* vita2d caches every glyph at the size it was first drawn with and rescales
 * it afterwards, so each pixel size needs its own font object. */
static const int s_sizes[] = { 16, 18, 20, 23, 26, 32, 38, 56 };
#define SIZE_COUNT (sizeof(s_sizes) / sizeof(s_sizes[0]))

static vita2d_font *s_fonts[SIZE_COUNT];
static vita2d_pgf *s_pgf;

void text_init(vita2d_pgf *fallback)
{
    s_pgf = fallback;
    for (unsigned int i = 0; i < SIZE_COUNT; i++) {
        s_fonts[i] = vita2d_load_font_file(FONT_PATH);
    }
}

void text_shutdown(void)
{
    for (unsigned int i = 0; i < SIZE_COUNT; i++) {
        if (s_fonts[i]) vita2d_free_font(s_fonts[i]);
        s_fonts[i] = NULL;
    }
}

static unsigned int size_index(float scale)
{
    float want = scale <= 0.52f ? 16.0f : scale * 30.0f;
    unsigned int i = 0;
    while (i + 1 < SIZE_COUNT && want > (s_sizes[i] + s_sizes[i + 1]) * 0.5f) i++;
    return i;
}

int text_px(float scale)
{
    return s_sizes[size_index(scale)];
}

static unsigned int utf8_next(const char *s, unsigned int *cp)
{
    const unsigned char *p = (const unsigned char *)s;
    unsigned int n = 1, c = p[0];
    if (c >= 0xF0) { n = 4; c &= 0x07; }
    else if (c >= 0xE0) { n = 3; c &= 0x0F; }
    else if (c >= 0xC0) { n = 2; c &= 0x1F; }
    for (unsigned int i = 1; i < n; i++) {
        if ((p[i] & 0xC0) != 0x80) { *cp = '?'; return i; }
        c = (c << 6) | (p[i] & 0x3F);
    }
    *cp = c;
    return n;
}

/* Latin, Greek, Cyrillic, punctuation and currency signs. Everything else
 * (kana, kanji, symbols) comes from the system font. */
static int in_ttf(unsigned int cp)
{
    return cp < 0x2070 || (cp >= 0x20A0 && cp < 0x20D0);
}

static int draw_runs(int draw, float x, float y, unsigned int color,
                     float scale, const char *s)
{
    if (!s || !s[0]) return 0;
    unsigned int idx = size_index(scale);
    int px = s_sizes[idx];
    vita2d_font *font = s_fonts[idx];
    float pgf_scale = (float)px / 22.0f;
    float cur = x;
    char run[256];

    while (*s) {
        unsigned int len = 0, cp;
        int ttf = -1;
        while (s[len]) {
            unsigned int n = utf8_next(s + len, &cp);
            int this_ttf = font != NULL && in_ttf(cp);
            if (ttf < 0) ttf = this_ttf;
            if (this_ttf != ttf || len + n >= sizeof(run)) break;
            len += n;
        }
        memcpy(run, s, len);
        run[len] = '\0';
        s += len;

        if (ttf) {
            if (draw) vita2d_font_draw_text(font, (int)cur, (int)y, color, px, run);
            cur += (float)vita2d_font_text_width(font, px, run);
        } else if (s_pgf) {
            if (draw) vita2d_pgf_draw_text(s_pgf, (int)cur, (int)y, color, pgf_scale, run);
            cur += (float)vita2d_pgf_text_width(s_pgf, pgf_scale, run);
        }
    }
    return (int)(cur - x);
}

void text_draw(float x, float y, unsigned int color, float scale, const char *s)
{
    draw_runs(1, x, y, color, scale, s);
}

int text_width(float scale, const char *s)
{
    return draw_runs(0, 0.0f, 0.0f, 0, scale, s);
}

unsigned int text_fit(float scale, const char *src, float max_w,
                      char *out, unsigned int out_size)
{
    if (!out || out_size < 4) return 0;
    if (!src) src = "";
    snprintf(out, out_size, "%s", src);
    if (strlen(src) < out_size && text_width(scale, out) <= max_w) {
        return (unsigned int)strlen(src);
    }

    unsigned int keep = 0, cp;
    while (src[keep]) {
        unsigned int n = utf8_next(src + keep, &cp);
        if (keep + n + 4 > out_size) break;
        memcpy(out, src, keep + n);
        strcpy(out + keep + n, "...");
        if (text_width(scale, out) > max_w) break;
        keep += n;
    }
    memcpy(out, src, keep);
    strcpy(out + keep, "...");
    return keep;
}
